#include "Common.h"
#include "HeightLevel.h"
#include <CDT.h>
#include <fstream>
#include <numeric>

// 건물 SHP -> 건물 타일 (바닥 외곽선 + 지붕 삼각형 + 높이)
namespace
{
	struct Entry // 1차로 모으는 건물 정보
	{
		uint32_t tileX : 16, tileY : 16;
		uint32_t recordId;
		float    height;
		uint16_t sourceId;
		uint8_t  heightSource, usage;
	};
	struct Building // 삼각형으로 나눈 건물 (좌표는 줌 15 타일 단위)
	{
		World::BuildingRecord record;
		std::vector<glm::dvec2> points;
		std::vector<uint16_t> rings, indices;
		double area = 0.0; // 바닥 넓이 (㎡)
		double size = 0.0; // 바닥 넓이의 제곱근과 높이 중 큰 값 (m)
	};

	// 높이: HEIGHT 값 -> 지상 층수 -> 바닥 넓이 순서로 정함
	float DecideHeight(double height, double floors, double area, uint8_t& source)
	{
		if (floors > 123.0 || floors < 0.0) floors = 0.0; // 국내에서 가장 높은 건물이 123층
		if (floors > 85.0 && height <= 0.5) floors = 0.0; // 높이 기록이 없는 86층 이상은 잘못 적힌 층수로 봄
		// 공장·교회처럼 층이 적은 건물은 한 층이 높을 수 있지만, 3층부터는 층수와 맞는 높이만 인정
		bool isHeightValid = height > 0.5 && height <= 555.0 && (floors >= 3.0 ? height >= floors * 1.8 && height <= floors * 8.0 + 10.0 : floors > 0.0 ? height <= floors * 20.0 + 10.0 : height <= 100.0);
		if (isHeightValid) { source = static_cast<uint8_t>(World::HeightSource::Height); return static_cast<float>(height); }
		if (floors > 0.0)  { source = static_cast<uint8_t>(World::HeightSource::Floors); return static_cast<float>(floors * 3.3); }
		source = static_cast<uint8_t>(World::HeightSource::Estimated);
		return static_cast<float>(std::clamp(2.5 + std::sqrt(area) * 0.12, 3.0, 9.0));
	}

	double GetSignedArea(const std::vector<glm::dvec2>& ring)
	{
		double area = 0.0;
		for (size_t i = 0, j = ring.size() - 1; i < ring.size(); j = i++) area += ring[j].x * ring[i].y - ring[i].x * ring[j].y;
		return area * 0.5;
	}
	bool IsInside(const std::vector<glm::dvec2>& ring, const glm::dvec2& p)
	{
		bool inside = false;
		for (size_t i = 0, j = ring.size() - 1; i < ring.size(); j = i++)
			if ((ring[i].y > p.y) != (ring[j].y > p.y) && p.x < (ring[j].x - ring[i].x) * (p.y - ring[i].y) / (ring[j].y - ring[i].y) + ring[i].x) inside = !inside;
		return inside;
	}

	// 성공하면 빈 문자열, 실패하면 이유
	std::string BuildMesh(const ShapeView& shape, double metersPerTile, Building& out)
	{
		// 고리 정리: 겹친 점과 일직선 위의 점 제거 (m 단위, 동쪽 x·북쪽 y)
		double cx = (shape.box[0] + shape.box[2]) * 0.5, cy = (shape.box[1] + shape.box[3]) * 0.5;
		std::vector<std::vector<glm::dvec2>> rings;
		for (int32_t part = 0; part < shape.partCount; part++) {
			std::vector<glm::dvec2> ring;
			for (int32_t i = shape.GetPartStart(part); i < shape.GetPartEnd(part); i++) {
				double x, y; shape.Point(i, x, y);
				glm::dvec2 p(x - cx, y - cy);
				if (ring.empty() || glm::distance(ring.back(), p) > 0.02) ring.push_back(p);
			}
			while (ring.size() > 1 && glm::distance(ring.front(), ring.back()) <= 0.02) ring.pop_back();
			for (size_t i = 0; ring.size() > 3 && i < ring.size(); ) {
				glm::dvec2 a = ring[(i + ring.size() - 1) % ring.size()], b = ring[i], c = ring[(i + 1) % ring.size()], d = c - a;
				double length = glm::length(d), gap = length > 0.0 ? std::abs(d.x * (b.y - a.y) - d.y * (b.x - a.x)) / length : 1.0;
				if (gap < 0.02 && glm::dot(b - a, c - b) > 0.0) ring.erase(ring.begin() + i); else i++;
			}
			if (ring.size() >= 3 && std::abs(GetSignedArea(ring)) > 0.05) rings.push_back(std::move(ring));
		}
		if (rings.empty()) return "넓이가 없는 도형";
		size_t total = 0; double area = 0.0;
		for (size_t i = 0; i < rings.size(); i++) { // 다른 고리 안에 홀수 번 들어 있으면 구멍
			int32_t depth = 0;
			if (rings.size() > 1) for (size_t j = 0; j < rings.size(); j++) if (i != j && IsInside(rings[j], (rings[i][0] + rings[i][1]) * 0.5)) depth++;
			double ringArea = GetSignedArea(rings[i]);
			if ((ringArea > 0.0) != (depth % 2 == 0)) std::reverse(rings[i].begin(), rings[i].end());
			area += depth % 2 == 0 ? std::abs(ringArea) : -std::abs(ringArea);
			total += rings[i].size();
		}
		if (total > 60000) return "점이 너무 많음";
		std::vector<glm::dvec2> points; std::vector<CDT::Edge> edges;
		out.rings.clear(); out.indices.clear();
		for (const auto& ring : rings) {
			uint32_t first = static_cast<uint32_t>(points.size());
			for (size_t i = 0; i < ring.size(); i++) { points.push_back(ring[i]); edges.push_back(CDT::Edge(first + static_cast<uint32_t>(i), first + static_cast<uint32_t>((i + 1) % ring.size()))); }
			out.rings.push_back(static_cast<uint16_t>(ring.size()));
		}
		bool isConvex = rings.size() == 1;
		for (size_t i = 0; isConvex && i < points.size(); i++) {
			glm::dvec2 a = points[i], b = points[(i + 1) % points.size()], c = points[(i + 2) % points.size()];
			isConvex = (b.x - a.x) * (c.y - b.y) - (b.y - a.y) * (c.x - b.x) > 0.0;
		}
		if (isConvex && points.size() > 4) { // 한 바퀴만 도는지 확인 (별 모양 방지)
			double turn = 0.0;
			for (size_t i = 0; i < points.size(); i++) {
				glm::dvec2 u = points[(i + 1) % points.size()] - points[i], v = points[(i + 2) % points.size()] - points[(i + 1) % points.size()];
				turn += std::atan2(u.x * v.y - u.y * v.x, glm::dot(u, v));
			}
			isConvex = turn < 7.0;
		}
		if (isConvex) {
			for (size_t i = 1; i + 1 < points.size(); i++) out.indices.insert(out.indices.end(), { 0, static_cast<uint16_t>(i), static_cast<uint16_t>(i + 1) });
		}
		else {
			try {
				std::vector<CDT::V2d<double>> vertices;
				for (const glm::dvec2& p : points) vertices.push_back({ p.x, p.y });
				CDT::DuplicatesInfo info = CDT::RemoveDuplicatesAndRemapEdges(vertices, edges); // 고리끼리 닿은 점
				edges.erase(std::remove_if(edges.begin(), edges.end(), [](const CDT::Edge& e) { return e.v1() == e.v2(); }), edges.end());
				std::vector<uint16_t> original(vertices.size());
				for (size_t i = points.size(); i-- > 0; ) original[info.mapping[i]] = static_cast<uint16_t>(i);
				CDT::Triangulation<double> cdt(CDT::VertexInsertionOrder::Auto, CDT::IntersectingConstraintEdges::TryResolve, 1e-7);
				cdt.insertVertices(vertices);
				cdt.insertEdges(edges);
				cdt.eraseOuterTrianglesAndHoles();
				for (size_t i = original.size(); i < cdt.vertices.size(); i++) { original.push_back(static_cast<uint16_t>(points.size())); points.push_back({ cdt.vertices[i].x, cdt.vertices[i].y }); } // 외곽선이 스스로 만난 자리
				for (const CDT::Triangle& t : cdt.triangles) for (int k = 0; k < 3; k++) out.indices.push_back(original[t.vertices[k]]);
			}
			catch (const std::exception& error) { return std::string("삼각분할 실패: ") + error.what(); }
			if (out.indices.empty()) return "삼각형이 만들어지지 않음";
		}
		if (points.size() > 65000 || out.indices.size() > 65535) return "삼각형이 너무 많음";
		out.points.resize(points.size());
		for (size_t i = 0; i < points.size(); i++) out.points[i] = Geo::LonLatToTile(Geo::GetTm5186().Inverse({ points[i].x + cx, points[i].y + cy }), World::kBuildingMaxZoom);
		out.area = area;
		out.size = (std::max)(std::sqrt((std::max)(area, 0.0)), static_cast<double>(out.record.height));
		return "";
	}

	// 건물 대신 대지 전체를 그린 도형인지. 기록된 건축면적보다 10배 넘게 크면서 안에 다른 건물이 여럿 있거나 지나치게 넓은 것
	// (넓기만 하고 안이 빈 것은 부속 건물의 면적이 적힌 경기장 같은 실제 건물일 수 있어 남겨 둠)
	bool IsWholeSite(const Building& building, double recordedArea, const std::vector<std::unique_ptr<Building>>& others)
	{
		if (building.area < 5000.0 || (recordedArea > 0.0 && building.area < recordedArea * 10.0)) return false;
		if (recordedArea > 0.0 && building.area > 60000.0) return true;
		const std::vector<glm::dvec2> outline(building.points.begin(), building.points.begin() + building.rings[0]);
		int32_t count = 0;
		for (const auto& other : others) {
			if (other.get() == &building || other->area > building.area * 0.5) continue;
			glm::dvec2 center(0.0);
			for (const glm::dvec2& p : other->points) center += p / static_cast<double>(other->points.size());
			if (IsInside(outline, center) && ++count >= 3) return true;
		}
		return false;
	}

	void StoreTile(TileStore& store, int32_t z, int32_t x, int32_t y, std::vector<const Building*>& buildings)
	{
		if (buildings.empty()) return;
		std::sort(buildings.begin(), buildings.end(), [](const Building* a, const Building* b) { return a->size != b->size ? a->size > b->size : a->record.recordId < b->record.recordId; }); // 큰 건물 먼저
		World::BuildingTile tile;
		const double scale = std::ldexp(1.0, z - World::kBuildingMaxZoom);
		const glm::dvec2 center(x + 0.5, y + 0.5);
		double range = 0.5;
		for (const Building* building : buildings) for (const glm::dvec2& p : building->points) { glm::dvec2 q = glm::abs(p * scale - center); range = (std::max)({ range, q.x, q.y }); }
		tile.header.range = static_cast<float>(range * 1.0001);
		for (const Building* building : buildings) {
			tile.records.push_back(building->record);
			for (const glm::dvec2& p : building->points) {
				glm::dvec2 q = (p * scale - center) / static_cast<double>(tile.header.range) * 32767.0;
				tile.positions.push_back(static_cast<int16_t>(std::lround(q.x))); tile.positions.push_back(static_cast<int16_t>(std::lround(-q.y)));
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
	const int32_t top = World::kBuildingMinZoom, zoom = World::kBuildingMaxZoom, scale = 1 << (zoom - top);
	const glm::ivec2 first(glm::floor(Geo::LonLatToTile({ options.box[0], options.box[3] }, top))), last(glm::floor(Geo::LonLatToTile({ options.box[2], options.box[1] }, top)));
	// 넓은 타일에서 다른 건물이 빠지지 않도록 가장 넓은 건물 타일의 경계까지 넓힘
	glm::dvec2 northWest = Geo::TileToLonLat(glm::dvec2(first) + 1e-6, top), southEast = Geo::TileToLonLat(glm::dvec2(last) + 1.0 - 1e-6, top);
	options.box[0] = northWest.x; options.box[1] = southEast.y; options.box[2] = southEast.x; options.box[3] = northWest.y;

	HeightLevel ground(World::kTerrainMaxZoom);
	// 타일 둘레에 저장된 옆 칸의 높이. 휴전선처럼 옆 타일이 없는 곳에서 0m 대신 사용
	auto border = std::make_shared<std::unordered_map<uint64_t, float>>();
	auto key = [](int64_t x, int64_t y) { return (static_cast<uint64_t>(x) << 32) | static_cast<uint32_t>(y); };
	ground.outside = [border, key](double x, double y, int32_t) {
		auto found = border->find(key(std::llround(x * HeightLevel::kBlock), std::llround(y * HeightLevel::kBlock)));
		return found == border->end() ? 0.0f : found->second;
	};
	std::vector<uint8_t> data;
	for (int32_t y = first.y * scale - 1; y <= (last.y + 1) * scale; y++) for (int32_t x = first.x * scale - 1; x <= (last.x + 1) * scale; x++) { // 경계에 걸친 건물이 있어 한 장씩 더 읽음
		World::TerrainTile tile;
		if (!store.Get(World::GetTileId(World::TileLayer::Terrain, World::kTerrainMaxZoom, x, y), data)) continue;
		if (!World::DecodeTerrain(data.data(), data.size(), tile)) throw std::runtime_error("지형 타일을 읽을 수 없음");
		HeightLevel::Block& block = ground.Add(x, y);
		for (int32_t row = 0; row < HeightLevel::kBlock; row++) for (int32_t column = 0; column < HeightLevel::kBlock; column++) block[row * HeightLevel::kBlock + column] = World::PackHeight(tile.GetHeight(column, row));
		for (int32_t i = -1; i <= World::kGridSize; i++) for (int32_t edge : { -1, HeightLevel::kBlock, World::kGridSize }) {
			(*border)[key(x * 64ll + edge, y * 64ll + i)] = tile.GetHeight(edge, i);
			(*border)[key(x * 64ll + i, y * 64ll + edge)] = tile.GetHeight(i, edge);
		}
	}
	for (int32_t z = top; z <= zoom; z++) for (int32_t y = first.y << (z - top); y < (last.y + 1) << (z - top); y++) for (int32_t x = first.x << (z - top); x < (last.x + 1) << (z - top); x++) store.Delete(World::GetTileId(World::TileLayer::Building, z, x, y));
	ConvertBuildings(options, store, ground);
}

void ConvertBuildings(const Options& options, TileStore& store, const HeightLevel& ground)
{
	StepTimer timer;
	const int32_t zoom = World::kBuildingMaxZoom;
	const glm::ivec2 first(glm::floor(Geo::LonLatToTile({ options.box[0], options.box[3] }, zoom))), last(glm::floor(Geo::LonLatToTile({ options.box[2], options.box[1] }, zoom)));

	// 1. 건물마다 속할 타일과 높이를 정함
	std::vector<std::unique_ptr<ShapeFile>> files;
	std::vector<Entry> entries;
	std::ofstream failed(std::filesystem::path(options.output).replace_extension(options.isUpdate ? L".update.failed.csv" : L".failed.csv"), std::ios::binary);
	failed << "\xEF\xBB\xBF파일,레코드,이유\n";
	std::mutex failedMutex;
	std::atomic<uint64_t> failedCount{ 0 }, sourceCount[3]{}, read{ 0 };
	auto fail = [&](size_t source, uint32_t record, const std::string& reason) {
		std::lock_guard<std::mutex> lock(failedMutex);
		failed << reinterpret_cast<const char*>(files[source]->path.filename().u8string().c_str()) << ',' << record << ',' << reason << '\n';
		failedCount++;
	};
	for (const std::filesystem::path& path : FindShapes(options.shpRoot / L"건물" / L"건물 모음")) {
		files.push_back(std::make_unique<ShapeFile>(path));
		const ShapeFile& file = *files.back();
		const size_t source = files.size() - 1;
		if (!file.isValid) throw std::runtime_error("건물 파일을 읽을 수 없음: " + path.string());
		if (options.isUpdate && store.GetSourceRecords(static_cast<int32_t>(source)) > file.Count()) throw std::runtime_error("건물이 지워져 레코드 번호가 바뀜. 전체를 다시 변환해야 함");
		store.SetSource(static_cast<int32_t>(source), "building", reinterpret_cast<const char*>(std::filesystem::relative(path, options.shpRoot).generic_u8string().c_str()), std::filesystem::file_size(path), std::filesystem::last_write_time(path).time_since_epoch().count(), file.Count());
		const int32_t heightField = file.Field("HEIGHT"), floorField = file.Field("GRND_FLR"), usageField = file.Field("USABILITY");
		std::mutex entryMutex;
		const size_t chunk = 4096;
		ParallelFor((file.Count() + chunk - 1) / chunk, options.threads, 1, [&](size_t c) {
			std::vector<Entry> local;
			for (uint32_t i = static_cast<uint32_t>(c * chunk); i < (std::min)(static_cast<uint32_t>((c + 1) * chunk), file.Count()); i++) {
				ShapeView shape;
				if (!file.Read(i, shape)) { fail(source, i, "도형이 없거나 손상됨"); continue; }
				glm::ivec2 tile(glm::floor(Geo::LonLatToTile(Geo::GetTm5186().Inverse({ (shape.box[0] + shape.box[2]) * 0.5, (shape.box[1] + shape.box[3]) * 0.5 }), zoom)));
				if (tile.x < first.x || tile.y < first.y || tile.x > last.x || tile.y > last.y) {
					glm::dvec2 p = Geo::TileToLonLat(tile, zoom);
					if (p.x < 124.5 || p.x > 132.0 || p.y < 32.9 || p.y > 38.7) fail(source, i, "좌표가 우리나라 밖");
					continue;
				}
				Entry entry{};
				entry.tileX = tile.x; entry.tileY = tile.y; entry.recordId = i; entry.sourceId = static_cast<uint16_t>(source);
				entry.height = DecideHeight(file.Number(i, heightField), file.Number(i, floorField), (shape.box[2] - shape.box[0]) * (shape.box[3] - shape.box[1]), entry.heightSource);
				entry.usage = static_cast<uint8_t>(atoi(file.Text(i, usageField).substr(0, 2).c_str()));
				sourceCount[entry.heightSource]++;
				local.push_back(entry);
			}
			std::lock_guard<std::mutex> lock(entryMutex);
			entries.insert(entries.end(), local.begin(), local.end());
		});
	}
	std::sort(entries.begin(), entries.end(), [](const Entry& a, const Entry& b) {
		uint32_t ax = a.tileX >> 3, bx = b.tileX >> 3, ay = a.tileY >> 3, by = b.tileY >> 3; // 줌 12 타일끼리 모음
		if (ax != bx) return ax < bx; if (ay != by) return ay < by;
		if (a.tileX != b.tileX) return a.tileX < b.tileX; if (a.tileY != b.tileY) return a.tileY < b.tileY;
		return a.sourceId != b.sourceId ? a.sourceId < b.sourceId : a.recordId < b.recordId;
	});
	printf("  건물 %zu동 (높이값 %llu, 층수로 계산 %llu, 넓이로 추정 %llu)\n", entries.size(), static_cast<unsigned long long>(sourceCount[0]), static_cast<unsigned long long>(sourceCount[1]), static_cast<unsigned long long>(sourceCount[2]));
	timer.Print("건물 위치와 높이 읽기");

	// 2. 줌 12 타일마다 메시를 만들고 줌 15~12 타일로 저장
	std::vector<size_t> groups;
	for (size_t i = 0; i < entries.size(); i++) if (i == 0 || (entries[i].tileX >> 3) != (entries[i - 1].tileX >> 3) || (entries[i].tileY >> 3) != (entries[i - 1].tileY >> 3)) groups.push_back(i);
	groups.push_back(entries.size());
	std::atomic<uint64_t> stored{ 0 }, tileCount{ 0 }; std::atomic<size_t> done{ 0 };
	ParallelFor(groups.size() - 1, options.threads, 1, [&](size_t g) {
		std::vector<std::unique_ptr<Building>> buildings;
		std::vector<glm::ivec2> tileOf;
		for (size_t i = groups[g]; i < groups[g + 1]; i++) {
			const Entry& entry = entries[i];
			auto building = std::make_unique<Building>();
			building->record = {};
			building->record.recordId = entry.recordId; building->record.sourceId = entry.sourceId;
			building->record.height = entry.height; building->record.heightSource = entry.heightSource; building->record.usage = entry.usage;
			ShapeView shape;
			files[entry.sourceId]->Read(entry.recordId, shape);
			std::string reason = BuildMesh(shape, 0.0, *building);
			if (!reason.empty()) { fail(entry.sourceId, entry.recordId, reason); continue; }
			float sum = 0.0f, lowest = 1e9f;
			for (const glm::dvec2& p : building->points) { float h = ground.Sample(p.x, p.y); sum += h; lowest = (std::min)(lowest, h); }
			building->record.ground = sum / building->points.size(); building->record.lowest = lowest;
			building->record.vertexCount = static_cast<uint16_t>(building->points.size()); building->record.ringCount = static_cast<uint16_t>(building->rings.size()); building->record.indexCount = static_cast<uint16_t>(building->indices.size());
			tileOf.push_back({ entry.tileX, entry.tileY });
			buildings.push_back(std::move(building));
		}
		std::vector<size_t> sites;
		for (size_t i = 0; i < buildings.size(); i++) {
			if (buildings[i]->area < 5000.0) continue;
			const World::BuildingRecord& record = buildings[i]->record;
			const ShapeFile& file = *files[record.sourceId];
			if (IsWholeSite(*buildings[i], file.Number(record.recordId, file.Field("ARCHAREA")), buildings)) sites.push_back(i);
		}
		for (size_t i = sites.size(); i-- > 0; ) {
			fail(buildings[sites[i]]->record.sourceId, buildings[sites[i]]->record.recordId, "건물이 아니라 대지 전체를 그린 도형");
			buildings.erase(buildings.begin() + sites[i]); tileOf.erase(tileOf.begin() + sites[i]);
		}
		stored += buildings.size();
		static const double minimumSize[4] = { 0.0, 13.0, 28.0, 60.0 }; // 줌 15, 14, 13, 12에 넣을 건물의 최소 크기 (m)
		for (int32_t shift = 0; shift <= zoom - World::kBuildingMinZoom; shift++) {
			std::unordered_map<uint64_t, std::vector<const Building*>> tiles;
			for (size_t i = 0; i < buildings.size(); i++) if (buildings[i]->size >= minimumSize[shift]) tiles[(static_cast<uint64_t>(tileOf[i].x >> shift) << 32) | static_cast<uint32_t>(tileOf[i].y >> shift)].push_back(buildings[i].get());
			for (auto& entry : tiles) { StoreTile(store, zoom - shift, static_cast<int32_t>(entry.first >> 32), static_cast<int32_t>(entry.first & 0xFFFFFFFF), entry.second); tileCount++; }
		}
		if (++done % 200 == 0) { printf("  건물 타일 %zu / %zu 묶음\n", done.load(), groups.size() - 1); fflush(stdout); }
	});
	if (!options.isUpdate) { // 일부만 고쳤을 때 전체 개수는 처음 변환한 값을 그대로 둠
		store.SetMeta("buildings", std::to_string(stored.load()));
		store.SetMeta("failedBuildings", std::to_string(failedCount.load()));
	}
	printf("  저장한 건물 %llu동, 실패 %llu동, 타일 %llu장\n", static_cast<unsigned long long>(stored), static_cast<unsigned long long>(failedCount), static_cast<unsigned long long>(tileCount));
	timer.Print("건물 타일 저장");
}
