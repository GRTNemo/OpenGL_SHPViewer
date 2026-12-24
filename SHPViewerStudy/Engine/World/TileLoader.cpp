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

		double TileMeters(const TileKey& key)
		{
			double lat = Geo::TileToLonLat({ key.x + 0.5, key.y + 0.5 }, key.z).y;
			return 2.0 * Geo::kPi * Geo::kSemiMajor * std::cos(lat * Geo::kDegToRad) / std::ldexp(1.0, key.z);
		}
	}

	std::function<std::unique_ptr<TerrainData>(const TileKey&)> MakeTerrainLoader(const std::string& utf8Path)
	{
		auto database = std::make_shared<TileDatabase>(utf8Path);
		return [database](const TileKey& key) -> std::unique_ptr<TerrainData> {
			auto data = std::make_unique<TerrainData>();
			if (!database->Read(TileId(TileLayer::Terrain, key.z, key.x, key.y), [&](const uint8_t* bytes, size_t size) { return DecodeTerrain(bytes, size, data->tile); })) return nullptr;
			const float cell = static_cast<float>(TileMeters(key) / (kGridSize - 1));
			data->normals.resize(kGridSize * kGridSize * 2);
			uint16_t low = 65535, high = 0;
			for (int32_t row = 0; row < kGridSize; row++) for (int32_t column = 0; column < kGridSize; column++) {
				float east  = (static_cast<float>(data->tile.At(column - 1, row)) - data->tile.At(column + 1, row)) * kHeightStep / (2.0f * cell);
				float north = (static_cast<float>(data->tile.At(column, row + 1)) - data->tile.At(column, row - 1)) * kHeightStep / (2.0f * cell);
				float scale = 1.0f / std::sqrt(east * east + north * north + 1.0f);
				uint8_t* target = &data->normals[(static_cast<size_t>(row) * kGridSize + column) * 2];
				target[0] = static_cast<uint8_t>(std::lround((east * scale * 0.5f + 0.5f) * 255.0f));
				target[1] = static_cast<uint8_t>(std::lround((north * scale * 0.5f + 0.5f) * 255.0f));
				uint16_t value = data->tile.At(column, row);
				low = (std::min)(low, value); high = (std::max)(high, value);
			}
			data->minHeight = UnpackHeight(low); data->maxHeight = UnpackHeight(high);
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
			const uint8_t random = static_cast<uint8_t>((record.recordId * 2654435761u) >> 24);
			data.minHeight = (std::min)(data.minHeight, record.lowest); data.maxHeight = (std::max)(data.maxHeight, roof);

			// 지붕
			uint32_t first = static_cast<uint32_t>(data.vertices.size());
			for (uint32_t i = 0; i < record.vertexCount; i++) data.vertices.push_back({ position[i * 2], position[i * 2 + 1], roofHeight, roofAbove, { 0, 0, 127 }, random, 0, record.usage, 1 });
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
					data.vertices.push_back({ a[0], a[1], baseHeight, 0,         { nx, ny, 0 }, random, alongA, record.usage, 0 });
					data.vertices.push_back({ b[0], b[1], baseHeight, 0,         { nx, ny, 0 }, random, alongB, record.usage, 0 });
					data.vertices.push_back({ b[0], b[1], roofHeight, roofAbove, { nx, ny, 0 }, random, alongB, record.usage, 0 });
					data.vertices.push_back({ a[0], a[1], roofHeight, roofAbove, { nx, ny, 0 }, random, alongA, record.usage, 0 });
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
			if (!database->Read(TileId(TileLayer::Building, key.z, key.x, key.y), [&](const uint8_t* bytes, size_t size) { return DecodeBuildings(bytes, size, data->tile); })) return nullptr;
			BuildBuildingMesh(*data, TileMeters(key));
			return data;
		};
	}

	std::function<std::unique_ptr<ImageData>(const TileKey&)> MakeVWorldLoader(const std::wstring& apiKey, MapStyle style)
	{
		// 스레드마다 연결을 하나 만들어 계속 사용 (타일마다 새로 연결하지 않음)
		struct Connection {
			HINTERNET session = nullptr, server = nullptr;
			Connection()
			{
				session = WinHttpOpen(L"SHPViewer/2.0", WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY, WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
				if (session) { WinHttpSetTimeouts(session, 5000, 5000, 10000, 10000); server = WinHttpConnect(session, L"api.vworld.kr", INTERNET_DEFAULT_HTTPS_PORT, 0); }
			}
			~Connection() { if (server) WinHttpCloseHandle(server); if (session) WinHttpCloseHandle(session); }
		};
		auto connection = std::make_shared<Connection>();
		std::wstring layer = style == MapStyle::Satellite ? L"Satellite" : L"Base", extension = style == MapStyle::Satellite ? L"jpeg" : L"png";
		return [connection, apiKey, layer, extension](const TileKey& key) -> std::unique_ptr<ImageData> {
			if (!connection->server || apiKey.empty()) return nullptr;
			std::wstring path = L"/req/wmts/1.0.0/" + apiKey + L"/" + layer + L"/" + std::to_wstring(key.z) + L"/" + std::to_wstring(key.y) + L"/" + std::to_wstring(key.x) + L"." + extension;
			HINTERNET request = WinHttpOpenRequest(connection->server, L"GET", path.c_str(), nullptr, WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES, WINHTTP_FLAG_SECURE);
			if (!request) return nullptr;
			std::vector<uint8_t> bytes;
			DWORD status = 0, statusSize = sizeof(status);
			if (WinHttpSendRequest(request, WINHTTP_NO_ADDITIONAL_HEADERS, 0, WINHTTP_NO_REQUEST_DATA, 0, 0, 0) && WinHttpReceiveResponse(request, nullptr)
				&& WinHttpQueryHeaders(request, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER, WINHTTP_HEADER_NAME_BY_INDEX, &status, &statusSize, WINHTTP_NO_HEADER_INDEX) && status == 200) {
				DWORD available = 0;
				while (WinHttpQueryDataAvailable(request, &available) && available > 0) {
					size_t offset = bytes.size(); DWORD read = 0;
					bytes.resize(offset + available);
					if (!WinHttpReadData(request, bytes.data() + offset, available, &read)) { bytes.clear(); break; }
					bytes.resize(offset + read);
				}
			}
			WinHttpCloseHandle(request);
			if (bytes.empty()) return nullptr;
			auto image = std::make_unique<ImageData>();
			int channels = 0;
			unsigned char* pixels = stbi_load_from_memory(bytes.data(), static_cast<int>(bytes.size()), &image->width, &image->height, &channels, 4); // 압축도 이 스레드에서 풀어 화면이 끊기지 않게 함
			if (!pixels) return nullptr;
			image->pixels.assign(pixels, pixels + static_cast<size_t>(image->width) * image->height * 4);
			stbi_image_free(pixels);
			return image;
		};
	}

	float InterpolateHeight(const TerrainTile& tile, double u, double v)
	{
		double gx = std::clamp(u, 0.0, 1.0) * (kGridSize - 1), gy = std::clamp(v, 0.0, 1.0) * (kGridSize - 1);
		int32_t x = (std::min)(static_cast<int32_t>(gx), kGridSize - 2), y = (std::min)(static_cast<int32_t>(gy), kGridSize - 2);
		float fu = static_cast<float>(gx - x), fv = static_cast<float>(gy - y);
		float h00 = UnpackHeight(tile.At(x, y)), h11 = UnpackHeight(tile.At(x + 1, y + 1));
		if (fu >= fv) { float h10 = UnpackHeight(tile.At(x + 1, y)); return h00 + (h10 - h00) * fu + (h11 - h10) * fv; }
		float h01 = UnpackHeight(tile.At(x, y + 1));
		return h00 + (h01 - h00) * fv + (h11 - h01) * fu;
	}
}
