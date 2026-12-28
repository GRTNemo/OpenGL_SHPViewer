#pragma once
#include <cstdint>
#include <cstring>
#include <cmath>
#include <algorithm>
#include <vector>
#include <zlib.h>

// 변환된 타일 파일(SQLite)의 형식. 뷰어와 변환 프로그램이 함께 사용한다.
//   tiles(id INTEGER PRIMARY KEY, data BLOB)  id = 레이어·줌·x·y를 한 정수로 묶은 값, data = zlib 압축
//   source(id, kind, path, size, modified, records)  원본 SHP 목록
//   meta(name, value)
// 타일 번호는 WMTS와 같은 웹 메르카토르 줌/x/y
namespace World
{
	enum class TileLayer : int32_t { Terrain = 1, Building = 2, WorldImage = 3, PolarImage = 4, PolarHeight = 5 }; // 3~5는 전 세계 타일 파일에만 있음

	inline int64_t GetTileId(TileLayer layer, int32_t z, int32_t x, int32_t y)
	{
		return (static_cast<int64_t>(layer) << 58) | (static_cast<int64_t>(z) << 52) | (static_cast<int64_t>(x) << 26) | y;
	}

	constexpr int32_t kTerrainMaxZoom  = 15; // 가장 자세한 지형 타일 (한 칸 약 15m)
	constexpr int32_t kTerrainMinZoom  = 5;  // 우리나라 타일 파일의 가장 넓은 줌 (그보다 넓은 줌은 전 세계 타일 파일에 있음)
	constexpr int32_t kBuildingMaxZoom = 15; // 모든 건물이 들어 있는 줌
	constexpr int32_t kBuildingMinZoom = 12; // 큰 건물만 들어 있는 가장 넓은 타일

	// ---- 지형 타일: 65x65 높이 격자 + 바깥 한 줄(법선 계산용) ----
	constexpr int32_t kGridSize   = 65;
	constexpr int32_t kGridStride = kGridSize + 2;
	constexpr float   kHeightStep = 0.05f;    // 높이 저장 단위 (m)
	constexpr float   kHeightBase = -200.0f;  // 저장할 수 있는 가장 낮은 높이

	// 전 세계 타일 파일(world.tiles): 넓은 줌의 지형과 그림. 에베레스트까지 담으려고 높이 단위가 크다
	constexpr int32_t kWorldTerrainMaxZoom = 11; // 0~8은 전 세계, 9~11은 한반도 둘레만
	constexpr int32_t kWorldImageMaxZoom   = 7;
	constexpr float   kWorldHeightStep     = 0.25f;

	inline uint16_t PackHeight(float height)    { return static_cast<uint16_t>(std::clamp(std::lround((height - kHeightBase) / kHeightStep), 0L, 65535L)); }
	inline float    UnpackHeight(uint16_t value) { return value * kHeightStep + kHeightBase; }

	struct TerrainTile
	{
		float   step = kHeightStep; // 높이 저장 단위. 파일에 따라 정해지며 저장하지 않음
		float   GetHeight(int32_t column, int32_t row) const { return GetValue(column, row) * step + kHeightBase; }
		uint8_t childMask = 0; // 자식 타일 존재 여부 (비트 0: 왼쪽 위, 1: 오른쪽 위, 2: 왼쪽 아래, 3: 오른쪽 아래)
		std::vector<uint16_t> heights = std::vector<uint16_t>(kGridStride * kGridStride); // 북서쪽부터, 행 우선
		uint16_t  GetValue(int32_t column, int32_t row) const { return heights[(row + 1) * kGridStride + column + 1]; } // -1 ~ 65
		uint16_t& GetValue(int32_t column, int32_t row)       { return heights[(row + 1) * kGridStride + column + 1]; }
	};

	// ---- 건물 타일: 바닥 외곽선과 지붕 삼각형만 저장하고 벽은 읽을 때 만든다 ----
	struct BuildingTileHeader
	{
		uint32_t version = 1;
		uint32_t buildingCount = 0, vertexCount = 0, ringCount = 0, indexCount = 0;
		float    range = 1.0f; // 좌표 32767이 나타내는 거리 (타일 한 변 = 1, 타일 중심 기준)
	};
	enum class HeightSource : uint8_t { Height = 0, Floors = 1, Estimated = 2 }; // 높이를 어디서 얻었는지
	struct BuildingRecord
	{
		uint32_t recordId;     // 원본 SHP/DBF 레코드 번호 (0부터)
		uint16_t sourceId;     // source 테이블 번호
		uint8_t  heightSource;
		uint8_t  usage;        // 건물 용도 코드 앞 두 자리
		float    ground;       // 건물이 놓이는 지형 높이
		float    lowest;       // 외곽선이 닿는 가장 낮은 지형 높이 (벽을 여기까지 내림)
		float    height;       // 건물 높이
		uint16_t vertexCount, ringCount, indexCount, reserved;
	};
	struct BuildingTile
	{
		BuildingTileHeader header;
		std::vector<BuildingRecord> records;
		std::vector<int16_t>  positions;  // x(동쪽), y(북쪽) 쌍
		std::vector<uint16_t> ringSizes;  // 고리마다 정점 수. 바깥 고리는 반시계, 구멍은 시계 방향
		std::vector<uint16_t> indices;    // 건물 안 정점 번호, 지붕 삼각형 (위에서 볼 때 반시계)
	};

	// ---- 압축 ----
	inline std::vector<uint8_t> Compress(const std::vector<uint8_t>& raw)
	{
		uLongf size = compressBound(static_cast<uLong>(raw.size()));
		std::vector<uint8_t> packed(size + 4);
		uint32_t rawSize = static_cast<uint32_t>(raw.size());
		memcpy(packed.data(), &rawSize, 4);
		if (compress2(packed.data() + 4, &size, raw.data(), static_cast<uLong>(raw.size()), 6) != Z_OK) return {};
		packed.resize(size + 4);
		return packed;
	}
	inline bool Decompress(const uint8_t* packed, size_t packedSize, std::vector<uint8_t>& raw)
	{
		if (packedSize < 4) return false;
		uint32_t rawSize;
		memcpy(&rawSize, packed, 4);
		if (rawSize > 512u * 1024 * 1024) return false; // 손상된 데이터 방지
		raw.resize(rawSize);
		uLongf size = rawSize;
		return uncompress(raw.data(), &size, packed + 4, static_cast<uLong>(packedSize - 4)) == Z_OK && size == rawSize;
	}

	inline std::vector<uint8_t> EncodeTerrain(const TerrainTile& tile)
	{
		// 옆 칸과의 차이를 저장하면 값이 작아져 잘 압축된다. 위·아래 바이트를 따로 모은다
		const size_t count = tile.heights.size();
		std::vector<uint8_t> raw(1 + count * 2);
		raw[0] = tile.childMask;
		for (int32_t row = 0; row < kGridStride; row++) {
			for (int32_t column = 0; column < kGridStride; column++) {
				size_t i = static_cast<size_t>(row) * kGridStride + column;
				uint16_t left = column > 0 ? tile.heights[i - 1] : 0, up = row > 0 ? tile.heights[i - kGridStride] : 0;
				uint16_t corner = column > 0 && row > 0 ? tile.heights[i - kGridStride - 1] : 0;
				int16_t delta = static_cast<int16_t>(tile.heights[i] - left - up + corner);
				uint16_t zigzag = static_cast<uint16_t>((delta << 1) ^ (delta >> 15));
				raw[1 + i] = static_cast<uint8_t>(zigzag & 0xFF);
				raw[1 + count + i] = static_cast<uint8_t>(zigzag >> 8);
			}
		}
		return Compress(raw);
	}
	inline bool DecodeTerrain(const uint8_t* data, size_t size, TerrainTile& tile)
	{
		std::vector<uint8_t> raw;
		const size_t count = tile.heights.size();
		if (!Decompress(data, size, raw) || raw.size() != 1 + count * 2) return false;
		tile.childMask = raw[0];
		for (int32_t row = 0; row < kGridStride; row++) {
			for (int32_t column = 0; column < kGridStride; column++) {
				size_t i = static_cast<size_t>(row) * kGridStride + column;
				uint16_t zigzag = static_cast<uint16_t>(raw[1 + i] | (raw[1 + count + i] << 8));
				int16_t delta = static_cast<int16_t>((zigzag >> 1) ^ -(zigzag & 1));
				uint16_t left = column > 0 ? tile.heights[i - 1] : 0, up = row > 0 ? tile.heights[i - kGridStride] : 0;
				uint16_t corner = column > 0 && row > 0 ? tile.heights[i - kGridStride - 1] : 0;
				tile.heights[i] = static_cast<uint16_t>(delta + left + up - corner);
			}
		}
		return true;
	}

	inline std::vector<uint8_t> EncodeBuildings(BuildingTile& tile)
	{
		tile.header.buildingCount = static_cast<uint32_t>(tile.records.size());
		tile.header.vertexCount   = static_cast<uint32_t>(tile.positions.size() / 2);
		tile.header.ringCount     = static_cast<uint32_t>(tile.ringSizes.size());
		tile.header.indexCount    = static_cast<uint32_t>(tile.indices.size());
		std::vector<uint8_t> raw;
		auto append = [&raw](const void* data, size_t size) { const uint8_t* bytes = static_cast<const uint8_t*>(data); raw.insert(raw.end(), bytes, bytes + size); };
		append(&tile.header, sizeof(tile.header));
		append(tile.records.data(),   tile.records.size() * sizeof(BuildingRecord));
		append(tile.positions.data(), tile.positions.size() * 2);
		append(tile.ringSizes.data(), tile.ringSizes.size() * 2);
		append(tile.indices.data(),   tile.indices.size() * 2);
		return Compress(raw);
	}
	inline bool DecodeBuildings(const uint8_t* data, size_t size, BuildingTile& tile)
	{
		std::vector<uint8_t> raw;
		if (!Decompress(data, size, raw) || raw.size() < sizeof(BuildingTileHeader)) return false;
		memcpy(&tile.header, raw.data(), sizeof(tile.header));
		const BuildingTileHeader& h = tile.header;
		size_t need = sizeof(h) + static_cast<size_t>(h.buildingCount) * sizeof(BuildingRecord) + static_cast<size_t>(h.vertexCount) * 4 + static_cast<size_t>(h.ringCount) * 2 + static_cast<size_t>(h.indexCount) * 2;
		if (h.version != 1 || raw.size() != need) return false;
		const uint8_t* cursor = raw.data() + sizeof(h);
		auto take = [&cursor](auto& target, size_t count) { target.resize(count); if (count) memcpy(target.data(), cursor, count * sizeof(target[0])); cursor += count * sizeof(target[0]); };
		take(tile.records, h.buildingCount);
		take(tile.positions, static_cast<size_t>(h.vertexCount) * 2);
		take(tile.ringSizes, h.ringCount);
		take(tile.indices, h.indexCount);
		return true;
	}
}
