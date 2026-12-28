#include <pch.h>
#include "World/TileLoader.h"
#include <sqlite3.h>
#include <winhttp.h>
#include "Map/stb_image.h"

namespace World
{
	namespace
	{
		class TileDatabase // 스레드마다 연결 하나
		{
		public:
			explicit TileDatabase(const std::string& path)
			{
				if (sqlite3_open_v2(path.c_str(), &m_db, SQLITE_OPEN_READONLY | SQLITE_OPEN_NOMUTEX, nullptr) != SQLITE_OK) return;
				sqlite3_busy_timeout(m_db, 5000); // 변환기가 고치는 중이면 기다림
				sqlite3_exec(m_db, "PRAGMA mmap_size=4294967296", nullptr, nullptr, nullptr);
				sqlite3_prepare_v2(m_db, "SELECT data FROM tiles WHERE id=?", -1, &m_select, nullptr);
			}
			~TileDatabase() { sqlite3_finalize(m_select); sqlite3_close(m_db); }
			template <class Decode> bool Read(int64_t id, Decode decode)
			{
				if (!m_select) return false;
				sqlite3_bind_int64(m_select, 1, id);
				bool isRead = sqlite3_step(m_select) == SQLITE_ROW && decode(static_cast<const uint8_t*>(sqlite3_column_blob(m_select, 0)), static_cast<size_t>(sqlite3_column_bytes(m_select, 0)));
				sqlite3_reset(m_select);
				return isRead;
			}
		private:
			sqlite3* m_db = nullptr;
			sqlite3_stmt* m_select = nullptr;
		};

		double GetTileMeters(const TileKey& key)
		{
			double latitude = Geo::TileToLonLat({ key.x + 0.5, key.y + 0.5 }, key.z).y;
			return 2.0 * Geo::kPi * Geo::kSemiMajor * std::cos(latitude * Geo::kDegToRad) / std::ldexp(1.0, key.z);
		}
	}

	std::function<std::unique_ptr<TerrainData>(const TileKey&)> MakeTerrainLoader(const std::string& utf8Path, const std::string& utf8WorldPath)
	{
		auto database = std::make_shared<TileDatabase>(utf8Path), world = std::make_shared<TileDatabase>(utf8WorldPath);
		return [database, world](const TileKey& key) -> std::unique_ptr<TerrainData> {
			auto data = std::make_unique<TerrainData>();
			// 넓은 줌은 우리나라와 이웃 나라를 합쳐 둔 전 세계 파일을 먼저 찾음
			const int64_t id = GetTileId(TileLayer::Terrain, key.z, key.x, key.y);
			auto decode = [&](const uint8_t* bytes, size_t size) { return DecodeTerrain(bytes, size, data->tile); };
			if (world->Read(id, decode)) data->tile.step = key.z <= kWorldTerrainMaxZoom ? kWorldHeightStep : kHeightStep;
			else if (!database->Read(id, decode)) return nullptr;
			const float step = data->tile.step;
			const float cell = static_cast<float>(GetTileMeters(key) / (kGridSize - 1));
			data->normals.resize(kGridSize * kGridSize * 2);
			uint16_t low = 65535, high = 0;
			for (int32_t row = 0; row < kGridSize; row++) for (int32_t column = 0; column < kGridSize; column++) {
				float east  = (static_cast<float>(data->tile.GetValue(column - 1, row)) - data->tile.GetValue(column + 1, row)) * step / (2.0f * cell);
				float north = (static_cast<float>(data->tile.GetValue(column, row + 1)) - data->tile.GetValue(column, row - 1)) * step / (2.0f * cell);
				float scale = 1.0f / std::sqrt(east * east + north * north + 1.0f);
				uint8_t* target = &data->normals[(static_cast<size_t>(row) * kGridSize + column) * 2];
				target[0] = static_cast<uint8_t>(std::lround((east * scale * 0.5f + 0.5f) * 255.0f));
				target[1] = static_cast<uint8_t>(std::lround((north * scale * 0.5f + 0.5f) * 255.0f));
				uint16_t value = data->tile.GetValue(column, row);
				low = (std::min)(low, value); high = (std::max)(high, value);
			}
			data->minHeight = low * step + kHeightBase; data->maxHeight = high * step + kHeightBase;
			return data;
		};
	}

	void BuildBuildingMesh(BuildingData& data, double tileMeters)
	{
		const BuildingTile& tile = data.tile;
		const float metersPerUnit = static_cast<float>(tileMeters * tile.header.range / 32767.0);
		size_t vertexCount = 0, indexCount = 0;
		for (const BuildingRecord& record : tile.records) { vertexCount += record.vertexCount * 5ull; indexCount += record.indexCount + record.vertexCount * 6ull; }
		data.vertices.clear(); data.indices.clear();
		data.vertices.reserve(vertexCount); data.indices.reserve(indexCount);
		data.minHeight = 1e9f; data.maxHeight = -1e9f;

		size_t point = 0, ring = 0, index = 0;
		for (const BuildingRecord& record : tile.records) {
			const int16_t* position = &tile.positions[point * 2];
			const float roof = record.ground + record.height;
			const uint16_t roofHeight = PackHeight(roof), baseHeight = PackHeight(record.lowest - 0.5f); // 바닥 틈이 보이지 않게 조금 더 내림
			const uint16_t roofAbove = static_cast<uint16_t>((std::min)(record.height / kHeightStep, 65535.0f));
			const uint16_t number = static_cast<uint16_t>(&record - tile.records.data());
			const uint8_t random = static_cast<uint8_t>((record.recordId * 2654435761u) >> 24);
			data.minHeight = (std::min)(data.minHeight, record.lowest); data.maxHeight = (std::max)(data.maxHeight, roof);

			// 지붕
			uint32_t first = static_cast<uint32_t>(data.vertices.size());
			for (uint32_t i = 0; i < record.vertexCount; i++) data.vertices.push_back({ position[i * 2], position[i * 2 + 1], roofHeight, roofAbove, { 0, 0 }, random, record.usage, 0, number });
			for (uint32_t i = 0; i < record.indexCount; i++) data.indices.push_back(first + tile.indices[index + i]);
			// 벽: 바깥 고리는 반시계, 구멍은 시계 방향이라 진행 방향의 오른쪽이 항상 바깥
			uint32_t start = 0;
			for (uint32_t r = 0; r < record.ringCount; r++) {
				uint32_t count = tile.ringSizes[ring + r];
				float along = 0.0f;
				for (uint32_t i = 0; i < count; i++) {
					const int16_t* a = position + (start + i) * 2; const int16_t* b = position + (start + (i + 1) % count) * 2;
					float dx = static_cast<float>(b[0] - a[0]), dy = static_cast<float>(b[1] - a[1]), length = std::sqrt(dx * dx + dy * dy);
					if (length < 0.5f) continue;
					int8_t nx = static_cast<int8_t>(std::lround(dy / length * 127.0f)), ny = static_cast<int8_t>(std::lround(-dx / length * 127.0f));
					uint16_t alongA = static_cast<uint16_t>((std::min)(along * 10.0f, 65535.0f));
					along += length * metersPerUnit;
					uint16_t alongB = static_cast<uint16_t>((std::min)(along * 10.0f, 65535.0f));
					uint32_t v = static_cast<uint32_t>(data.vertices.size());
					data.vertices.push_back({ a[0], a[1], baseHeight, 0,         { nx, ny }, random, record.usage, alongA, number });
					data.vertices.push_back({ b[0], b[1], baseHeight, 0,         { nx, ny }, random, record.usage, alongB, number });
					data.vertices.push_back({ b[0], b[1], roofHeight, roofAbove, { nx, ny }, random, record.usage, alongB, number });
					data.vertices.push_back({ a[0], a[1], roofHeight, roofAbove, { nx, ny }, random, record.usage, alongA, number });
					data.indices.insert(data.indices.end(), { v, v + 1, v + 2, v, v + 2, v + 3 });
				}
				start += count;
			}
			point += record.vertexCount; ring += record.ringCount; index += record.indexCount;
		}
	}

	std::function<std::unique_ptr<BuildingData>(const TileKey&)> MakeBuildingLoader(const std::string& utf8Path)
	{
		auto database = std::make_shared<TileDatabase>(utf8Path);
		return [database](const TileKey& key) -> std::unique_ptr<BuildingData> {
			auto data = std::make_unique<BuildingData>();
			if (!database->Read(GetTileId(TileLayer::Building, key.z, key.x, key.y), [&](const uint8_t* bytes, size_t size) { return DecodeBuildings(bytes, size, data->tile); })) return nullptr;
			BuildBuildingMesh(*data, GetTileMeters(key));
			return data;
		};
	}

	std::function<std::unique_ptr<std::vector<BuildingFacts>>(const TileKey&)> MakeFactsLoader(const std::string& utf8Path, FactsReader read)
	{
		auto database = std::make_shared<TileDatabase>(utf8Path);
		return [database, read](const TileKey& key) {
			BuildingTile tile;
			auto facts = std::make_unique<std::vector<BuildingFacts>>();
			if (database->Read(GetTileId(TileLayer::Building, key.z, key.x, key.y), [&](const uint8_t* bytes, size_t size) { return DecodeBuildings(bytes, size, tile); })) *facts = read(tile.records);
			return facts;
		};
	}

	bool HasTiles(const std::string& utf8Path)
	{
		sqlite3* db = nullptr; sqlite3_stmt* select = nullptr;
		// 고치다 만 기록이 남아 있으면 쓸 수 있게 열어야 SQLite가 원래대로 되돌림
		const std::string journal = utf8Path + "-journal";
		const bool isUnfinished = GetFileAttributesW(CA2W(journal.c_str(), CP_UTF8)) != INVALID_FILE_ATTRIBUTES;
		bool isOk = sqlite3_open_v2(utf8Path.c_str(), &db, isUnfinished ? SQLITE_OPEN_READWRITE : SQLITE_OPEN_READONLY, nullptr) == SQLITE_OK && sqlite3_busy_timeout(db, 5000) == SQLITE_OK && sqlite3_prepare_v2(db, "SELECT id FROM tiles LIMIT 1", -1, &select, nullptr) == SQLITE_OK && sqlite3_step(select) == SQLITE_ROW;
		sqlite3_finalize(select); sqlite3_close(db);
		return isOk;
	}

	bool ReadBlob(const std::string& utf8Path, TileLayer layer, const TileKey& key, std::vector<uint8_t>& bytes)
	{
		return TileDatabase(utf8Path).Read(GetTileId(layer, key.z, key.x, key.y), [&](const uint8_t* data, size_t size) { bytes.assign(data, data + size); return true; });
	}

	std::unique_ptr<ImageData> DecodeImage(const std::vector<uint8_t>& bytes)
	{
		auto image = std::make_unique<ImageData>();
		int channels = 0;
		unsigned char* pixels = stbi_load_from_memory(bytes.data(), static_cast<int>(bytes.size()), &image->width, &image->height, &channels, 4);
		if (!pixels) return nullptr;
		image->pixels.assign(pixels, pixels + static_cast<size_t>(image->width) * image->height * 4);
		stbi_image_free(pixels);
		return image;
	}

	bool IsVWorldArea(const TileKey& key)
	{
		if (key.z < 6 || key.z > 19) return false;
		glm::dvec2 a = Geo::TileToLonLat({ key.x * 1.0, key.y + 1.0 }, key.z), b = Geo::TileToLonLat({ key.x + 1.0, key.y * 1.0 }, key.z); // 남서, 북동
		if (key.z < 10) return b.x > 112.0 && a.x < 144.0 && b.y > 28.0 && a.y < 47.0;
		return b.x > 124.0 && a.x < 132.5 && b.y > 32.5 && a.y < 43.2;
	}

	void Downloads::Cancel()
	{
		std::lock_guard<std::mutex> lock(m_mutex);
		m_isStopped = true;
		for (void* request : m_requests) WinHttpCloseHandle(request);
		m_requests.clear();
	}

	std::function<std::unique_ptr<ImageData>(const TileKey&)> MakeImageLoader(const std::wstring& apiKey, const std::string& utf8WorldPath, std::shared_ptr<Downloads> downloads)
	{
		// 스레드마다 연결을 하나 만들어 계속 사용 (타일마다 새로 연결하지 않음)
		struct Connection
		{
			HINTERNET session = nullptr, server = nullptr;
			Connection()
			{
				session = WinHttpOpen(L"SHPViewer/2.0", WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY, WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
				if (session) { WinHttpSetTimeouts(session, 5000, 5000, 10000, 10000); server = WinHttpConnect(session, L"api.vworld.kr", INTERNET_DEFAULT_HTTPS_PORT, 0); }
			}
			~Connection() { if (server) WinHttpCloseHandle(server); if (session) WinHttpCloseHandle(session); }
		};
		auto connection = std::make_shared<Connection>();
		auto world = std::make_shared<TileDatabase>(utf8WorldPath);
		return [connection, apiKey, world, downloads](const TileKey& key) -> std::unique_ptr<ImageData> {
			if (key.layer == static_cast<int32_t>(MapStyle::World)) {
				std::unique_ptr<ImageData> image;
				world->Read(GetTileId(TileLayer::WorldImage, key.z, key.x, key.y), [&](const uint8_t* bytes, size_t size) { image = DecodeImage(std::vector<uint8_t>(bytes, bytes + size)); return true; });
				return image ? std::move(image) : std::make_unique<ImageData>();
			}
			const bool isSatellite = key.layer == static_cast<int32_t>(MapStyle::Satellite);
			const std::wstring layer = isSatellite ? L"Satellite" : L"Base", extension = isSatellite ? L"jpeg" : L"png";
			if (!connection->server || apiKey.empty()) return nullptr;
			std::wstring path = L"/req/wmts/1.0.0/" + apiKey + L"/" + layer + L"/" + std::to_wstring(key.z) + L"/" + std::to_wstring(key.y) + L"/" + std::to_wstring(key.x) + L"." + extension;
			HINTERNET request = WinHttpOpenRequest(connection->server, L"GET", path.c_str(), nullptr, WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES, WINHTTP_FLAG_SECURE);
			if (!request) return nullptr;
			if (!downloads->Add(request)) { WinHttpCloseHandle(request); return nullptr; }
			std::vector<uint8_t> bytes;
			DWORD status = 0, statusSize = sizeof(status);
			if (WinHttpSendRequest(request, WINHTTP_NO_ADDITIONAL_HEADERS, 0, WINHTTP_NO_REQUEST_DATA, 0, 0, 0) && WinHttpReceiveResponse(request, nullptr)
				&& WinHttpQueryHeaders(request, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER, WINHTTP_HEADER_NAME_BY_INDEX, &status, &statusSize, WINHTTP_NO_HEADER_INDEX) && status == 200) {
				DWORD available = 0;
				while (true) {
					if (!WinHttpQueryDataAvailable(request, &available)) { bytes.clear(); break; } // 받다가 끊긴 그림은 버림
					if (available == 0) break;
					size_t offset = bytes.size(); DWORD read = 0;
					bytes.resize(offset + available);
					if (!WinHttpReadData(request, bytes.data() + offset, available, &read)) { bytes.clear(); break; }
					bytes.resize(offset + read);
				}
			}
			if (downloads->Remove(request)) WinHttpCloseHandle(request);
			if ((status >= 400 && status < 500) || status == 564) return std::make_unique<ImageData>(); // 브이월드에 없는 그림
			if (bytes.empty()) return nullptr;
			return DecodeImage(bytes); // 압축도 이 스레드에서 풀어 화면이 끊기지 않게 함
		};
	}

	bool IsSeaTile(const TileKey& missing, bool hasWorldFile)
	{
		if (!hasWorldFile || missing.z <= 8) return true; // 0~8은 전 세계가 다 있으므로 없으면 바다
		glm::dvec2 center = Geo::TileToLonLat({ missing.x + 0.5, missing.y + 0.5 }, missing.z);
		return IsSouthKorea(center.x, center.y) && !(center.y > 37.5 && center.x > 126.0 && center.x < 128.45); // 휴전선 근처의 빈칸은 바다가 아님
	}

	void HeightReader::Initialize(const std::string& utf8Path, const std::string& utf8WorldPath)
	{
		m_load = MakeTerrainLoader(utf8Path, utf8WorldPath);
		m_hasWorldFile = !utf8WorldPath.empty();
	}

	float HeightReader::GetHeight(double longitude, double latitude)
	{
		if (std::abs(latitude) > 85.05) return 0.0f;
		glm::dvec2 position = Geo::LonLatToTile({ longitude, latitude }, kTerrainMaxZoom);
		if (m_tiles.size() > 256) m_tiles.clear();
		for (TileKey key{ kTerrainMaxZoom, static_cast<int32_t>(std::floor(position.x)), static_cast<int32_t>(std::floor(position.y)) }; key.z >= 0; key = key.GetParent()) {
			auto found = m_tiles.find(key.GetId());
			if (found == m_tiles.end()) found = m_tiles.emplace(key.GetId(), m_load(key)).first;
			if (!found->second) { if (IsSeaTile(key, m_hasWorldFile)) return 0.0f; continue; }
			double scale = std::ldexp(1.0, key.z - kTerrainMaxZoom);
			return InterpolateHeight(found->second->tile, position.x * scale - key.x, position.y * scale - key.y);
		}
		return 0.0f;
	}

	float InterpolateHeight(const TerrainTile& tile, double u, double v)
	{
		double gx = std::clamp(u, 0.0, 1.0) * (kGridSize - 1), gy = std::clamp(v, 0.0, 1.0) * (kGridSize - 1);
		int32_t x = (std::min)(static_cast<int32_t>(gx), kGridSize - 2), y = (std::min)(static_cast<int32_t>(gy), kGridSize - 2);
		float fu = static_cast<float>(gx - x), fv = static_cast<float>(gy - y);
		float h00 = tile.GetHeight(x, y), h11 = tile.GetHeight(x + 1, y + 1);
		if (fu >= fv) { float h10 = tile.GetHeight(x + 1, y); return h00 + (h10 - h00) * fu + (h11 - h10) * fv; }
		float h01 = tile.GetHeight(x, y + 1);
		return h00 + (h01 - h00) * fv + (h11 - h01) * fu;
	}
}
