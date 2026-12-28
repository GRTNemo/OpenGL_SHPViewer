#include <pch.h>
#include "World/TileLoader.h"
#include "World/GlUtil.h"
#include <sqlite3.h>
#include <winhttp.h>
#include "Map/stb_image.h"

namespace World
{
	namespace
	{
		// 읽기 전용으로 연 타일 파일. 스레드마다 연결 하나
		class TileDatabase
		{
		public:
			explicit TileDatabase(const std::string& path)
			{
				if (sqlite3_open_v2(path.c_str(), &m_database, SQLITE_OPEN_READONLY | SQLITE_OPEN_NOMUTEX, nullptr) != SQLITE_OK) return;
				sqlite3_busy_timeout(m_database, 5000); // 변환기가 고치는 중이면 기다림
				sqlite3_exec(m_database, "PRAGMA mmap_size=4294967296", nullptr, nullptr, nullptr);
				sqlite3_prepare_v2(m_database, "SELECT data FROM tiles WHERE id=?", -1, &m_select, nullptr);
			}
			~TileDatabase()
			{
				sqlite3_finalize(m_select);
				sqlite3_close(m_database);
			}
			// 타일 하나를 찾아 decode(바이트, 크기)에 넘김. 없거나 decode가 false면 false
			template <class Decode> bool Read(int64_t id, Decode decode)
			{
				if (!m_select) return false;
				sqlite3_bind_int64(m_select, 1, id);
				bool isRead = sqlite3_step(m_select) == SQLITE_ROW
					&& decode(static_cast<const uint8_t*>(sqlite3_column_blob(m_select, 0)), static_cast<size_t>(sqlite3_column_bytes(m_select, 0)));
				sqlite3_reset(m_select);
				return isRead;
			}
		private:
			sqlite3* m_database    = nullptr;
			sqlite3_stmt* m_select = nullptr; // id로 타일을 찾는 문장. 파일을 못 열었으면 nullptr
		};

		// 타일 가운데 위도에서 한 변의 실제 길이 (m)
		double GetTileMeters(const TileKey& key)
		{
			double latitude = Geo::TileToLonLat({ key.x + 0.5, key.y + 0.5 }, key.z).y;
			return 2.0 * Geo::kPi * Geo::kSemiMajor * std::cos(latitude * Geo::kDegToRad) / std::ldexp(1.0, key.z);
		}
	}

	// 지형 타일을 읽고 칸마다 기울기를 계산하는 함수 만들기
	std::function<std::unique_ptr<TerrainData>(const TileKey&)> MakeTerrainLoader(const std::string& utf8Path, const std::string& utf8WorldPath, bool isFlat)
	{
		auto database = std::make_shared<TileDatabase>(utf8Path), world = std::make_shared<TileDatabase>(utf8WorldPath);
		return [database, world, isFlat](const TileKey& key) -> std::unique_ptr<TerrainData> {
			auto data = std::make_unique<TerrainData>();
			// 넓은 줌은 우리나라와 이웃 나라를 합쳐 둔 전 세계 파일을 먼저 찾음
			const int64_t id = GetTileId(TileLayer::Terrain, key.z, key.x, key.y);
			auto decode = [&](const uint8_t* bytes, size_t size) { return DecodeTerrain(bytes, size, data->tile); };
			if (world->Read(id, decode)) data->tile.step = key.z <= kWorldTerrainMaxZoom ? kWorldHeightStep : kHeightStep;
			else if (!database->Read(id, decode)) return nullptr;
			if (isFlat) {
				for (uint16_t& value : data->tile.heights) value = PackHeight(FlattenHeight(value * data->tile.step + kHeightBase));
				data->tile.step = kHeightStep;
				data->normals.assign(kGridSize * kGridSize * 2, 128); // 기울기 없음
				data->maxHeight = kFlatHeight;
				return data;
			}
			const float step     = data->tile.step;
			const float cellSize = static_cast<float>(GetTileMeters(key) / (kGridSize - 1)); // 한 칸의 길이 (m)

			// 이웃 칸과의 높이 차이로 땅이 바라보는 방향을 구함
			data->normals.resize(kGridSize * kGridSize * 2);
			uint16_t low = 65535, high = 0;
			for (int32_t row = 0; row < kGridSize; row++) {
				for (int32_t column = 0; column < kGridSize; column++) {
					float east  = (static_cast<float>(data->tile.GetValue(column - 1, row)) - data->tile.GetValue(column + 1, row)) * step / (2.0f * cellSize);
					float north = (static_cast<float>(data->tile.GetValue(column, row + 1)) - data->tile.GetValue(column, row - 1)) * step / (2.0f * cellSize);
					float scale = 1.0f / std::sqrt(east * east + north * north + 1.0f);
					uint8_t* target = &data->normals[(static_cast<size_t>(row) * kGridSize + column) * 2];
					target[0] = static_cast<uint8_t>(std::lround((east * scale * 0.5f + 0.5f) * 255.0f));
					target[1] = static_cast<uint8_t>(std::lround((north * scale * 0.5f + 0.5f) * 255.0f));
					uint16_t value = data->tile.GetValue(column, row);
					low  = (std::min)(low, value);
					high = (std::max)(high, value);
				}
			}
			data->minHeight = low * step + kHeightBase;
			data->maxHeight = high * step + kHeightBase;
			return data;
		};
	}

	// 외곽선과 지붕 삼각형으로 그릴 정점을 만듦. 벽은 변마다 사각형 하나
	void BuildBuildingMesh(BuildingData& data, double tileMeters)
	{
		const BuildingTile& tile = data.tile;
		const float metersPerUnit = static_cast<float>(tileMeters * tile.header.range / 32767.0);
		// 정점 수를 먼저 세어 메모리를 한 번에 잡음 (지붕 1개 + 벽 4개)
		size_t vertexCount = 0, indexCount = 0;
		for (const BuildingRecord& record : tile.records) {
			vertexCount += record.vertexCount * 5ull;
			indexCount  += record.indexCount + record.vertexCount * 6ull;
		}
		data.vertices.clear();
		data.indices.clear();
		data.vertices.reserve(vertexCount);
		data.indices.reserve(indexCount);
		data.minHeight = 1e9f;
		data.maxHeight = -1e9f;

		size_t point = 0, ring = 0, index = 0; // 이 건물의 첫 정점, 첫 고리, 첫 정점 번호
		for (const BuildingRecord& record : tile.records) {
			const int16_t* position = &tile.positions[point * 2];
			const float roof = record.ground + record.height;
			const uint16_t roofHeight = PackHeight(roof), baseHeight = PackHeight(record.lowest - 0.5f); // 바닥 틈이 보이지 않게 조금 더 내림
			const uint16_t roofAbove = static_cast<uint16_t>((std::min)(record.height / kHeightStep, 65535.0f));
			const uint16_t buildingIndex = static_cast<uint16_t>(&record - tile.records.data());
			const uint8_t random = static_cast<uint8_t>((record.recordId * 2654435761u) >> 24);
			data.minHeight = (std::min)(data.minHeight, record.lowest);
			data.maxHeight = (std::max)(data.maxHeight, roof);

			// 지붕
			uint32_t first = static_cast<uint32_t>(data.vertices.size());
			for (uint32_t i = 0; i < record.vertexCount; i++)
				data.vertices.push_back({ position[i * 2], position[i * 2 + 1], roofHeight, roofAbove, { 0, 0 }, random, record.usage, 0, buildingIndex });
			for (uint32_t i = 0; i < record.indexCount; i++) data.indices.push_back(first + tile.indices[index + i]);
			// 벽: 바깥 고리는 반시계, 구멍은 시계 방향이라 진행 방향의 오른쪽이 항상 바깥
			uint32_t start = 0;
			for (uint32_t ringIndex = 0; ringIndex < record.ringCount; ringIndex++) {
				uint32_t count = tile.ringSizes[ring + ringIndex];
				float along = 0.0f; // 고리를 따라 잰 거리 (m)
				for (uint32_t i = 0; i < count; i++) {
					const int16_t* from = position + (start + i) * 2;
					const int16_t* to   = position + (start + (i + 1) % count) * 2;
					float deltaX = static_cast<float>(to[0] - from[0]), deltaY = static_cast<float>(to[1] - from[1]);
					float length = std::sqrt(deltaX * deltaX + deltaY * deltaY); // 저장 단위
					if (length < 0.5f) continue;
					int8_t normalX = static_cast<int8_t>(std::lround(deltaY / length * 127.0f));
					int8_t normalY = static_cast<int8_t>(std::lround(-deltaX / length * 127.0f));
					uint16_t alongFrom = static_cast<uint16_t>((std::min)(along * 10.0f, 65535.0f));
					along += length * metersPerUnit;
					uint16_t alongTo = static_cast<uint16_t>((std::min)(along * 10.0f, 65535.0f));
					uint32_t firstWall = static_cast<uint32_t>(data.vertices.size());
					data.vertices.push_back({ from[0], from[1], baseHeight, 0,         { normalX, normalY }, random, record.usage, alongFrom, buildingIndex });
					data.vertices.push_back({ to[0],   to[1],   baseHeight, 0,         { normalX, normalY }, random, record.usage, alongTo,   buildingIndex });
					data.vertices.push_back({ to[0],   to[1],   roofHeight, roofAbove, { normalX, normalY }, random, record.usage, alongTo,   buildingIndex });
					data.vertices.push_back({ from[0], from[1], roofHeight, roofAbove, { normalX, normalY }, random, record.usage, alongFrom, buildingIndex });
					data.indices.insert(data.indices.end(), { firstWall, firstWall + 1, firstWall + 2, firstWall, firstWall + 2, firstWall + 3 });
				}
				start += count;
			}
			point += record.vertexCount;
			ring  += record.ringCount;
			index += record.indexCount;
		}
	}

	void FlattenBuildings(BuildingTile& tile)
	{
		for (BuildingRecord& record : tile.records) record.ground = record.lowest = kFlatHeight;
	}

	// 건물 타일을 읽고 그릴 정점까지 만드는 함수 만들기
	std::function<std::unique_ptr<BuildingData>(const TileKey&)> MakeBuildingLoader(const std::string& utf8Path, bool isFlat)
	{
		auto database = std::make_shared<TileDatabase>(utf8Path);
		return [database, isFlat](const TileKey& key) -> std::unique_ptr<BuildingData> {
			auto data = std::make_unique<BuildingData>();
			if (!database->Read(GetTileId(TileLayer::Building, key.z, key.x, key.y),
				[&](const uint8_t* bytes, size_t size) { return DecodeBuildings(bytes, size, data->tile); })) return nullptr;
			if (isFlat) FlattenBuildings(data->tile);
			BuildBuildingMesh(*data, GetTileMeters(key));
			return data;
		};
	}

	// 타일에 든 건물들의 속성을 원본에서 읽는 함수 만들기. 결과는 건물과 같은 순서이고 타일이 없으면 빈 목록
	std::function<std::unique_ptr<std::vector<BuildingFacts>>(const TileKey&)> MakeFactsLoader(const std::string& utf8Path, FactsReader readFacts)
	{
		auto database = std::make_shared<TileDatabase>(utf8Path);
		return [database, readFacts](const TileKey& key) {
			BuildingTile tile;
			auto facts = std::make_unique<std::vector<BuildingFacts>>();
			if (database->Read(GetTileId(TileLayer::Building, key.z, key.x, key.y),
				[&](const uint8_t* bytes, size_t size) { return DecodeBuildings(bytes, size, tile); })) *facts = readFacts(tile.records);
			return facts;
		};
	}

	// 타일이 하나라도 든 파일인지 열어서 확인
	bool HasTiles(const std::string& utf8Path)
	{
		sqlite3* database    = nullptr;
		sqlite3_stmt* select = nullptr;
		// 고치다 만 기록이 남아 있으면 쓸 수 있게 열어야 SQLite가 원래대로 되돌림
		const std::string journal = utf8Path + "-journal";
		const bool isUnfinished = GetFileAttributesW(CA2W(journal.c_str(), CP_UTF8)) != INVALID_FILE_ATTRIBUTES;
		bool isOk = sqlite3_open_v2(utf8Path.c_str(), &database, isUnfinished ? SQLITE_OPEN_READWRITE : SQLITE_OPEN_READONLY, nullptr) == SQLITE_OK
			&& sqlite3_busy_timeout(database, 5000) == SQLITE_OK
			&& sqlite3_prepare_v2(database, "SELECT id FROM tiles LIMIT 1", -1, &select, nullptr) == SQLITE_OK && sqlite3_step(select) == SQLITE_ROW;
		sqlite3_finalize(select);
		sqlite3_close(database);
		return isOk;
	}

	// 타일 하나의 압축된 데이터를 그대로 읽음. 부를 때마다 파일을 새로 엶
	bool ReadBlob(const std::string& utf8Path, TileLayer layer, const TileKey& key, std::vector<uint8_t>& bytes)
	{
		return TileDatabase(utf8Path).Read(GetTileId(layer, key.z, key.x, key.y), [&](const uint8_t* data, size_t size) {
			bytes.assign(data, data + size);
			return true;
		});
	}

	// JPEG·PNG를 RGBA로 풀기. 실패하면 nullptr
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

	// 비치는 그림은 색에 투명도를 미리 곱해 가장자리에 다른 색이 배어 나오지 않게 하고, 나머지는 완전히 불투명하게 함
	static void PrepareAlpha(ImageData& image, bool isTransparent)
	{
		for (size_t i = 0; i + 3 < image.pixels.size(); i += 4) {
			uint8_t* pixel = &image.pixels[i];
			if (!isTransparent) pixel[3] = 255;
			else for (int32_t channel = 0; channel < 3; channel++) pixel[channel] = static_cast<uint8_t>((pixel[channel] * pixel[3] + 127) / 255);
		}
	}

	// 글 안의 표시(mark)를 모두 value로 바꿈
	static void Replace(std::wstring& text, const std::wstring& mark, const std::wstring& value)
	{
		for (size_t place = text.find(mark); place != std::wstring::npos; place = text.find(mark, place + value.size())) text.replace(place, mark.size(), value);
	}

	void Downloads::SetError(int32_t source, const std::wstring& text)
	{
		std::lock_guard<std::mutex> lock(m_mutex);
		std::wstring& error = m_errors[source];
		if (text != error && !text.empty()) Log("지도 그림을 받지 못함: " + std::string(CW2A(text.c_str())));
		error = text;
	}

	// 서버가 그림 대신 보낸 안내문에서 이유만 꺼냄. 안내문이 아니면 빈 글
	static std::wstring FindRefusal(const std::vector<uint8_t>& bytes)
	{
		if (bytes.empty() || bytes[0] != '<') return L"";
		const std::string text(bytes.begin(), bytes.end()), startMark = "<![CDATA[";
		const size_t start = text.find(startMark), end = text.find("]]>");
		if (start == std::string::npos || end == std::string::npos || end < start) return L"알 수 없는 응답";
		return std::wstring(CA2W(text.substr(start + startMark.size(), end - start - startMark.size()).c_str(), CP_UTF8));
	}

	// 받는 중인 요청을 모두 닫아 기다리던 스레드를 풀어 줌
	void Downloads::Cancel()
	{
		std::lock_guard<std::mutex> lock(m_mutex);
		m_isStopped = true;
		for (void* request : m_requests) WinHttpCloseHandle(request);
		m_requests.clear();
	}

	// 지도 그림을 서버에서 받거나 전 세계 타일 파일에서 읽는 함수 만들기
	std::function<std::unique_ptr<ImageData>(const TileKey&)> MakeImageLoader(const std::wstring& apiKey, const std::string& utf8WorldPath,
		std::shared_ptr<Downloads> downloads)
	{
		// 스레드마다 서버별 연결을 하나씩 만들어 계속 사용 (타일마다 새로 연결하지 않음)
		struct Connection
		{
			HINTERNET session = nullptr;                          // 이 스레드의 연결 설정
			std::unordered_map<std::wstring, HINTERNET> servers;  // 서버 주소 -> 연결
			Connection()
			{
				session = WinHttpOpen(L"SHPViewer/2.0", WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY, WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
				if (session) WinHttpSetTimeouts(session, 5000, 5000, 10000, 10000); // 주소 찾기, 연결, 보내기, 받기 (ms)
			}
			~Connection()
			{
				for (auto& [name, server] : servers) if (server) WinHttpCloseHandle(server);
				if (session) WinHttpCloseHandle(session);
			}
			HINTERNET Connect(const std::wstring& name) // 처음 쓰는 서버면 연결을 만듦. 만들지 못하면 nullptr
			{
				if (!session) return nullptr;
				HINTERNET& server = servers[name];
				if (!server) server = WinHttpConnect(session, name.c_str(), INTERNET_DEFAULT_HTTPS_PORT, 0);
				return server;
			}
		};
		auto connection = std::make_shared<Connection>();
		auto world = std::make_shared<TileDatabase>(utf8WorldPath);
		return [connection, apiKey, world, downloads](const TileKey& key) -> std::unique_ptr<ImageData> {
			const ImageSource* source = GetImageSource(key.layer);
			if (!source) return std::make_unique<ImageData>();

			// 전 세계 사진
			if (source->IsFile()) {
				std::unique_ptr<ImageData> image;
				world->Read(GetTileId(TileLayer::WorldImage, key.z, key.x, key.y), [&](const uint8_t* bytes, size_t size) {
					image = DecodeImage(std::vector<uint8_t>(bytes, bytes + size));
					return true;
				});
				if (!image) return std::make_unique<ImageData>();
				PrepareAlpha(*image, source->isTransparent);
				return image;
			}

			// 주소 만들기. 인증키는 브이월드에만 보냄
			std::wstring path = source->path;
			if (path.find(L"{key}") != std::wstring::npos) {
				const bool isVWorld = source->server == L"api.vworld.kr";
				if (!isVWorld || apiKey.empty()) {
					downloads->SetError(key.layer, source->name + (isVWorld ? L": 인증키가 없음" : L": {key}는 브이월드 주소에만 쓸 수 있음"));
					return nullptr;
				}
				Replace(path, L"{key}", apiKey);
			}
			Replace(path, L"{z}", std::to_wstring(key.z));
			Replace(path, L"{x}", std::to_wstring(key.x));
			Replace(path, L"{y}", std::to_wstring(key.y));

			// 요청 보내기
			HINTERNET server = connection->Connect(source->server);
			if (!server) return nullptr;
			HINTERNET request = WinHttpOpenRequest(server, L"GET", path.c_str(), nullptr, WINHTTP_NO_REFERER,
				WINHTTP_DEFAULT_ACCEPT_TYPES, WINHTTP_FLAG_SECURE);
			if (!request) return nullptr;
			DWORD redirectPolicy = WINHTTP_OPTION_REDIRECT_POLICY_NEVER; // 인증키가 든 주소가 다른 서버로 넘어가지 않게 함
			if (source->path.find(L"{key}") != std::wstring::npos) WinHttpSetOption(request, WINHTTP_OPTION_REDIRECT_POLICY, &redirectPolicy, sizeof(redirectPolicy));
			if (!downloads->Add(request)) { WinHttpCloseHandle(request); return nullptr; }
			std::vector<uint8_t> bytes;
			DWORD status = 0, statusSize = sizeof(status);
			if (WinHttpSendRequest(request, WINHTTP_NO_ADDITIONAL_HEADERS, 0, WINHTTP_NO_REQUEST_DATA, 0, 0, 0) && WinHttpReceiveResponse(request, nullptr)
				&& WinHttpQueryHeaders(request, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER, WINHTTP_HEADER_NAME_BY_INDEX,
					&status, &statusSize, WINHTTP_NO_HEADER_INDEX)
				&& status == 200) {
				// 도착한 만큼씩 이어 붙임
				DWORD available = 0;
				while (true) {
					if (!WinHttpQueryDataAvailable(request, &available)) { bytes.clear(); break; } // 받다가 끊긴 그림은 버림
					if (available == 0) break;
					size_t offset = bytes.size();
					DWORD readSize = 0;
					bytes.resize(offset + available);
					if (!WinHttpReadData(request, bytes.data() + offset, available, &readSize)) { bytes.clear(); break; }
					bytes.resize(offset + readSize);
				}
			}
			if (downloads->Remove(request)) WinHttpCloseHandle(request);
			if (status == 404 || status == 564) return std::make_unique<ImageData>(); // 서버에 없는 그림
			if (bytes.empty()) { // 받지 못한 그림은 잠시 뒤에 다시 받음
				downloads->SetError(key.layer, source->name + L": "
					+ (status == 0 ? L"서버에 연결하지 못함" : status == 200 ? L"받다가 끊김" : L"HTTP " + std::to_wstring(status)));
				return nullptr;
			}
			const std::wstring refusal = FindRefusal(bytes); // 인증키가 틀리면 200과 함께 이유를 적은 XML을 보냄
			downloads->SetError(key.layer, refusal.empty() ? L"" : source->name + L": " + refusal);
			if (!refusal.empty()) return nullptr;
			std::unique_ptr<ImageData> image = DecodeImage(bytes); // 압축도 이 스레드에서 풀어 화면이 끊기지 않게 함
			if (image) PrepareAlpha(*image, source->isTransparent);
			return image;
		};
	}

	// 파일에 없는 지형 타일이 바다인지. false면 자료가 끝난 곳
	bool IsSeaTile(const TileKey& missing, bool hasWorldFile)
	{
		if (!hasWorldFile || missing.z <= 8) return true; // 0~8은 전 세계가 다 있으므로 없으면 바다
		glm::dvec2 center = Geo::TileToLonLat({ missing.x + 0.5, missing.y + 0.5 }, missing.z);
		return IsSouthKorea(center.x, center.y) && !(center.y > 37.5 && center.x > 126.0 && center.x < 128.45); // 휴전선 근처의 빈칸은 바다가 아님
	}

	// 읽을 타일 파일 정하기. utf8WorldPath가 비었으면 전 세계 파일 없이 사용
	void HeightReader::Initialize(const std::string& utf8Path, const std::string& utf8WorldPath, bool isFlat)
	{
		m_load = MakeTerrainLoader(utf8Path, utf8WorldPath, isFlat);
		m_tiles.clear();
		m_hasWorldFile = !utf8WorldPath.empty();
	}

	// 가장 자세한 타일부터 넓은 타일로 올라가며 처음 찾은 타일로 높이를 계산
	float HeightReader::GetHeight(double longitude, double latitude)
	{
		if (std::abs(latitude) > 85.05) return 0.0f;
		glm::dvec2 position = Geo::LonLatToTile({ longitude, latitude }, kTerrainMaxZoom);
		if (m_tiles.size() > 256) m_tiles.clear(); // 메모리가 계속 늘지 않게 함
		for (TileKey key{ kTerrainMaxZoom, static_cast<int32_t>(std::floor(position.x)), static_cast<int32_t>(std::floor(position.y)) };
			key.z >= 0; key = key.GetParent()) {
			auto found = m_tiles.find(key.GetId());
			if (found == m_tiles.end()) found = m_tiles.emplace(key.GetId(), m_load(key)).first;
			if (!found->second) {
				if (IsSeaTile(key, m_hasWorldFile)) return 0.0f;
				continue;
			}
			double scale = std::ldexp(1.0, key.z - kTerrainMaxZoom);
			return InterpolateHeight(found->second->tile, position.x * scale - key.x, position.y * scale - key.y);
		}
		return 0.0f;
	}

	// 타일 안 위치(0~1)의 높이. 칸을 북서-남동 대각선으로 나눈 삼각형 위에서 계산해 화면과 같게 함
	float InterpolateHeight(const TerrainTile& tile, double u, double v)
	{
		double gridX = std::clamp(u, 0.0, 1.0) * (kGridSize - 1), gridY = std::clamp(v, 0.0, 1.0) * (kGridSize - 1);
		int32_t x = (std::min)(static_cast<int32_t>(gridX), kGridSize - 2), y = (std::min)(static_cast<int32_t>(gridY), kGridSize - 2);
		float cellU = static_cast<float>(gridX - x), cellV = static_cast<float>(gridY - y); // 칸 안 위치 (0~1)
		float northWest = tile.GetHeight(x, y), southEast = tile.GetHeight(x + 1, y + 1);
		if (cellU >= cellV) {
			float northEast = tile.GetHeight(x + 1, y);
			return northWest + (northEast - northWest) * cellU + (southEast - northEast) * cellV;
		}
		float southWest = tile.GetHeight(x, y + 1);
		return northWest + (southWest - northWest) * cellV + (southEast - southWest) * cellU;
	}
}
