#include "Common.h"
#include "HeightLevel.h"
#include "Elevation.h"
#include "World/WorldFrame.h"
#include <CDT.h>
#include <numeric>

// 등고선 SHP -> 지형 타일
//   1. 등고선을 2.5m 오차 안에서 단순하게 줄임
//   2. 행정구역으로 육지를 구분해 해안선을 0m로 고정. 행정구역 도형에 빠진 섬은 등고선으로 찾음
//      등고선이 없는 휴전선 부근은 ETOPO 고도를 점으로 넣어 이어지게 함
//   3. 약 15km 묶음마다 등고선을 변으로 고정한 들로네 삼각분할(CDT)을 하고 15m 격자로 높이를 뽑음
//   4. 산꼭대기·골짜기처럼 세 점 높이가 같아 평평해진 곳은 주변 경사가 이어지게 보정
//   5. 두 배씩 넓은 상위 타일을 만듦
namespace
{
	constexpr double  kFixed      = 65536.0; // 줌 15 타일 좌표를 정수로 저장할 때의 배율 (약 1.5cm)
	constexpr int32_t kGroupTiles = 16;      // 한 번에 삼각분할하는 타일 묶음의 한 변
	constexpr int32_t kGroupCells = kGroupTiles * HeightLevel::kBlock;
	constexpr int32_t kPadding    = 48;      // 보정할 때 묶음 경계가 어긋나지 않게 더 계산하는 칸
	constexpr double  kMargin     = 8.0;     // 이웃 묶음에서 가져오는 등고선 범위 (타일)

	struct ContourLine { float height; uint32_t begin, count; glm::ivec2 low, high; };
	struct ContourSet { std::vector<ContourLine> lines; std::vector<glm::ivec2> points; };

	void Simplify(const std::vector<glm::dvec2>& in, double tolerance, std::vector<uint8_t>& keep) // 더글러스-패커
	{
		keep.assign(in.size(), 0);
		keep.front() = keep.back() = 1;
		std::vector<std::pair<size_t, size_t>> stack{ { 0, in.size() - 1 } };
		while (!stack.empty()) {
			auto [a, b] = stack.back(); stack.pop_back();
			if (b < a + 2) continue;
			glm::dvec2 direction = in[b] - in[a];
			double length2 = glm::dot(direction, direction), farthest = tolerance * tolerance; size_t index = 0;
			for (size_t i = a + 1; i < b; i++) {
				glm::dvec2 offset = in[i] - in[a];
				double t = length2 > 0.0 ? std::clamp(glm::dot(offset, direction) / length2, 0.0, 1.0) : 0.0;
				glm::dvec2 gap = offset - direction * t;
				double distance = glm::dot(gap, gap);
				if (distance > farthest) { farthest = distance; index = i; }
			}
			if (index) { keep[index] = 1; stack.push_back({ a, index }); stack.push_back({ index, b }); }
		}
	}

	// 줌 15 칸마다 육지인지 기록
	class LandMask
	{
	public:
		LandMask(const glm::ivec2& firstTile, const glm::ivec2& tileCount) : origin(firstTile * 64), width(tileCount.x * 64), height(tileCount.y * 64), m_cells(static_cast<size_t>(width) * height, 0) {}

		void Fill(const ShapeView& shape)
		{
			std::vector<std::vector<double>> crossings;
			std::vector<glm::dvec2> points(shape.pointCount);
			double low = 1e18, high = -1e18;
			for (int32_t i = 0; i < shape.pointCount; i++) {
				glm::dvec2 p; shape.Point(i, p.x, p.y);
				points[i] = Geo::LonLatToTile(Geo::GetTm5186().Inverse(p), World::kTerrainMaxZoom) * 64.0 - glm::dvec2(origin);
				low = (std::min)(low, points[i].y); high = (std::max)(high, points[i].y);
			}
			int32_t first = (std::max)(0, static_cast<int32_t>(std::ceil(low))), last = (std::min)(height - 1, static_cast<int32_t>(std::floor(high)));
			if (first > last) return;
			crossings.resize(last - first + 1);
			for (int32_t part = 0; part < shape.partCount; part++) {
				for (int32_t i = shape.GetPartStart(part); i + 1 < shape.GetPartEnd(part); i++) {
					glm::dvec2 a = points[i], b = points[i + 1];
					if (a.y > b.y) std::swap(a, b);
					for (int32_t row = (std::max)(first, static_cast<int32_t>(std::ceil(a.y))); row <= last && row < b.y; row++) crossings[row - first].push_back(a.x + (b.x - a.x) * (row - a.y) / (b.y - a.y));
				}
			}
			for (int32_t row = first; row <= last; row++) {
				std::vector<double>& xs = crossings[row - first];
				std::sort(xs.begin(), xs.end());
				for (size_t i = 0; i + 1 < xs.size(); i += 2) {
					int32_t begin = (std::max)(0, static_cast<int32_t>(std::ceil(xs[i]))), end = (std::min)(width - 1, static_cast<int32_t>(std::floor(xs[i + 1])));
					if (begin <= end) memset(&m_cells[static_cast<size_t>(row) * width + begin], 1, end - begin + 1);
				}
			}
		}

		// 행정구역 사이의 틈처럼 바다와 이어지지 않은 빈 곳은 육지로 채움
		void FillGaps()
		{
			for (int32_t row = 0; row < height; row++) // 폭 두 칸 이하의 틈
				for (int32_t x = 1; x + 2 < width; x++) {
					uint8_t* cell = &m_cells[static_cast<size_t>(row) * width + x];
					if (!cell[0] && cell[-1] && (cell[1] || cell[2])) cell[0] = 1;
				}
			FillHoles([](const std::vector<glm::ivec3>&) { return true; });
			FindNorth();
		}

		// 등고선이 지나는 칸은 행정구역 밖이어도 육지. 등고선으로 둘러싸인 안쪽은 고도 자료가 땅이라고 할 때만 육지 (방조제 안쪽 바다를 빼기 위해)
		void AddContours(const std::vector<ContourSet>& sets, const Elevation& elevation)
		{
			m_elevation = &elevation;
			auto mark = [this](int32_t x, int32_t y) { if (x >= 0 && y >= 0 && x < width && y < height) m_cells[static_cast<size_t>(y) * width + x] = 1; };
			for (const ContourSet& set : sets) for (const ContourLine& line : set.lines) {
				if (line.height <= 0.0f) continue;
				for (uint32_t i = 0; i + 1 < line.count; i++) {
					glm::dvec2 a = glm::dvec2(set.points[line.begin + i]) / kFixed * 64.0 - glm::dvec2(origin), b = glm::dvec2(set.points[line.begin + i + 1]) / kFixed * 64.0 - glm::dvec2(origin);
					int32_t steps = static_cast<int32_t>(std::ceil(glm::length(b - a) * 2.0)) + 1;
					for (int32_t k = 0; k <= steps; k++) {
						glm::ivec2 cell(glm::round(a + (b - a) * (static_cast<double>(k) / steps)));
						mark(cell.x, cell.y); mark(cell.x + 1, cell.y); mark(cell.x - 1, cell.y); mark(cell.x, cell.y + 1); mark(cell.x, cell.y - 1);
					}
				}
			}
			FillHoles([&](const std::vector<glm::ivec3>& runs) { // x 시작, x 끝, y
				double sum = 0.0; int64_t count = 0;
				for (const glm::ivec3& run : runs) for (int32_t x = run.x; x <= run.y; x += 8) { glm::dvec2 p = LonLat(x + origin.x, run.z + origin.y); sum += elevation.At(p.x, p.y); count++; }
				return elevation.IsValid() && sum > count * 1.0;
			});
		}

		// 바다와 이어지지 않은 빈 덩어리마다 isLand에 물어 육지로 채움
		void FillHoles(const std::function<bool(const std::vector<glm::ivec3>&)>& isLand)
		{
			struct Run { int32_t begin, end, parent; };
			std::vector<Run> runs; std::vector<size_t> rowStart; std::vector<uint8_t> isSea;
			auto root = [&runs](int32_t i) { while (runs[i].parent != i) i = runs[i].parent = runs[runs[i].parent].parent; return i; };
			for (int32_t row = 0; row < height; row++) {
				rowStart.push_back(runs.size());
				const uint8_t* cells = &m_cells[static_cast<size_t>(row) * width];
				for (int32_t x = 0; x < width; ) {
					if (cells[x]) { x++; continue; }
					int32_t begin = x; while (x < width && !cells[x]) x++;
					runs.push_back({ begin, x - 1, static_cast<int32_t>(runs.size()) });
					isSea.push_back(row == 0 || row == height - 1 || begin == 0 || x == width);
				}
				if (row == 0) continue;
				size_t up = rowStart[row - 1], here = rowStart[row];
				while (up < rowStart[row] && here < runs.size()) {
					if (runs[up].begin <= runs[here].end && runs[here].begin <= runs[up].end) {
						int32_t a = root(static_cast<int32_t>(up)), b = root(static_cast<int32_t>(here));
						if (a != b) { runs[b].parent = a; isSea[a] |= isSea[b]; }
					}
					if (runs[up].end < runs[here].end) up++; else here++;
				}
			}
			rowStart.push_back(runs.size());
			std::unordered_map<int32_t, std::vector<glm::ivec3>> holes;
			for (int32_t row = 0; row < height; row++)
				for (size_t i = rowStart[row]; i < rowStart[row + 1]; i++) { int32_t r = root(static_cast<int32_t>(i)); if (!isSea[r]) holes[r].push_back({ runs[i].begin, runs[i].end, row }); }
			for (const auto& hole : holes) if (isLand(hole.second)) for (const glm::ivec3& run : hole.second) memset(&m_cells[static_cast<size_t>(run.z) * width + run.x], 1, run.y - run.x + 1);
		}

		void FindNorth()
		{
			// 휴전선 북쪽은 바다가 아니라 자료가 없는 땅이므로 열마다 가장 북쪽 육지 칸을 기억
			m_north.assign(width, -1);
			for (int32_t x = 0; x < width; x++) {
				double longitude = Geo::TileToLonLat(glm::dvec2(origin.x + x, origin.y) / 64.0, World::kTerrainMaxZoom).x;
				if (longitude < 126.55 || longitude > 128.365) continue;
				for (int32_t row = 0; row < height; row++) if (m_cells[static_cast<size_t>(row) * width + x]) { m_north[x] = row; break; }
				if (m_north[x] >= 0 && Geo::TileToLonLat(glm::dvec2(origin.x, origin.y + m_north[x]) / 64.0, World::kTerrainMaxZoom).y < 37.6) m_north[x] = -1; // 범위가 남쪽만 덮는 경우
			}
		}

		bool IsLand(int32_t x, int32_t y) const { x -= origin.x; y -= origin.y; return x >= 0 && y >= 0 && x < width && y < height && m_cells[static_cast<size_t>(y) * width + x]; }
		int32_t GetNorthDistance(int32_t x, int32_t y) const { x -= origin.x; y -= origin.y; return x >= 0 && x < width && m_north[x] >= 0 && y < m_north[x] ? m_north[x] - y : 0; } // 휴전선에서 북쪽으로 몇 칸인지 (아니면 0)

		static glm::dvec2 LonLat(int32_t x, int32_t y) { return Geo::TileToLonLat(glm::dvec2(x, y) / 64.0, World::kTerrainMaxZoom); }
		// 휴전선 북쪽처럼 우리 자료가 없는 칸인지
		bool IsForeign(int32_t x, int32_t y) const
		{
			if (IsLand(x, y)) return false;
			if (GetNorthDistance(x, y) > 0) return true;
			glm::dvec2 p = LonLat(x, y);
			return p.y > 37.3 && (!World::IsSouthKorea(p.x, p.y) || (p.y > 37.9 && m_elevation && m_elevation->At(p.x, p.y) > 10.0f)); // 휴전선 근처 행정구역 도형의 빈틈도 땅
		}

		// 휴전선 북쪽과 이어진, 등고선이 하나도 없는 타일을 찾음. 이 타일은 ETOPO 고도로 채움
		void FindEmptyTiles(const std::vector<ContourSet>& sets)
		{
			const glm::ivec2 count(width / 64, height / 64), first = origin / 64;
			std::vector<uint8_t> state(static_cast<size_t>(count.x) * count.y, 0); // 1 등고선 있음, 2 비어 있음
			auto at = [&](int32_t x, int32_t y) -> uint8_t& { return state[static_cast<size_t>(y) * count.x + x]; };
			for (const ContourSet& set : sets) for (const glm::ivec2& p : set.points) {
				glm::ivec2 tile = p / static_cast<int32_t>(kFixed) - first;
				if (tile.x >= 0 && tile.y >= 0 && tile.x < count.x && tile.y < count.y) at(tile.x, tile.y) = 1;
			}
			std::vector<glm::ivec2> stack;
			auto has = [&](int32_t tx, int32_t ty, auto test) { for (int32_t y = 0; y < 64; y += 9) for (int32_t x = 0; x < 64; x += 9) if (test(origin.x + tx * 64 + x, origin.y + ty * 64 + y)) return true; return false; };
			for (int32_t y = 0; y < count.y; y++) for (int32_t x = 0; x < count.x; x++) {
				if (at(x, y) || Geo::TileToLonLat(glm::dvec2(first) + glm::dvec2(x, y + 1), World::kTerrainMaxZoom).y < 37.3) continue;
				if (has(x, y, [this](int32_t cx, int32_t cy) { return IsForeign(cx, cy); })) { at(x, y) = 2; stack.push_back({ x, y }); }
			}
			while (!stack.empty()) {
				glm::ivec2 tile = stack.back(); stack.pop_back();
				for (const glm::ivec2& step : { glm::ivec2(1, 0), glm::ivec2(-1, 0), glm::ivec2(0, 1), glm::ivec2(0, -1) }) {
					glm::ivec2 next = tile + step;
					if (next.x < 0 || next.y < 0 || next.x >= count.x || next.y >= count.y || at(next.x, next.y)) continue;
					if (Geo::TileToLonLat(glm::dvec2(first + next), World::kTerrainMaxZoom).y < 37.75) continue; // 한강 하류 평야를 따라 남쪽으로 번지지 않게
					if (!has(next.x, next.y, [this](int32_t cx, int32_t cy) { return IsLand(cx, cy); })) continue;
					at(next.x, next.y) = 2; stack.push_back(next);
				}
			}
			m_empty.assign(state.size(), 0);
			size_t land = 0;
			for (size_t i = 0; i < state.size(); i++) if (state[i] == 2) { m_empty[i] = 1; land++; }
			printf("  등고선이 없어 ETOPO로 채우는 타일 %zu장\n", land);
		}
		bool IsEmpty(int32_t x, int32_t y) const
		{
			x -= origin.x; y -= origin.y;
			return !m_empty.empty() && x >= 0 && y >= 0 && x < width && y < height && m_empty[static_cast<size_t>(y / 64) * (width / 64) + x / 64];
		}

		const glm::ivec2 origin;
		const int32_t width, height;

	private:
		std::vector<uint8_t> m_cells;
		std::vector<int32_t> m_north;
		std::vector<uint8_t> m_empty;
		const Elevation* m_elevation = nullptr;
	};

	struct GroupResult { size_t vertices = 0; bool isFallback = false; };

	GroupResult BuildGroup(const glm::ivec2& group, const std::vector<ContourSet>& sets, const LandMask& mask, const Elevation& elevation, HeightLevel& level)
	{
		GroupResult result;
		const glm::ivec2 firstCell = group * kGroupCells;
		const glm::dvec2 low = glm::dvec2(group * kGroupTiles) - kMargin, high = glm::dvec2((group + 1) * kGroupTiles) + kMargin;
		const glm::ivec2 fixedLow(low * kFixed), fixedHigh(high * kFixed);

		// 해안 칸 모으기, 육지가 하나도 없으면 만들지 않음
		std::vector<CDT::V2d<double>> vertices; std::vector<float> heights; std::vector<CDT::Edge> edges;
		const int32_t marginCells = static_cast<int32_t>(kMargin * 64);
		bool hasLand = false;
		for (int32_t y = -marginCells; y < kGroupCells + marginCells; y++) {
			for (int32_t x = -marginCells; x < kGroupCells + marginCells; x++) {
				glm::ivec2 cell = firstCell + glm::ivec2(x, y);
				if (mask.IsLand(cell.x, cell.y)) { hasLand |= x >= 0 && y >= 0 && x < kGroupCells && y < kGroupCells; continue; }
				if (mask.IsForeign(cell.x, cell.y)) continue;
				bool isShore = false;
				for (int32_t dy = -1; dy <= 1 && !isShore; dy++) for (int32_t dx = -1; dx <= 1; dx++) if (mask.IsLand(cell.x + dx, cell.y + dy)) { isShore = true; break; }
				if (isShore) { vertices.push_back({ static_cast<double>(x), static_cast<double>(y) }); heights.push_back(0.0f); }
			}
		}
		if (!hasLand) return result;
		// 등고선이 없는 타일에는 ETOPO 고도를 약 240m마다 점으로 넣음 (원본 간격은 약 460m)
		if (elevation.IsValid()) for (int32_t y = -marginCells; y <= kGroupCells + marginCells; y += 16) for (int32_t x = -marginCells; x <= kGroupCells + marginCells; x += 16) {
			glm::ivec2 cell = firstCell + glm::ivec2(x, y);
			if (!mask.IsEmpty(cell.x, cell.y) || (!mask.IsLand(cell.x, cell.y) && !mask.IsForeign(cell.x, cell.y))) continue;
			glm::dvec2 p = LandMask::LonLat(cell.x, cell.y);
			vertices.push_back({ static_cast<double>(x), static_cast<double>(y) }); heights.push_back(elevation.At(p.x, p.y));
		}

		for (const ContourSet& set : sets) {
			for (const ContourLine& line : set.lines) {
				if (line.low.x > fixedHigh.x || line.low.y > fixedHigh.y || line.high.x < fixedLow.x || line.high.y < fixedLow.y) continue;
				bool wasInside = false;
				for (uint32_t i = 0; i < line.count; i++) {
					const glm::ivec2& p = set.points[line.begin + i];
					bool isInside = p.x >= fixedLow.x && p.y >= fixedLow.y && p.x <= fixedHigh.x && p.y <= fixedHigh.y;
					if (isInside) {
						vertices.push_back({ p.x / kFixed * 64.0 - firstCell.x, p.y / kFixed * 64.0 - firstCell.y });
						heights.push_back(line.height);
						if (wasInside) edges.push_back(CDT::Edge(static_cast<CDT::VertInd>(vertices.size() - 2), static_cast<CDT::VertInd>(vertices.size() - 1)));
					}
					wasInside = isInside;
				}
			}
		}
		if (vertices.size() < 3) return result;

		// 겹치는 점을 합치고 높이 배열도 같이 줄임
		std::vector<CDT::V2d<double>> merged = vertices;
		CDT::DuplicatesInfo info = CDT::RemoveDuplicatesAndRemapEdges(merged, edges);
		std::vector<float> mergedHeights(merged.size(), 0.0f);
		for (size_t i = vertices.size(); i-- > 0; ) mergedHeights[info.mapping[i]] = heights[i];
		edges.erase(std::remove_if(edges.begin(), edges.end(), [](const CDT::Edge& e) { return e.v1() == e.v2(); }), edges.end());
		result.vertices = merged.size();

		using Triangulation = CDT::Triangulation<double>;
		auto triangulate = [&](bool isConstrained) {
			auto cdt = std::make_unique<Triangulation>(CDT::VertexInsertionOrder::Auto, CDT::IntersectingConstraintEdges::TryResolve, 1e-6);
			cdt->insertVertices(merged);
			if (isConstrained) cdt->insertEdges(edges);
			cdt->eraseSuperTriangle();
			return cdt;
		};
		std::unique_ptr<Triangulation> cdt;
		try { cdt = triangulate(true); }
		catch (const std::exception&) { result.isFallback = true; cdt = triangulate(false); } // 변 고정에 실패하면 점만으로 삼각분할

		if (cdt->vertices.size() > mergedHeights.size()) { // 등고선끼리 만난 자리에 새로 생긴 점은 이웃 점의 평균
			size_t known = mergedHeights.size();
			mergedHeights.resize(cdt->vertices.size(), 0.0f);
			std::vector<int32_t> count(cdt->vertices.size() - known, 0);
			for (const CDT::Triangle& triangle : cdt->triangles)
				for (int k = 0; k < 3; k++) if (triangle.vertices[k] >= known)
					for (int j = 0; j < 3; j++) if (triangle.vertices[j] < known) { mergedHeights[triangle.vertices[k]] += mergedHeights[triangle.vertices[j]]; count[triangle.vertices[k] - known]++; }
			for (size_t i = 0; i < count.size(); i++) if (count[i]) mergedHeights[known + i] /= count[i];
		}

		// 삼각형 안의 격자점 높이 계산
		const int32_t size = kGroupCells + kPadding * 2;
		std::vector<float> grid(static_cast<size_t>(size) * size, 0.0f), base;
		std::vector<uint8_t> isFlat(grid.size(), 0);
		for (const CDT::Triangle& triangle : cdt->triangles) {
			glm::dvec2 p[3]; float h[3];
			for (int k = 0; k < 3; k++) { const auto& v = cdt->vertices[triangle.vertices[k]]; p[k] = { v.x + kPadding, v.y + kPadding }; h[k] = mergedHeights[triangle.vertices[k]]; }
			int32_t x0 = (std::max)(0, static_cast<int32_t>(std::ceil((std::min)({ p[0].x, p[1].x, p[2].x })))), x1 = (std::min)(size - 1, static_cast<int32_t>(std::floor((std::max)({ p[0].x, p[1].x, p[2].x }))));
			int32_t y0 = (std::max)(0, static_cast<int32_t>(std::ceil((std::min)({ p[0].y, p[1].y, p[2].y })))), y1 = (std::min)(size - 1, static_cast<int32_t>(std::floor((std::max)({ p[0].y, p[1].y, p[2].y }))));
			double area = (p[1].x - p[0].x) * (p[2].y - p[0].y) - (p[1].y - p[0].y) * (p[2].x - p[0].x);
			if (area == 0.0) continue;
			bool flat = h[0] == h[1] && h[1] == h[2];
			for (int32_t y = y0; y <= y1; y++) for (int32_t x = x0; x <= x1; x++) {
				double b = ((x - p[0].x) * (p[2].y - p[0].y) - (y - p[0].y) * (p[2].x - p[0].x)) / area;
				double c = ((p[1].x - p[0].x) * (y - p[0].y) - (p[1].y - p[0].y) * (x - p[0].x)) / area;
				if (b < -1e-9 || c < -1e-9 || b + c > 1.0 + 1e-9) continue;
				size_t i = static_cast<size_t>(y) * size + x;
				grid[i] = static_cast<float>(h[0] + (h[1] - h[0]) * b + (h[2] - h[0]) * c);
				isFlat[i] = flat;
			}
		}
		// 바다는 0m, 휴전선 북쪽은 ETOPO 고도 (없으면 3km에 걸쳐 0m로 낮춤)
		for (int32_t y = 0; y < size; y++) for (int32_t x = 0; x < size; x++) {
			glm::ivec2 cell = firstCell + glm::ivec2(x - kPadding, y - kPadding);
			if (mask.IsLand(cell.x, cell.y) || (elevation.IsValid() && mask.IsForeign(cell.x, cell.y))) continue;
			size_t i = static_cast<size_t>(y) * size + x;
			int32_t north = mask.GetNorthDistance(cell.x, cell.y);
			grid[i] *= north > 0 ? (std::max)(0.0f, 1.0f - north / 200.0f) : 0.0f;
			isFlat[i] = 0;
		}
		// 평평해진 곳을 휨이 가장 작아지도록 반복 계산 (등고선 간격 5m를 넘지 않게 제한)
		base = grid;
		std::vector<uint32_t> freeCells;
		for (int32_t y = 2; y < size - 2; y++) for (int32_t x = 2; x < size - 2; x++) if (isFlat[static_cast<size_t>(y) * size + x]) freeCells.push_back(static_cast<uint32_t>(y * size + x));
		for (int32_t iteration = 0; iteration < 160; iteration++) {
			for (uint32_t i : freeCells) {
				const float* g = &grid[i];
				float near4 = g[-1] + g[1] + g[-size] + g[size], diagonal = g[-size - 1] + g[-size + 1] + g[size - 1] + g[size + 1], far4 = g[-2] + g[2] + g[-2 * size] + g[2 * size];
				float target = (8.0f * near4 - 2.0f * diagonal - far4) / 20.0f;
				grid[i] = std::clamp(target, base[i] > 0.0f ? base[i] - 4.9f : base[i], base[i] + 4.9f);
			}
		}
		// 간척지처럼 0m인 육지는 바다와 구분되게 0.3m로 올림
		for (int32_t y = 0; y < size; y++) for (int32_t x = 0; x < size; x++) {
			float& h = grid[static_cast<size_t>(y) * size + x];
			if (std::abs(h) < 0.3f && mask.IsLand(firstCell.x + x - kPadding, firstCell.y + y - kPadding)) h = 0.3f;
		}
		// 타일별로 저장
		for (int32_t ty = 0; ty < kGroupTiles; ty++) for (int32_t tx = 0; tx < kGroupTiles; tx++) {
			bool isUsed = false;
			for (int32_t y = 0; y < 64 && !isUsed; y++) for (int32_t x = 0; x < 64; x++) {
				const int32_t cellX = firstCell.x + tx * 64 + x, cellY = firstCell.y + ty * 64 + y, north = mask.GetNorthDistance(cellX, cellY);
				if (mask.IsLand(cellX, cellY) || (north > 0 && north < 200)) { isUsed = true; break; }
			}
			if (!isUsed) continue;
			HeightLevel::Block& block = level.Add(group.x * kGroupTiles + tx, group.y * kGroupTiles + ty);
			for (int32_t y = 0; y < 64; y++) for (int32_t x = 0; x < 64; x++) block[y * 64 + x] = World::PackHeight(grid[static_cast<size_t>(kPadding + ty * 64 + y) * size + kPadding + tx * 64 + x]);
		}
		return result;
	}
}

void ConvertTerrain(const Options& options, TileStore& store, HeightLevel& ground)
{
	StepTimer timer;
	const int32_t zoom = World::kTerrainMaxZoom;
	glm::dvec2 northWest = Geo::LonLatToTile({ options.box[0], options.box[3] }, zoom), southEast = Geo::LonLatToTile({ options.box[2], options.box[1] }, zoom);
	glm::ivec2 firstGroup(glm::floor(northWest / static_cast<double>(kGroupTiles))), lastGroup(glm::floor(southEast / static_cast<double>(kGroupTiles)));
	const int32_t border = 9; // 여유 범위까지 포함한 타일
	glm::dvec2 loadLow = glm::dvec2(firstGroup * kGroupTiles - border), loadHigh = glm::dvec2((lastGroup + 1) * kGroupTiles + border);

	// 1. 등고선 읽기
	std::vector<std::filesystem::path> files = FindShapes(options.shpRoot / L"등고선" / L"등고선_모음");
	std::vector<ContourSet> sets(options.threads * 4);
	std::vector<std::mutex> setMutex(sets.size());
	std::atomic<uint64_t> pointCount{ 0 }, lineCount{ 0 };
	int32_t sourceId = 100;
	for (const std::filesystem::path& path : files) {
		ShapeFile file(path);
		if (!file.isValid) throw std::runtime_error("등고선 파일을 읽을 수 없음: " + path.string());
		store.SetSource(sourceId++, "contour", reinterpret_cast<const char*>(std::filesystem::relative(path, options.shpRoot).generic_u8string().c_str()), std::filesystem::file_size(path), std::filesystem::last_write_time(path).time_since_epoch().count(), file.Count());
		auto toTile = [zoom](double x, double y) { return Geo::LonLatToTile(Geo::GetTm5179().Inverse({ x, y }), zoom); };
		auto overlaps = [&](const double* box) { // 좌표축이 조금 기울어 있으므로 네 모서리로 비교
			glm::dvec2 low(1e18), high(-1e18);
			for (int k = 0; k < 4; k++) { glm::dvec2 p = toTile(box[(k & 1) * 2], box[(k >> 1) * 2 + 1]); low = glm::min(low, p); high = glm::max(high, p); }
			return low.x <= loadHigh.x && low.y <= loadHigh.y && high.x >= loadLow.x && high.y >= loadLow.y;
		};
		if (!overlaps(file.box)) continue;
		const int32_t field = file.Field("CONT");
		ParallelFor(file.Count(), options.threads, 64, [&](size_t record) {
			ShapeView shape;
			if (!file.Read(static_cast<uint32_t>(record), shape) || !overlaps(shape.box)) return;
			ContourSet& set = sets[record / 64 % sets.size()];
			thread_local std::vector<glm::dvec2> line; thread_local std::vector<uint8_t> keep;
			float height = static_cast<float>(file.Number(static_cast<uint32_t>(record), field));
			for (int32_t part = 0; part < shape.partCount; part++) {
				line.clear();
				for (int32_t i = shape.GetPartStart(part); i < shape.GetPartEnd(part); i++) {
					glm::dvec2 p; shape.Point(i, p.x, p.y);
					if (line.empty() || glm::dot(p - line.back(), p - line.back()) > 0.25) line.push_back(p);
				}
				if (line.size() < 2) continue;
				Simplify(line, 2.5, keep);
				ContourLine contour{ height, 0, 0, glm::ivec2(INT32_MAX), glm::ivec2(INT32_MIN) };
				size_t kept = 0;
				for (size_t i = 0; i < line.size(); i++) if (keep[i]) line[kept++] = toTile(line[i].x, line[i].y);
				std::lock_guard<std::mutex> lock(setMutex[record / 64 % sets.size()]);
				contour.begin = static_cast<uint32_t>(set.points.size()); contour.count = static_cast<uint32_t>(kept);
				for (size_t i = 0; i < kept; i++) { glm::ivec2 p(glm::round(line[i] * kFixed)); set.points.push_back(p); contour.low = glm::min(contour.low, p); contour.high = glm::max(contour.high, p); }
				set.lines.push_back(contour);
				pointCount += kept; lineCount++;
			}
		});
	}
	printf("  등고선 %llu개, 단순화한 점 %llu개\n", static_cast<unsigned long long>(lineCount), static_cast<unsigned long long>(pointCount));
	timer.Print("등고선 읽기");

	// 2. 육지 구분
	glm::ivec2 maskFirst(loadLow), maskCount = glm::ivec2(loadHigh) - maskFirst;
	LandMask mask(maskFirst, maskCount);
	for (const std::filesystem::path& path : FindShapes(options.shpRoot / L"행정구역" / L"행정구역 모음")) {
		ShapeFile file(path);
		if (!file.isValid) throw std::runtime_error("행정구역 파일을 읽을 수 없음: " + path.string());
		ShapeView shape;
		for (uint32_t i = 0; i < file.Count(); i++) if (file.Read(i, shape)) mask.Fill(shape);
	}
	auto loaded = std::make_shared<Elevation>();
	Elevation& elevation = *loaded;
	if (!options.elevation.empty() && !elevation.Load(options.elevation)) throw std::runtime_error("고도 파일을 읽을 수 없음: " + options.elevation.string());
	if (!elevation.IsValid()) printf("  고도 파일이 없어 휴전선 부근의 빈 땅은 0m에 가깝게 저장됨\n");
	mask.FillGaps();
	mask.AddContours(sets, elevation);
	if (elevation.IsValid()) mask.FindEmptyTiles(sets);
	timer.Print("행정구역으로 육지 구분");

	// 3~4. 묶음별 삼각분할
	std::vector<glm::ivec2> groups;
	for (int32_t y = firstGroup.y; y <= lastGroup.y; y++) for (int32_t x = firstGroup.x; x <= lastGroup.x; x++) groups.push_back({ x, y });
	std::atomic<int32_t> done{ 0 }, fallback{ 0 };
	ParallelFor(groups.size(), options.threads, 1, [&](size_t i) {
		GroupResult result = BuildGroup(groups[i], sets, mask, elevation, ground);
		if (result.isFallback) { fallback++; printf("  묶음 %d,%d: 변 고정 실패, 점만 사용\n", groups[i].x, groups[i].y); }
		if (++done % 50 == 0) { printf("  삼각분할 %d / %zu 묶음\n", done.load(), groups.size()); fflush(stdout); }
	});
	timer.Print("삼각분할과 높이 격자");

	// 휴전선 북쪽은 타일이 없어도 땅이므로 가장자리와 상위 줌이 0m로 꺼지지 않게 고도 파일의 높이를 사용
	if (elevation.IsValid()) ground.outside = [loaded](double x, double y, int32_t z) { // 건물 단계에서도 부르므로 고도 자료를 함께 가지고 있음
		glm::dvec2 p = Geo::TileToLonLat({ x, y }, z);
		if (p.y < 37.3 || p.x < 124.0 || p.x > 129.5) return 0.0f;
		float height = loaded->At(p.x, p.y);
		return !World::IsSouthKorea(p.x, p.y) || (p.y > 37.9 && p.x < 128.4 && height > 10.0f) ? height : 0.0f;
	};

	// 5. 줌 15부터 차례로 저장하고 상위 줌을 만듦
	const HeightLevel* level = &ground;
	std::unique_ptr<HeightLevel> owned;
	for (int32_t z = zoom; z >= World::kTerrainMinZoom; z--) {
		std::unique_ptr<HeightLevel> parent = z > World::kTerrainMinZoom ? std::make_unique<HeightLevel>(z - 1) : nullptr;
		if (parent) parent->outside = level->outside;
		std::vector<glm::ivec2> tiles = level->Tiles();
		ParallelFor(tiles.size(), options.threads, 16, [&](size_t i) {
			World::TerrainTile tile;
			glm::ivec2 t = tiles[i];
			for (int32_t row = -1; row <= World::kGridSize; row++) for (int32_t column = -1; column <= World::kGridSize; column++) tile.GetValue(column, row) = level->Vertex(t.x * 64 + column, t.y * 64 + row);
			if (z < zoom) for (int32_t c = 0; c < 4; c++) { std::vector<uint8_t> unused; if (store.Get(World::GetTileId(World::TileLayer::Terrain, z + 1, t.x * 2 + (c & 1), t.y * 2 + (c >> 1)), unused)) tile.childMask |= 1 << c; }
			store.Put(World::GetTileId(World::TileLayer::Terrain, z, t.x, t.y), World::EncodeTerrain(tile));
		});
		printf("  줌 %d: %zu장\n", z, tiles.size());
		if (parent) {
			std::vector<glm::ivec2> parents;
			for (const glm::ivec2& t : tiles) parents.push_back({ t.x >> 1, t.y >> 1 });
			std::sort(parents.begin(), parents.end(), [](const glm::ivec2& a, const glm::ivec2& b) { return a.x != b.x ? a.x < b.x : a.y < b.y; });
			parents.erase(std::unique(parents.begin(), parents.end()), parents.end());
			ParallelFor(parents.size(), options.threads, 16, [&](size_t i) {
				HeightLevel::Block& block = parent->Add(parents[i].x, parents[i].y);
				static const uint32_t weight[3] = { 1, 2, 1 };
				for (int32_t y = 0; y < 64; y++) for (int32_t x = 0; x < 64; x++) {
					uint32_t sum = 8;
					for (int32_t dy = -1; dy <= 1; dy++) for (int32_t dx = -1; dx <= 1; dx++) sum += weight[dx + 1] * weight[dy + 1] * level->Vertex((parents[i].x * 64 + x) * 2 + dx, (parents[i].y * 64 + y) * 2 + dy);
					block[y * 64 + x] = static_cast<uint16_t>(sum / 16);
				}
			});
		}
		owned = std::move(parent);
		level = owned.get();
	}
	timer.Print("지형 타일 저장");
}
