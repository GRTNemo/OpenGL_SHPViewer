#include "Common.h"
#include "HeightLevel.h"
#include <CDT.h>
#include <fstream>
#include <numeric>

// 건물 SHP -> 건물 타일 (바닥 외곽선 + 지붕 삼각형 + 높이)
namespace
{
	// 1차로 모으는 건물 정보
	struct Entry
	{
		uint32_t tileX : 16, tileY : 16; // 건물 중심이 들어 있는 줌 15 타일
		uint32_t recordId;     // SHP 레코드 번호
		float    height;       // 건물 높이 (m)
		uint16_t sourceId;     // 건물 파일 번호
		uint8_t  heightSource; // 높이를 정한 방법 (World::HeightSource)
		uint8_t  usage;        // 건물 용도 코드 앞 두 자리
	};
	// 삼각형으로 나눈 건물 (좌표는 줌 15 타일 단위)
	struct Building
	{
		World::BuildingRecord record;    // 타일에 저장할 건물 정보
		std::vector<glm::dvec2> points;  // 외곽선의 점. 고리 순서대로 이어 붙임
		std::vector<uint16_t>   rings;   // 고리마다 점 수
		std::vector<uint16_t>   indices; // 지붕 삼각형의 점 번호
		double area = 0.0; // 바닥 넓이 (㎡)
		double size = 0.0; // 바닥 넓이의 제곱근과 높이 중 큰 값 (m)
	};

	// 높이: HEIGHT 값 -> 지상 층수 -> 바닥 넓이 순서로 정함
	float DecideHeight(double height, double floors, double area, uint8_t& source)
	{
		if (floors > 123.0 || floors < 0.0) floors = 0.0; // 국내에서 가장 높은 건물이 123층
		if (floors > 85.0 && height <= 0.5) floors = 0.0; // 높이 기록이 없는 86층 이상은 잘못 적힌 층수로 봄
		// 공장·교회처럼 층이 적은 건물은 한 층이 높을 수 있지만, 3층부터는 층수와 맞는 높이만 인정
		bool isHeightValid = height > 0.5 && height <= 555.0 &&
			(floors >= 3.0 ? height >= floors * 1.8 && height <= floors * 8.0 + 10.0 : floors > 0.0 ? height <= floors * 20.0 + 10.0 : height <= 100.0);
		if (isHeightValid) { source = static_cast<uint8_t>(World::HeightSource::Height); return static_cast<float>(height); }
		if (floors > 0.0)  { source = static_cast<uint8_t>(World::HeightSource::Floors); return static_cast<float>(floors * 3.3); }
		source = static_cast<uint8_t>(World::HeightSource::Estimated);
		return static_cast<float>(std::clamp(2.5 + std::sqrt(area) * 0.12, 3.0, 9.0));
	}

	// 고리의 넓이. 시계 반대 방향이면 양수
	double GetSignedArea(const std::vector<glm::dvec2>& ring)
	{
		double area = 0.0;
		for (size_t i = 0, j = ring.size() - 1; i < ring.size(); j = i++) area += ring[j].x * ring[i].y - ring[i].x * ring[j].y;
		return area * 0.5;
	}
	// 점이 고리 안에 있는지. 점에서 오른쪽으로 그은 선이 변과 홀수 번 만나면 안쪽
	bool IsInside(const std::vector<glm::dvec2>& ring, const glm::dvec2& point)
	{
		bool isInside = false;
		for (size_t i = 0, j = ring.size() - 1; i < ring.size(); j = i++)
			if ((ring[i].y > point.y) != (ring[j].y > point.y) &&
				point.x < (ring[j].x - ring[i].x) * (point.y - ring[i].y) / (ring[j].y - ring[i].y) + ring[i].x) isInside = !isInside;
		return isInside;
	}

	// 외곽선을 정리하고 지붕을 삼각형으로 나눔. 성공하면 빈 문자열, 실패하면 이유
	std::string BuildMesh(const ShapeView& shape, Building& building)
	{
		// 고리 정리: 겹친 점과 일직선 위의 점 제거 (m 단위, 동쪽 x·북쪽 y)
		double centerX = (shape.box[0] + shape.box[2]) * 0.5;
		double centerY = (shape.box[1] + shape.box[3]) * 0.5;
		std::vector<std::vector<glm::dvec2>> rings;
		for (int32_t part = 0; part < shape.partCount; part++) {
			std::vector<glm::dvec2> ring;
			for (int32_t i = shape.GetPartStart(part); i < shape.GetPartEnd(part); i++) {
				double x, y;
				shape.GetPoint(i, x, y);
				glm::dvec2 point(x - centerX, y - centerY);
				if (ring.empty() || glm::distance(ring.back(), point) > 0.02) ring.push_back(point);
			}
			while (ring.size() > 1 && glm::distance(ring.front(), ring.back()) <= 0.02) ring.pop_back();
			for (size_t i = 0; ring.size() > 3 && i < ring.size(); ) {
				glm::dvec2 previous  = ring[(i + ring.size() - 1) % ring.size()];
				glm::dvec2 current   = ring[i];
				glm::dvec2 next      = ring[(i + 1) % ring.size()];
				glm::dvec2 direction = next - previous;
				double length = glm::length(direction);
				// 앞뒤 점을 이은 선까지의 거리
				double gap    = length > 0.0 ? std::abs(direction.x * (current.y - previous.y) - direction.y * (current.x - previous.x)) / length : 1.0;
				if (gap < 0.02 && glm::dot(current - previous, next - current) > 0.0) ring.erase(ring.begin() + i);
				else i++;
			}
			if (ring.size() >= 3 && std::abs(GetSignedArea(ring)) > 0.05) rings.push_back(std::move(ring));
		}
		if (rings.empty()) return "넓이가 없는 도형";

		// 바깥 고리는 반시계, 구멍은 시계 방향으로 맞추고 넓이를 더함
		size_t pointTotal = 0;
		double area = 0.0;
		for (size_t i = 0; i < rings.size(); i++) { // 다른 고리 안에 홀수 번 들어 있으면 구멍
			int32_t depth = 0;
			if (rings.size() > 1)
				for (size_t j = 0; j < rings.size(); j++)
					if (i != j && IsInside(rings[j], (rings[i][0] + rings[i][1]) * 0.5)) depth++;
			double ringArea = GetSignedArea(rings[i]);
			if ((ringArea > 0.0) != (depth % 2 == 0)) std::reverse(rings[i].begin(), rings[i].end());
			area += depth % 2 == 0 ? std::abs(ringArea) : -std::abs(ringArea);
			pointTotal += rings[i].size();
		}
		if (pointTotal > 60000) return "점이 너무 많음"; // 점 번호를 16비트로 저장

		// 고리를 이어 붙여 점과 변 목록을 만듦
		std::vector<glm::dvec2> points;
		std::vector<CDT::Edge> edges;
		building.rings.clear();
		building.indices.clear();
		for (const auto& ring : rings) {
			uint32_t first = static_cast<uint32_t>(points.size());
			for (size_t i = 0; i < ring.size(); i++) {
				points.push_back(ring[i]);
				edges.push_back(CDT::Edge(first + static_cast<uint32_t>(i), first + static_cast<uint32_t>((i + 1) % ring.size())));
			}
			building.rings.push_back(static_cast<uint16_t>(ring.size()));
		}

		// 볼록한 도형은 부채꼴로 바로 나눔
		bool isConvex = rings.size() == 1;
		for (size_t i = 0; isConvex && i < points.size(); i++) {
			glm::dvec2 current   = points[i];
			glm::dvec2 next      = points[(i + 1) % points.size()];
			glm::dvec2 afterNext = points[(i + 2) % points.size()];
			isConvex = (next.x - current.x) * (afterNext.y - next.y) - (next.y - current.y) * (afterNext.x - next.x) > 0.0;
		}
		if (isConvex && points.size() > 4) { // 한 바퀴만 도는지 확인 (별 모양 방지)
			double turn = 0.0; // 꺾인 각도의 합 (라디안). 한 바퀴는 약 6.28
			for (size_t i = 0; i < points.size(); i++) {
				glm::dvec2 edge     = points[(i + 1) % points.size()] - points[i];
				glm::dvec2 nextEdge = points[(i + 2) % points.size()] - points[(i + 1) % points.size()];
				turn += std::atan2(edge.x * nextEdge.y - edge.y * nextEdge.x, glm::dot(edge, nextEdge));
			}
			isConvex = turn < 7.0;
		}
		if (isConvex) {
			for (size_t i = 1; i + 1 < points.size(); i++)
				building.indices.insert(building.indices.end(), { 0, static_cast<uint16_t>(i), static_cast<uint16_t>(i + 1) });
		}
		else { // 오목하거나 구멍이 있으면 외곽선을 변으로 고정한 삼각분할
			try {
				std::vector<CDT::V2d<double>> vertices;
				for (const glm::dvec2& point : points) vertices.push_back({ point.x, point.y });
				CDT::DuplicatesInfo info = CDT::RemoveDuplicatesAndRemapEdges(vertices, edges); // 고리끼리 닿은 점
				edges.erase(std::remove_if(edges.begin(), edges.end(), [](const CDT::Edge& edge) { return edge.v1() == edge.v2(); }), edges.end());
				std::vector<uint16_t> original(vertices.size()); // 합친 점 번호 -> 원래 점 번호
				for (size_t i = points.size(); i-- > 0; ) original[info.mapping[i]] = static_cast<uint16_t>(i);
				CDT::Triangulation<double> cdt(CDT::VertexInsertionOrder::Auto, CDT::IntersectingConstraintEdges::TryResolve, 1e-7);
				cdt.insertVertices(vertices);
				cdt.insertEdges(edges);
				cdt.eraseOuterTrianglesAndHoles();
				for (size_t i = original.size(); i < cdt.vertices.size(); i++) { // 외곽선이 스스로 만난 자리
					original.push_back(static_cast<uint16_t>(points.size()));
					points.push_back({ cdt.vertices[i].x, cdt.vertices[i].y });
				}
				for (const CDT::Triangle& triangle : cdt.triangles)
					for (int corner = 0; corner < 3; corner++) building.indices.push_back(original[triangle.vertices[corner]]);
			}
			catch (const std::exception& error) { return std::string("삼각분할 실패: ") + error.what(); }
			if (building.indices.empty()) return "삼각형이 만들어지지 않음";
		}
		if (points.size() > 65000 || building.indices.size() > 65535) return "삼각형이 너무 많음";

		// 줌 15 타일 좌표로 바꿔 저장
		building.points.resize(points.size());
		for (size_t i = 0; i < points.size(); i++)
			building.points[i] = Geo::LonLatToTile(Geo::GetTm5186().Inverse({ points[i].x + centerX, points[i].y + centerY }), World::kBuildingMaxZoom);
		building.area = area;
		building.size = (std::max)(std::sqrt((std::max)(area, 0.0)), static_cast<double>(building.record.height));
		return "";
	}

	// 건물 대신 대지 전체를 그린 도형인지. 기록된 건축면적보다 10배 넘게 크면서 안에 다른 건물이 여럿 있거나 지나치게 넓은 것
	// (넓기만 하고 안이 빈 것은 부속 건물의 면적이 적힌 경기장 같은 실제 건물일 수 있어 남겨 둠)
	bool IsWholeSite(const Building& building, double recordedArea, const std::vector<std::unique_ptr<Building>>& others)
	{
		if (building.area < 5000.0 || (recordedArea > 0.0 && building.area < recordedArea * 10.0)) return false;
		if (recordedArea > 0.0 && building.area > 60000.0) return true;
		const std::vector<glm::dvec2> outline(building.points.begin(), building.points.begin() + building.rings[0]);
		int32_t count = 0; // 안에 들어 있는 다른 건물 수
		for (const auto& other : others) {
			if (other.get() == &building || other->area > building.area * 0.5) continue;
			glm::dvec2 center(0.0);
			for (const glm::dvec2& point : other->points) center += point / static_cast<double>(other->points.size());
			if (IsInside(outline, center) && ++count >= 3) return true;
		}
		return false;
	}

	// 건물들을 타일 하나로 묶어 저장
	void StoreTile(TileStore& store, int32_t z, int32_t x, int32_t y, std::vector<const Building*>& buildings)
	{
		if (buildings.empty()) return;
		std::sort(buildings.begin(), buildings.end(), [](const Building* left, const Building* right) {
			return left->size != right->size ? left->size > right->size : left->record.recordId < right->record.recordId; // 큰 건물 먼저
		});
		World::BuildingTile tile;
		const double scale = std::ldexp(1.0, z - World::kBuildingMaxZoom); // 줌 15 타일 좌표 -> 이 줌의 타일 좌표
		const glm::dvec2 center(x + 0.5, y + 0.5);

		// 타일 가운데에서 가장 먼 점까지의 거리. 이 거리를 16비트 정수의 끝으로 씀
		double range = 0.5;
		for (const Building* building : buildings) {
			for (const glm::dvec2& point : building->points) {
				glm::dvec2 distance = glm::abs(point * scale - center);
				range = (std::max)({ range, distance.x, distance.y });
			}
		}
		tile.header.range = static_cast<float>(range * 1.0001);

		for (const Building* building : buildings) {
			tile.records.push_back(building->record);
			for (const glm::dvec2& point : building->points) {
				glm::dvec2 position = (point * scale - center) / static_cast<double>(tile.header.range) * 32767.0;
				tile.positions.push_back(static_cast<int16_t>(std::lround(position.x)));
				tile.positions.push_back(static_cast<int16_t>(std::lround(-position.y))); // 타일 y는 남쪽, 저장하는 y는 북쪽이 양수
			}
			tile.ringSizes.insert(tile.ringSizes.end(), building->rings.begin(), building->rings.end());
			tile.indices.insert(tile.indices.end(), building->indices.begin(), building->indices.end());
		}
		store.Put(World::GetTileId(World::TileLayer::Building, z, x, y), World::EncodeBuildings(tile));
	}
}

// 이미 만든 타일 파일에서 범위 안의 건물만 다시 만든다. 땅 높이는 저장된 지형을 쓴다
void UpdateBuildings(Options options, TileStore& store)
{
	const int32_t top   = World::kBuildingMinZoom;
	const int32_t zoom  = World::kBuildingMaxZoom;
	const int32_t scale = 1 << (zoom - top); // 가장 넓은 타일 한 변에 들어가는 줌 15 타일 수
	const glm::ivec2 first(glm::floor(Geo::LonLatToTile({ options.box[0], options.box[3] }, top)));
	const glm::ivec2 last(glm::floor(Geo::LonLatToTile({ options.box[2], options.box[1] }, top)));
	// 넓은 타일에서 다른 건물이 빠지지 않도록 가장 넓은 건물 타일의 경계까지 넓힘
	glm::dvec2 northWest = Geo::TileToLonLat(glm::dvec2(first) + 1e-6, top);
	glm::dvec2 southEast = Geo::TileToLonLat(glm::dvec2(last) + 1.0 - 1e-6, top);
	options.box[0] = northWest.x;
	options.box[1] = southEast.y;
	options.box[2] = southEast.x;
	options.box[3] = northWest.y;

	HeightLevel ground(World::kTerrainMaxZoom);
	// 타일 둘레에 저장된 옆 칸의 높이. 휴전선처럼 옆 타일이 없는 곳에서 0m 대신 사용
	auto border = std::make_shared<std::unordered_map<uint64_t, float>>();
	auto getKey = [](int64_t x, int64_t y) { return (static_cast<uint64_t>(x) << 32) | static_cast<uint32_t>(y); };
	ground.m_outside = [border, getKey](double x, double y, int32_t) {
		auto found = border->find(getKey(std::llround(x * HeightLevel::kBlock), std::llround(y * HeightLevel::kBlock)));
		return found == border->end() ? 0.0f : found->second;
	};

	// 저장된 지형 읽기. 경계에 걸친 건물이 있어 한 장씩 더 읽음
	std::vector<uint8_t> data;
	for (int32_t y = first.y * scale - 1; y <= (last.y + 1) * scale; y++) {
		for (int32_t x = first.x * scale - 1; x <= (last.x + 1) * scale; x++) {
			World::TerrainTile tile;
			if (!store.Get(World::GetTileId(World::TileLayer::Terrain, World::kTerrainMaxZoom, x, y), data)) continue;
			if (!World::DecodeTerrain(data.data(), data.size(), tile)) throw std::runtime_error("지형 타일을 읽을 수 없음");
			HeightLevel::Block& block = ground.Add(x, y);
			for (int32_t row = 0; row < HeightLevel::kBlock; row++)
				for (int32_t column = 0; column < HeightLevel::kBlock; column++)
					block[row * HeightLevel::kBlock + column] = World::PackHeight(tile.GetHeight(column, row));
			for (int32_t i = -1; i <= World::kGridSize; i++) {
				for (int32_t edge : { -1, HeightLevel::kBlock, World::kGridSize }) {
					(*border)[getKey(x * 64ll + edge, y * 64ll + i)] = tile.GetHeight(edge, i);
					(*border)[getKey(x * 64ll + i, y * 64ll + edge)] = tile.GetHeight(i, edge);
				}
			}
		}
	}

	// 범위 안의 옛 건물 타일을 지우고 다시 만듦
	for (int32_t z = top; z <= zoom; z++)
		for (int32_t y = first.y << (z - top); y < (last.y + 1) << (z - top); y++)
			for (int32_t x = first.x << (z - top); x < (last.x + 1) << (z - top); x++)
				store.Delete(World::GetTileId(World::TileLayer::Building, z, x, y));
	ConvertBuildings(options, store, ground);
}

// 건물 SHP를 모두 읽어 줌 12~15 건물 타일로 저장. 변환하지 못한 건물은 .failed.csv에 이유를 적음
void ConvertBuildings(const Options& options, TileStore& store, const HeightLevel& ground)
{
	StepTimer timer;
	const int32_t zoom = World::kBuildingMaxZoom;
	const glm::ivec2 first(glm::floor(Geo::LonLatToTile({ options.box[0], options.box[3] }, zoom)));
	const glm::ivec2 last(glm::floor(Geo::LonLatToTile({ options.box[2], options.box[1] }, zoom)));

	// 1. 건물마다 속할 타일과 높이를 정함
	std::vector<std::unique_ptr<ShapeFile>> files;
	std::vector<Entry> entries;
	std::ofstream failedFile(std::filesystem::path(options.output).replace_extension(options.isUpdate ? L".update.failed.csv" : L".failed.csv"),
		std::ios::binary);
	failedFile << "\xEF\xBB\xBF파일,레코드,이유\n";
	std::mutex failedMutex;
	std::atomic<uint64_t> failedCount{ 0 };
	std::atomic<uint64_t> sourceCount[3]{}; // 높이를 정한 방법마다 건물 수
	auto recordFailure = [&](size_t source, uint32_t record, const std::string& reason) {
		std::lock_guard<std::mutex> lock(failedMutex);
		failedFile << reinterpret_cast<const char*>(files[source]->m_path.filename().u8string().c_str()) << ',' << record << ',' << reason << '\n';
		failedCount++;
	};
	// 일부만 고칠 때는 다른 곳의 타일이 가리키는 원본 번호와 레코드 번호가 그대로여야 함
	const std::vector<std::filesystem::path> paths = FindShapes(options.shpRoot / L"건물" / L"건물 모음");
	auto getName = [&](const std::filesystem::path& path) { // 원본 폴더 기준 경로 (UTF-8)
		return std::string(reinterpret_cast<const char*>(std::filesystem::relative(path, options.shpRoot).generic_u8string().c_str()));
	};
	const std::vector<TileStore::Source> oldSources = options.isUpdate ? store.GetSources("building") : std::vector<TileStore::Source>();
	for (const TileStore::Source& source : oldSources)
		if (source.id >= static_cast<int32_t>(paths.size()) || getName(paths[source.id]) != source.path)
			throw std::runtime_error("건물 파일이 더해지거나 없어져 번호가 바뀜. 전체를 다시 변환해야 함");
	for (const std::filesystem::path& path : paths) {
		files.push_back(std::make_unique<ShapeFile>(path));
		const ShapeFile& file = *files.back();
		const size_t source = files.size() - 1;
		if (!file.m_isValid) throw std::runtime_error("건물 파일을 읽을 수 없음: " + path.string());
		if (source < oldSources.size() && oldSources[source].records > file.GetCount())
			throw std::runtime_error("건물이 지워져 레코드 번호가 바뀜. 전체를 다시 변환해야 함");
		store.SetSource(static_cast<int32_t>(source), "building", getName(path),
			std::filesystem::file_size(path), std::filesystem::last_write_time(path).time_since_epoch().count(), file.GetCount());
		const int32_t heightField = file.FindField("HEIGHT");
		const int32_t floorField  = file.FindField("GRND_FLR");
		const int32_t usageField  = file.FindField("USABILITY");
		std::mutex entryMutex;
		const size_t chunk = 4096; // 스레드가 한 번에 맡는 레코드 수
		RunParallel((file.GetCount() + chunk - 1) / chunk, options.threads, 1, [&](size_t chunkNum) {
			std::vector<Entry> chunkEntries;
			for (uint32_t i = static_cast<uint32_t>(chunkNum * chunk); i < (std::min)(static_cast<uint32_t>((chunkNum + 1) * chunk), file.GetCount()); i++) {
				ShapeView shape;
				if (!file.Read(i, shape)) { recordFailure(source, i, "도형이 없거나 손상됨"); continue; }
				glm::ivec2 tile(glm::floor(Geo::LonLatToTile(
					Geo::GetTm5186().Inverse({ (shape.box[0] + shape.box[2]) * 0.5, (shape.box[1] + shape.box[3]) * 0.5 }), zoom)));
				if (tile.x < first.x || tile.y < first.y || tile.x > last.x || tile.y > last.y) {
					glm::dvec2 lonLat = Geo::TileToLonLat(tile, zoom);
					if (lonLat.x < 124.5 || lonLat.x > 132.0 || lonLat.y < 32.9 || lonLat.y > 38.7) recordFailure(source, i, "좌표가 우리나라 밖");
					continue;
				}
				Entry entry{};
				entry.tileX    = tile.x;
				entry.tileY    = tile.y;
				entry.recordId = i;
				entry.sourceId = static_cast<uint16_t>(source);
				entry.height = DecideHeight(file.GetNumber(i, heightField), file.GetNumber(i, floorField),
					(shape.box[2] - shape.box[0]) * (shape.box[3] - shape.box[1]), entry.heightSource);
				entry.usage = static_cast<uint8_t>(atoi(file.GetText(i, usageField).substr(0, 2).c_str()));
				sourceCount[entry.heightSource]++;
				chunkEntries.push_back(entry);
			}
			std::lock_guard<std::mutex> lock(entryMutex);
			entries.insert(entries.end(), chunkEntries.begin(), chunkEntries.end());
		});
	}
	std::sort(entries.begin(), entries.end(), [](const Entry& left, const Entry& right) {
		uint32_t leftX = left.tileX >> 3, rightX = right.tileX >> 3; // 줌 12 타일끼리 모음
		uint32_t leftY = left.tileY >> 3, rightY = right.tileY >> 3;
		if (leftX != rightX) return leftX < rightX;
		if (leftY != rightY) return leftY < rightY;
		if (left.tileX != right.tileX) return left.tileX < right.tileX;
		if (left.tileY != right.tileY) return left.tileY < right.tileY;
		return left.sourceId != right.sourceId ? left.sourceId < right.sourceId : left.recordId < right.recordId;
	});
	printf("  건물 %zu동 (높이값 %llu, 층수로 계산 %llu, 넓이로 추정 %llu)\n", entries.size(),
		static_cast<unsigned long long>(sourceCount[0]), static_cast<unsigned long long>(sourceCount[1]), static_cast<unsigned long long>(sourceCount[2]));
	timer.Print("건물 위치와 높이 읽기");

	// 2. 줌 12 타일마다 메시를 만들고 줌 15~12 타일로 저장
	std::vector<size_t> groups; // 줌 12 타일이 바뀌는 자리의 entries 번호
	for (size_t i = 0; i < entries.size(); i++)
		if (i == 0 || (entries[i].tileX >> 3) != (entries[i - 1].tileX >> 3) || (entries[i].tileY >> 3) != (entries[i - 1].tileY >> 3)) groups.push_back(i);
	groups.push_back(entries.size());
	std::atomic<uint64_t> storedCount{ 0 };
	std::atomic<uint64_t> tileCount{ 0 };
	std::atomic<size_t>   doneCount{ 0 }; // 끝난 묶음 수
	RunParallel(groups.size() - 1, options.threads, 1, [&](size_t groupNum) {
		// 묶음 안의 건물마다 메시와 땅 높이를 구함
		std::vector<std::unique_ptr<Building>> buildings;
		std::vector<glm::ivec2> buildingTiles; // buildings와 같은 순서의 줌 15 타일
		for (size_t i = groups[groupNum]; i < groups[groupNum + 1]; i++) {
			const Entry& entry = entries[i];
			auto building = std::make_unique<Building>();
			building->record = {};
			building->record.recordId     = entry.recordId;
			building->record.sourceId     = entry.sourceId;
			building->record.height       = entry.height;
			building->record.heightSource = entry.heightSource;
			building->record.usage        = entry.usage;
			ShapeView shape;
			files[entry.sourceId]->Read(entry.recordId, shape);
			std::string reason = BuildMesh(shape, *building);
			if (!reason.empty()) { recordFailure(entry.sourceId, entry.recordId, reason); continue; }
			float heightSum    = 0.0f;
			float lowestHeight = 1e9f;
			for (const glm::dvec2& point : building->points) {
				float height = ground.GetHeight(point.x, point.y);
				heightSum += height;
				lowestHeight = (std::min)(lowestHeight, height);
			}
			building->record.ground      = heightSum / building->points.size();
			building->record.lowest      = lowestHeight;
			building->record.vertexCount = static_cast<uint16_t>(building->points.size());
			building->record.ringCount   = static_cast<uint16_t>(building->rings.size());
			building->record.indexCount  = static_cast<uint16_t>(building->indices.size());
			buildingTiles.push_back({ entry.tileX, entry.tileY });
			buildings.push_back(std::move(building));
		}

		// 대지 전체를 그린 도형을 뺌
		std::vector<size_t> sites;
		for (size_t i = 0; i < buildings.size(); i++) {
			if (buildings[i]->area < 5000.0) continue;
			const World::BuildingRecord& record = buildings[i]->record;
			const ShapeFile& file = *files[record.sourceId];
			if (IsWholeSite(*buildings[i], file.GetNumber(record.recordId, file.FindField("ARCHAREA")), buildings)) sites.push_back(i);
		}
		for (size_t i = sites.size(); i-- > 0; ) { // 앞 번호가 밀리지 않게 뒤에서부터 지움
			recordFailure(buildings[sites[i]]->record.sourceId, buildings[sites[i]]->record.recordId, "건물이 아니라 대지 전체를 그린 도형");
			buildings.erase(buildings.begin() + sites[i]);
			buildingTiles.erase(buildingTiles.begin() + sites[i]);
		}
		storedCount += buildings.size();

		// 줌마다 타일로 나누어 저장
		static const double kMinimumSize[4] = { 0.0, 13.0, 28.0, 60.0 }; // 줌 15, 14, 13, 12에 넣을 건물의 최소 크기 (m)
		for (int32_t shift = 0; shift <= zoom - World::kBuildingMinZoom; shift++) {
			std::unordered_map<uint64_t, std::vector<const Building*>> tiles; // 위 32비트 x, 아래 32비트 y
			for (size_t i = 0; i < buildings.size(); i++)
				if (buildings[i]->size >= kMinimumSize[shift])
					tiles[(static_cast<uint64_t>(buildingTiles[i].x >> shift) << 32) | static_cast<uint32_t>(buildingTiles[i].y >> shift)]
						.push_back(buildings[i].get());
			for (auto& entry : tiles) {
				StoreTile(store, zoom - shift, static_cast<int32_t>(entry.first >> 32), static_cast<int32_t>(entry.first & 0xFFFFFFFF), entry.second);
				tileCount++;
			}
		}
		if (++doneCount % 200 == 0) { printf("  건물 타일 %zu / %zu 묶음\n", doneCount.load(), groups.size() - 1); fflush(stdout); }
	});
	if (!options.isUpdate) { // 일부만 고쳤을 때 전체 개수는 처음 변환한 값을 그대로 둠
		store.SetMeta("buildings", std::to_string(storedCount.load()));
		store.SetMeta("failedBuildings", std::to_string(failedCount.load()));
	}
	printf("  저장한 건물 %llu동, 실패 %llu동, 타일 %llu장\n",
		static_cast<unsigned long long>(storedCount), static_cast<unsigned long long>(failedCount), static_cast<unsigned long long>(tileCount));
	timer.Print("건물 타일 저장");
}
