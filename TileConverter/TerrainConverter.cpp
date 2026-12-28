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
	constexpr int32_t kGroupCells = kGroupTiles * HeightLevel::kBlock; // 묶음 한 변의 칸 수
	constexpr int32_t kPadding    = 48;      // 보정할 때 묶음 경계가 어긋나지 않게 더 계산하는 칸
	constexpr double  kMargin     = 8.0;     // 이웃 묶음에서 가져오는 등고선 범위 (타일)

	// 등고선 하나
	struct ContourLine
	{
		float      height;    // 등고선 높이 (m)
		uint32_t   begin;     // ContourSet::points 안의 첫 점 번호
		uint32_t   count;     // 점 수
		glm::ivec2 low, high; // 점을 모두 감싸는 범위
	};
	// 여러 스레드가 나누어 담는 등고선 모음
	struct ContourSet
	{
		std::vector<ContourLine> lines;  // 등고선 목록
		std::vector<glm::ivec2>  points; // 줌 15 타일 좌표에 kFixed를 곱한 정수
	};

	// 선을 tolerance 안에서 단순하게 줄임 (더글러스-패커). 남길 점은 keep이 1
	void Simplify(const std::vector<glm::dvec2>& line, double tolerance, std::vector<uint8_t>& keep)
	{
		keep.assign(line.size(), 0);
		keep.front() = keep.back() = 1;
		std::vector<std::pair<size_t, size_t>> stack{ { 0, line.size() - 1 } };
		while (!stack.empty()) {
			auto [begin, end] = stack.back();
			stack.pop_back();
			if (end < begin + 2) continue;
			glm::dvec2 direction = line[end] - line[begin];
			double lengthSquared = glm::dot(direction, direction);
			double farthest      = tolerance * tolerance; // 가장 먼 점까지 거리의 제곱
			size_t index = 0;
			for (size_t i = begin + 1; i < end; i++) {
				glm::dvec2 offset = line[i] - line[begin];
				double ratio = lengthSquared > 0.0 ? std::clamp(glm::dot(offset, direction) / lengthSquared, 0.0, 1.0) : 0.0;
				glm::dvec2 gap = offset - direction * ratio;
				double distance = glm::dot(gap, gap);
				if (distance > farthest) { farthest = distance; index = i; }
			}
			if (index) { // 가장 먼 점을 남기고 양쪽을 다시 줄임
				keep[index] = 1;
				stack.push_back({ begin, index });
				stack.push_back({ index, end });
			}
		}
	}

	// 줌 15 칸마다 육지인지 기록
	class LandMask
	{
	public:
		LandMask(const glm::ivec2& firstTile, const glm::ivec2& tileCount)
			: m_origin(firstTile * 64), m_width(tileCount.x * 64), m_height(tileCount.y * 64), m_cells(static_cast<size_t>(m_width) * m_height, 0) {}

		// 행정구역 도형 안쪽 칸을 육지로 채움
		void Fill(const ShapeView& shape)
		{
			// 점을 칸 좌표로 바꾸고 걸치는 줄을 구함
			std::vector<std::vector<double>> crossings; // 줄마다 변과 만나는 x
			std::vector<glm::dvec2> points(shape.pointCount);
			double low = 1e18, high = -1e18;
			for (int32_t i = 0; i < shape.pointCount; i++) {
				glm::dvec2 point;
				shape.GetPoint(i, point.x, point.y);
				points[i] = Geo::LonLatToTile(Geo::GetTm5186().Inverse(point), World::kTerrainMaxZoom) * 64.0 - glm::dvec2(m_origin);
				low  = (std::min)(low, points[i].y);
				high = (std::max)(high, points[i].y);
			}
			int32_t first = (std::max)(0, static_cast<int32_t>(std::ceil(low)));
			int32_t last  = (std::min)(m_height - 1, static_cast<int32_t>(std::floor(high)));
			if (first > last) return;
			crossings.resize(last - first + 1);

			// 변마다 줄과 만나는 자리를 모음
			for (int32_t part = 0; part < shape.partCount; part++) {
				for (int32_t i = shape.GetPartStart(part); i + 1 < shape.GetPartEnd(part); i++) {
					glm::dvec2 upper = points[i];
					glm::dvec2 lower = points[i + 1];
					if (upper.y > lower.y) std::swap(upper, lower);
					for (int32_t row = (std::max)(first, static_cast<int32_t>(std::ceil(upper.y))); row <= last && row < lower.y; row++)
						crossings[row - first].push_back(upper.x + (lower.x - upper.x) * (row - upper.y) / (lower.y - upper.y));
				}
			}

			// 만나는 자리를 둘씩 짝지어 그 사이를 채움
			for (int32_t row = first; row <= last; row++) {
				std::vector<double>& rowCrossings = crossings[row - first];
				std::sort(rowCrossings.begin(), rowCrossings.end());
				for (size_t i = 0; i + 1 < rowCrossings.size(); i += 2) {
					int32_t begin = (std::max)(0, static_cast<int32_t>(std::ceil(rowCrossings[i])));
					int32_t end   = (std::min)(m_width - 1, static_cast<int32_t>(std::floor(rowCrossings[i + 1])));
					if (begin <= end) memset(&m_cells[static_cast<size_t>(row) * m_width + begin], 1, end - begin + 1);
				}
			}
		}

		// 행정구역 사이의 틈처럼 바다와 이어지지 않은 빈 곳은 육지로 채움
		void FillGaps()
		{
			for (int32_t row = 0; row < m_height; row++) { // 폭 두 칸 이하의 틈
				for (int32_t x = 1; x + 2 < m_width; x++) {
					uint8_t* cell = &m_cells[static_cast<size_t>(row) * m_width + x];
					if (!cell[0] && cell[-1] && (cell[1] || cell[2])) cell[0] = 1;
				}
			}
			FillHoles([](const std::vector<glm::ivec3>&) { return true; });
			FindNorth();
		}

		// 등고선이 지나는 칸은 행정구역 밖이어도 육지. 등고선으로 둘러싸인 안쪽은 고도 자료가 땅이라고 할 때만 육지 (방조제 안쪽 바다를 빼기 위해)
		void AddContours(const std::vector<ContourSet>& sets, const Elevation& elevation)
		{
			m_elevation = &elevation;
			auto markLand = [this](int32_t x, int32_t y) {
				if (x >= 0 && y >= 0 && x < m_width && y < m_height) m_cells[static_cast<size_t>(y) * m_width + x] = 1;
			};
			for (const ContourSet& set : sets) {
				for (const ContourLine& line : set.lines) {
					if (line.height <= 0.0f) continue;
					for (uint32_t i = 0; i + 1 < line.count; i++) {
						glm::dvec2 begin = glm::dvec2(set.points[line.begin + i]) / kFixed * 64.0 - glm::dvec2(m_origin);
						glm::dvec2 end   = glm::dvec2(set.points[line.begin + i + 1]) / kFixed * 64.0 - glm::dvec2(m_origin);
						int32_t stepCount = static_cast<int32_t>(std::ceil(glm::length(end - begin) * 2.0)) + 1; // 반 칸보다 촘촘하게
						for (int32_t step = 0; step <= stepCount; step++) {
							glm::ivec2 cell(glm::round(begin + (end - begin) * (static_cast<double>(step) / stepCount)));
							markLand(cell.x, cell.y);
							markLand(cell.x + 1, cell.y);
							markLand(cell.x - 1, cell.y);
							markLand(cell.x, cell.y + 1);
							markLand(cell.x, cell.y - 1);
						}
					}
				}
			}
			FillHoles([&](const std::vector<glm::ivec3>& runs) { // x 시작, x 끝, y
				double heightSum = 0.0;
				int64_t count = 0;
				for (const glm::ivec3& run : runs) {
					for (int32_t x = run.x; x <= run.y; x += 8) {
						glm::dvec2 lonLat = GetLonLat(x + m_origin.x, run.z + m_origin.y);
						heightSum += elevation.GetHeight(lonLat.x, lonLat.y);
						count++;
					}
				}
				return elevation.IsValid() && heightSum > count * 1.0; // 평균 1m가 넘으면 땅
			});
		}

		// 바다와 이어지지 않은 빈 덩어리마다 isLand에 물어 육지로 채움
		void FillHoles(const std::function<bool(const std::vector<glm::ivec3>&)>& isLand)
		{
			// 한 줄에서 이어진 빈 칸
			struct Run
			{
				int32_t begin, end; // x 시작, x 끝
				int32_t parent;     // 같은 덩어리의 대표를 찾아가는 번호
			};
			std::vector<Run> runs;
			std::vector<size_t> rowStart; // 줄마다 첫 빈 칸 묶음의 번호
			std::vector<uint8_t> isSea;   // 덩어리가 가장자리에 닿았는지
			auto findRoot = [&runs](int32_t runId) {
				while (runs[runId].parent != runId) runId = runs[runId].parent = runs[runs[runId].parent].parent;
				return runId;
			};
			for (int32_t row = 0; row < m_height; row++) {
				// 이 줄의 빈 칸을 묶음
				rowStart.push_back(runs.size());
				const uint8_t* cells = &m_cells[static_cast<size_t>(row) * m_width];
				for (int32_t x = 0; x < m_width; ) {
					if (cells[x]) { x++; continue; }
					int32_t begin = x;
					while (x < m_width && !cells[x]) x++;
					runs.push_back({ begin, x - 1, static_cast<int32_t>(runs.size()) });
					isSea.push_back(row == 0 || row == m_height - 1 || begin == 0 || x == m_width);
				}
				if (row == 0) continue;
				// 윗줄과 맞닿은 것끼리 한 덩어리로 합침
				size_t up   = rowStart[row - 1];
				size_t here = rowStart[row];
				while (up < rowStart[row] && here < runs.size()) {
					if (runs[up].begin <= runs[here].end && runs[here].begin <= runs[up].end) {
						int32_t upRoot   = findRoot(static_cast<int32_t>(up));
						int32_t hereRoot = findRoot(static_cast<int32_t>(here));
						if (upRoot != hereRoot) { runs[hereRoot].parent = upRoot; isSea[upRoot] |= isSea[hereRoot]; }
					}
					if (runs[up].end < runs[here].end) up++;
					else here++;
				}
			}
			rowStart.push_back(runs.size());

			// 가장자리에 닿지 않은 덩어리만 모아 채움
			std::unordered_map<int32_t, std::vector<glm::ivec3>> holes;
			for (int32_t row = 0; row < m_height; row++) {
				for (size_t i = rowStart[row]; i < rowStart[row + 1]; i++) {
					int32_t rootId = findRoot(static_cast<int32_t>(i));
					if (!isSea[rootId]) holes[rootId].push_back({ runs[i].begin, runs[i].end, row });
				}
			}
			for (const auto& hole : holes)
				if (isLand(hole.second))
					for (const glm::ivec3& run : hole.second) memset(&m_cells[static_cast<size_t>(run.z) * m_width + run.x], 1, run.y - run.x + 1);
		}

		// 휴전선 북쪽은 바다가 아니라 자료가 없는 땅이므로 열마다 가장 북쪽 육지 칸을 기억
		void FindNorth()
		{
			m_north.assign(m_width, -1);
			for (int32_t x = 0; x < m_width; x++) {
				double longitude = Geo::TileToLonLat(glm::dvec2(m_origin.x + x, m_origin.y) / 64.0, World::kTerrainMaxZoom).x;
				if (longitude < 126.55 || longitude > 128.365) continue;
				for (int32_t row = 0; row < m_height; row++)
					if (m_cells[static_cast<size_t>(row) * m_width + x]) { m_north[x] = row; break; }
				if (m_north[x] >= 0 && Geo::TileToLonLat(glm::dvec2(m_origin.x, m_origin.y + m_north[x]) / 64.0, World::kTerrainMaxZoom).y < 37.6)
					m_north[x] = -1; // 범위가 남쪽만 덮는 경우
			}
		}

		// 육지 칸인지. x, y는 줌 15 전체에서 센 칸 번호
		bool IsLand(int32_t x, int32_t y) const
		{
			x -= m_origin.x;
			y -= m_origin.y;
			return x >= 0 && y >= 0 && x < m_width && y < m_height && m_cells[static_cast<size_t>(y) * m_width + x];
		}
		// 휴전선에서 북쪽으로 몇 칸인지 (아니면 0)
		int32_t GetNorthDistance(int32_t x, int32_t y) const
		{
			x -= m_origin.x;
			y -= m_origin.y;
			return x >= 0 && x < m_width && m_north[x] >= 0 && y < m_north[x] ? m_north[x] - y : 0;
		}

		static glm::dvec2 GetLonLat(int32_t x, int32_t y) { return Geo::TileToLonLat(glm::dvec2(x, y) / 64.0, World::kTerrainMaxZoom); } // 칸 번호 -> 경위도
		// 휴전선 북쪽처럼 우리 자료가 없는 칸인지
		bool IsForeign(int32_t x, int32_t y) const
		{
			if (IsLand(x, y)) return false;
			if (GetNorthDistance(x, y) > 0) return true;
			glm::dvec2 lonLat = GetLonLat(x, y);
			return lonLat.y > 37.3 && (!World::IsSouthKorea(lonLat.x, lonLat.y) ||
				(lonLat.y > 37.9 && m_elevation && m_elevation->GetHeight(lonLat.x, lonLat.y) > 10.0f)); // 휴전선 근처 행정구역 도형의 빈틈도 땅
		}

		// 휴전선 북쪽과 이어진, 등고선이 하나도 없는 타일을 찾음. 이 타일은 ETOPO 고도로 채움
		void FindEmptyTiles(const std::vector<ContourSet>& sets)
		{
			// 등고선이 지나는 타일 표시
			const glm::ivec2 count(m_width / 64, m_height / 64);
			const glm::ivec2 first = m_origin / 64;
			std::vector<uint8_t> states(static_cast<size_t>(count.x) * count.y, 0); // 1 등고선 있음, 2 비어 있음
			auto getState = [&](int32_t x, int32_t y) -> uint8_t& { return states[static_cast<size_t>(y) * count.x + x]; };
			for (const ContourSet& set : sets) {
				for (const glm::ivec2& point : set.points) {
					glm::ivec2 tile = point / static_cast<int32_t>(kFixed) - first;
					if (tile.x >= 0 && tile.y >= 0 && tile.x < count.x && tile.y < count.y) getState(tile.x, tile.y) = 1;
				}
			}

			// 우리 자료가 없는 칸이 있는 타일에서 시작
			std::vector<glm::ivec2> stack;
			auto hasCell = [&](int32_t tileX, int32_t tileY, auto isMatch) { // 아홉 칸 간격으로 살펴봄
				for (int32_t y = 0; y < 64; y += 9)
					for (int32_t x = 0; x < 64; x += 9)
						if (isMatch(m_origin.x + tileX * 64 + x, m_origin.y + tileY * 64 + y)) return true;
				return false;
			};
			for (int32_t y = 0; y < count.y; y++) {
				for (int32_t x = 0; x < count.x; x++) {
					if (getState(x, y) || Geo::TileToLonLat(glm::dvec2(first) + glm::dvec2(x, y + 1), World::kTerrainMaxZoom).y < 37.3) continue;
					if (hasCell(x, y, [this](int32_t cellX, int32_t cellY) { return IsForeign(cellX, cellY); })) {
						getState(x, y) = 2;
						stack.push_back({ x, y });
					}
				}
			}

			// 맞닿은 빈 육지 타일로 넓혀 감
			while (!stack.empty()) {
				glm::ivec2 tile = stack.back();
				stack.pop_back();
				for (const glm::ivec2& step : { glm::ivec2(1, 0), glm::ivec2(-1, 0), glm::ivec2(0, 1), glm::ivec2(0, -1) }) {
					glm::ivec2 next = tile + step;
					if (next.x < 0 || next.y < 0 || next.x >= count.x || next.y >= count.y || getState(next.x, next.y)) continue;
					if (Geo::TileToLonLat(glm::dvec2(first + next), World::kTerrainMaxZoom).y < 37.75) continue; // 한강 하류 평야를 따라 남쪽으로 번지지 않게
					if (!hasCell(next.x, next.y, [this](int32_t cellX, int32_t cellY) { return IsLand(cellX, cellY); })) continue;
					getState(next.x, next.y) = 2;
					stack.push_back(next);
				}
			}
			m_empty.assign(states.size(), 0);
			size_t emptyCount = 0;
			for (size_t i = 0; i < states.size(); i++) if (states[i] == 2) { m_empty[i] = 1; emptyCount++; }
			printf("  등고선이 없어 ETOPO로 채우는 타일 %zu장\n", emptyCount);
		}
		// 칸이 등고선 없는 타일에 들어 있는지
		bool IsEmpty(int32_t x, int32_t y) const
		{
			x -= m_origin.x;
			y -= m_origin.y;
			return !m_empty.empty() && x >= 0 && y >= 0 && x < m_width && y < m_height && m_empty[static_cast<size_t>(y / 64) * (m_width / 64) + x / 64];
		}

		const glm::ivec2 m_origin; // 왼쪽 위 칸의 번호 (줌 15 전체에서 센 값)
		const int32_t m_width;     // 가로 칸 수
		const int32_t m_height;    // 세로 칸 수

	private:
		std::vector<uint8_t> m_cells; // 칸마다 육지면 1
		std::vector<int32_t> m_north; // 열마다 가장 북쪽 육지 칸의 줄 번호. 휴전선이 아닌 열은 -1
		std::vector<uint8_t> m_empty; // 타일마다 등고선이 없어 ETOPO로 채우면 1
		const Elevation* m_elevation = nullptr; // ETOPO 고도
	};

	// 묶음 하나의 삼각분할 결과
	struct GroupResult
	{
		size_t vertices   = 0;     // 삼각분할에 쓴 점 수
		bool   isFallback = false; // 변 고정에 실패해 점만 썼는지
	};

	// 타일 묶음 하나를 삼각분할해 높이 격자를 만들고 level에 담음
	GroupResult BuildGroup(const glm::ivec2& group, const std::vector<ContourSet>& sets, const LandMask& mask, const Elevation& elevation, HeightLevel& level)
	{
		GroupResult result;
		const glm::ivec2 firstCell = group * kGroupCells;
		const glm::dvec2 low  = glm::dvec2(group * kGroupTiles) - kMargin;
		const glm::dvec2 high = glm::dvec2((group + 1) * kGroupTiles) + kMargin;
		const glm::ivec2 fixedLow(low * kFixed), fixedHigh(high * kFixed);

		// 해안 칸 모으기, 육지가 하나도 없으면 만들지 않음
		std::vector<CDT::V2d<double>> vertices; // 묶음의 첫 칸을 0으로 한 칸 좌표
		std::vector<float> heights;             // 점마다 높이 (m)
		std::vector<CDT::Edge> edges;           // 고정할 등고선의 변
		const int32_t marginCells = static_cast<int32_t>(kMargin * 64);
		bool hasLand = false;
		for (int32_t y = -marginCells; y < kGroupCells + marginCells; y++) {
			for (int32_t x = -marginCells; x < kGroupCells + marginCells; x++) {
				glm::ivec2 cell = firstCell + glm::ivec2(x, y);
				if (mask.IsLand(cell.x, cell.y)) { hasLand |= x >= 0 && y >= 0 && x < kGroupCells && y < kGroupCells; continue; }
				if (mask.IsForeign(cell.x, cell.y)) continue;
				bool isShore = false;
				for (int32_t offsetY = -1; offsetY <= 1 && !isShore; offsetY++)
					for (int32_t offsetX = -1; offsetX <= 1; offsetX++)
						if (mask.IsLand(cell.x + offsetX, cell.y + offsetY)) { isShore = true; break; }
				if (isShore) {
					vertices.push_back({ static_cast<double>(x), static_cast<double>(y) });
					heights.push_back(0.0f);
				}
			}
		}
		if (!hasLand) return result;

		// 등고선이 없는 타일에는 ETOPO 고도를 약 240m마다 점으로 넣음 (원본 간격은 약 460m)
		if (elevation.IsValid()) {
			for (int32_t y = -marginCells; y <= kGroupCells + marginCells; y += 16) {
				for (int32_t x = -marginCells; x <= kGroupCells + marginCells; x += 16) {
					glm::ivec2 cell = firstCell + glm::ivec2(x, y);
					if (!mask.IsEmpty(cell.x, cell.y) || (!mask.IsLand(cell.x, cell.y) && !mask.IsForeign(cell.x, cell.y))) continue;
					glm::dvec2 lonLat = LandMask::GetLonLat(cell.x, cell.y);
					vertices.push_back({ static_cast<double>(x), static_cast<double>(y) });
					heights.push_back(elevation.GetHeight(lonLat.x, lonLat.y));
				}
			}
		}

		// 범위 안의 등고선 점과 변 모으기
		for (const ContourSet& set : sets) {
			for (const ContourLine& line : set.lines) {
				if (line.low.x > fixedHigh.x || line.low.y > fixedHigh.y || line.high.x < fixedLow.x || line.high.y < fixedLow.y) continue;
				bool wasInside = false;
				for (uint32_t i = 0; i < line.count; i++) {
					const glm::ivec2& point = set.points[line.begin + i];
					bool isInside = point.x >= fixedLow.x && point.y >= fixedLow.y && point.x <= fixedHigh.x && point.y <= fixedHigh.y;
					if (isInside) {
						vertices.push_back({ point.x / kFixed * 64.0 - firstCell.x, point.y / kFixed * 64.0 - firstCell.y });
						heights.push_back(line.height);
						if (wasInside)
							edges.push_back(CDT::Edge(static_cast<CDT::VertInd>(vertices.size() - 2), static_cast<CDT::VertInd>(vertices.size() - 1)));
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
		edges.erase(std::remove_if(edges.begin(), edges.end(), [](const CDT::Edge& edge) { return edge.v1() == edge.v2(); }), edges.end());
		result.vertices = merged.size();

		// 삼각분할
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
			size_t knownCount = mergedHeights.size();
			mergedHeights.resize(cdt->vertices.size(), 0.0f);
			std::vector<int32_t> neighborCounts(cdt->vertices.size() - knownCount, 0);
			for (const CDT::Triangle& triangle : cdt->triangles) {
				for (int i = 0; i < 3; i++) {
					if (triangle.vertices[i] >= knownCount) {
						for (int j = 0; j < 3; j++) {
							if (triangle.vertices[j] < knownCount) {
								mergedHeights[triangle.vertices[i]] += mergedHeights[triangle.vertices[j]];
								neighborCounts[triangle.vertices[i] - knownCount]++;
							}
						}
					}
				}
			}
			for (size_t i = 0; i < neighborCounts.size(); i++) if (neighborCounts[i]) mergedHeights[knownCount + i] /= neighborCounts[i];
		}

		// 삼각형 안의 격자점 높이 계산
		const int32_t size = kGroupCells + kPadding * 2; // 격자 한 변의 칸 수
		std::vector<float> grid(static_cast<size_t>(size) * size, 0.0f); // 칸마다 높이 (m)
		std::vector<float> base; // 평평한 곳을 보정하기 전의 높이
		std::vector<uint8_t> isFlat(grid.size(), 0); // 세 점 높이가 같은 삼각형 안이면 1
		for (const CDT::Triangle& triangle : cdt->triangles) {
			glm::dvec2 corners[3];
			float cornerHeights[3];
			for (int i = 0; i < 3; i++) {
				const auto& vertex = cdt->vertices[triangle.vertices[i]];
				corners[i] = { vertex.x + kPadding, vertex.y + kPadding };
				cornerHeights[i] = mergedHeights[triangle.vertices[i]];
			}
			int32_t x0 = (std::max)(0, static_cast<int32_t>(std::ceil((std::min)({ corners[0].x, corners[1].x, corners[2].x }))));
			int32_t x1 = (std::min)(size - 1, static_cast<int32_t>(std::floor((std::max)({ corners[0].x, corners[1].x, corners[2].x }))));
			int32_t y0 = (std::max)(0, static_cast<int32_t>(std::ceil((std::min)({ corners[0].y, corners[1].y, corners[2].y }))));
			int32_t y1 = (std::min)(size - 1, static_cast<int32_t>(std::floor((std::max)({ corners[0].y, corners[1].y, corners[2].y }))));
			double area = (corners[1].x - corners[0].x) * (corners[2].y - corners[0].y) - (corners[1].y - corners[0].y) * (corners[2].x - corners[0].x);
			if (area == 0.0) continue;
			bool isFlatTriangle = cornerHeights[0] == cornerHeights[1] && cornerHeights[1] == cornerHeights[2];
			for (int32_t y = y0; y <= y1; y++) {
				for (int32_t x = x0; x <= x1; x++) {
					// 둘째, 셋째 꼭짓점의 비중. 음수이거나 합이 1을 넘으면 삼각형 밖
					double weight1 = ((x - corners[0].x) * (corners[2].y - corners[0].y) - (y - corners[0].y) * (corners[2].x - corners[0].x)) / area;
					double weight2 = ((corners[1].x - corners[0].x) * (y - corners[0].y) - (corners[1].y - corners[0].y) * (x - corners[0].x)) / area;
					if (weight1 < -1e-9 || weight2 < -1e-9 || weight1 + weight2 > 1.0 + 1e-9) continue;
					size_t index = static_cast<size_t>(y) * size + x;
					grid[index] = static_cast<float>(cornerHeights[0] + (cornerHeights[1] - cornerHeights[0]) * weight1 +
						(cornerHeights[2] - cornerHeights[0]) * weight2);
					isFlat[index] = isFlatTriangle;
				}
			}
		}

		// 바다는 0m, 휴전선 북쪽은 ETOPO 고도 (없으면 3km에 걸쳐 0m로 낮춤)
		for (int32_t y = 0; y < size; y++) {
			for (int32_t x = 0; x < size; x++) {
				glm::ivec2 cell = firstCell + glm::ivec2(x - kPadding, y - kPadding);
				if (mask.IsLand(cell.x, cell.y) || (elevation.IsValid() && mask.IsForeign(cell.x, cell.y))) continue;
				size_t index = static_cast<size_t>(y) * size + x;
				int32_t northDistance = mask.GetNorthDistance(cell.x, cell.y);
				grid[index] *= northDistance > 0 ? (std::max)(0.0f, 1.0f - northDistance / 200.0f) : 0.0f;
				isFlat[index] = 0;
			}
		}

		// 평평해진 곳을 휨이 가장 작아지도록 반복 계산 (등고선 간격 5m를 넘지 않게 제한)
		base = grid;
		std::vector<uint32_t> freeCells; // 높이를 바꿀 칸 번호
		for (int32_t y = 2; y < size - 2; y++)
			for (int32_t x = 2; x < size - 2; x++)
				if (isFlat[static_cast<size_t>(y) * size + x]) freeCells.push_back(static_cast<uint32_t>(y * size + x));
		for (int32_t iteration = 0; iteration < 160; iteration++) {
			for (uint32_t cellId : freeCells) {
				const float* cell = &grid[cellId];
				float nearSum     = cell[-1] + cell[1] + cell[-size] + cell[size];                       // 상하좌우 한 칸
				float diagonalSum = cell[-size - 1] + cell[-size + 1] + cell[size - 1] + cell[size + 1]; // 대각선 한 칸
				float farSum      = cell[-2] + cell[2] + cell[-2 * size] + cell[2 * size];               // 상하좌우 두 칸
				float target = (8.0f * nearSum - 2.0f * diagonalSum - farSum) / 20.0f;
				grid[cellId] = std::clamp(target, base[cellId] > 0.0f ? base[cellId] - 4.9f : base[cellId], base[cellId] + 4.9f);
			}
		}

		// 간척지처럼 0m인 육지는 바다와 구분되게 0.3m로 올림
		for (int32_t y = 0; y < size; y++) {
			for (int32_t x = 0; x < size; x++) {
				float& height = grid[static_cast<size_t>(y) * size + x];
				if (std::abs(height) < 0.3f && mask.IsLand(firstCell.x + x - kPadding, firstCell.y + y - kPadding)) height = 0.3f;
			}
		}

		// 타일별로 저장
		for (int32_t tileY = 0; tileY < kGroupTiles; tileY++) {
			for (int32_t tileX = 0; tileX < kGroupTiles; tileX++) {
				bool isUsed = false; // 육지나 휴전선 북쪽 200칸 안이 들어 있는지
				for (int32_t y = 0; y < 64 && !isUsed; y++) {
					for (int32_t x = 0; x < 64; x++) {
						const int32_t cellX = firstCell.x + tileX * 64 + x;
						const int32_t cellY = firstCell.y + tileY * 64 + y;
						const int32_t northDistance = mask.GetNorthDistance(cellX, cellY);
						if (mask.IsLand(cellX, cellY) || (northDistance > 0 && northDistance < 200)) { isUsed = true; break; }
					}
				}
				if (!isUsed) continue;
				HeightLevel::Block& block = level.Add(group.x * kGroupTiles + tileX, group.y * kGroupTiles + tileY);
				for (int32_t y = 0; y < 64; y++)
					for (int32_t x = 0; x < 64; x++)
						block[y * 64 + x] = World::PackHeight(grid[static_cast<size_t>(kPadding + tileY * 64 + y) * size + kPadding + tileX * 64 + x]);
			}
		}
		return result;
	}
}

// 등고선과 행정구역으로 지형 타일을 만들어 저장. ground에는 줌 15 높이가 남아 건물의 땅 높이로 쓰임
void ConvertTerrain(const Options& options, TileStore& store, HeightLevel& ground)
{
	StepTimer timer;
	const int32_t zoom = World::kTerrainMaxZoom;
	glm::dvec2 northWest = Geo::LonLatToTile({ options.box[0], options.box[3] }, zoom);
	glm::dvec2 southEast = Geo::LonLatToTile({ options.box[2], options.box[1] }, zoom);
	glm::ivec2 firstGroup(glm::floor(northWest / static_cast<double>(kGroupTiles)));
	glm::ivec2 lastGroup(glm::floor(southEast / static_cast<double>(kGroupTiles)));
	const int32_t border = 9; // 여유 범위까지 포함한 타일
	glm::dvec2 loadLow  = glm::dvec2(firstGroup * kGroupTiles - border);
	glm::dvec2 loadHigh = glm::dvec2((lastGroup + 1) * kGroupTiles + border);

	// 1. 등고선 읽기
	std::vector<std::filesystem::path> files = FindShapes(options.shpRoot / L"등고선" / L"등고선_모음");
	std::vector<ContourSet> sets(options.threads * 4); // 스레드끼리 덜 기다리게 여러 모음에 나누어 담음
	std::vector<std::mutex> setMutex(sets.size());
	std::atomic<uint64_t> pointCount{ 0 };
	std::atomic<uint64_t> lineCount{ 0 };
	int32_t sourceId = 100; // 건물 파일은 0부터, 등고선 파일은 100부터
	for (const std::filesystem::path& path : files) {
		ShapeFile file(path);
		if (!file.m_isValid) throw std::runtime_error("등고선 파일을 읽을 수 없음: " + path.string());
		store.SetSource(sourceId++, "contour",
			reinterpret_cast<const char*>(std::filesystem::relative(path, options.shpRoot).generic_u8string().c_str()),
			std::filesystem::file_size(path), std::filesystem::last_write_time(path).time_since_epoch().count(), file.GetCount());
		auto getTile = [zoom](double x, double y) { return Geo::LonLatToTile(Geo::GetTm5179().Inverse({ x, y }), zoom); };
		auto isOverlapping = [&](const double* box) { // 좌표축이 조금 기울어 있으므로 네 모서리로 비교
			glm::dvec2 low(1e18), high(-1e18);
			for (int corner = 0; corner < 4; corner++) {
				glm::dvec2 point = getTile(box[(corner & 1) * 2], box[(corner >> 1) * 2 + 1]);
				low  = glm::min(low, point);
				high = glm::max(high, point);
			}
			return low.x <= loadHigh.x && low.y <= loadHigh.y && high.x >= loadLow.x && high.y >= loadLow.y;
		};
		if (!isOverlapping(file.m_box)) continue;
		const int32_t field = file.FindField("CONT");
		RunParallel(file.GetCount(), options.threads, 64, [&](size_t record) {
			ShapeView shape;
			if (!file.Read(static_cast<uint32_t>(record), shape) || !isOverlapping(shape.box)) return;
			ContourSet& set = sets[record / 64 % sets.size()];
			thread_local std::vector<glm::dvec2> line; // 스레드마다 다시 써서 메모리 할당을 줄임
			thread_local std::vector<uint8_t> keep;
			float height = static_cast<float>(file.GetNumber(static_cast<uint32_t>(record), field));
			for (int32_t part = 0; part < shape.partCount; part++) {
				// 0.5m 안에 붙은 점을 빼고 단순하게 줄임
				line.clear();
				for (int32_t i = shape.GetPartStart(part); i < shape.GetPartEnd(part); i++) {
					glm::dvec2 point;
					shape.GetPoint(i, point.x, point.y);
					if (line.empty() || glm::dot(point - line.back(), point - line.back()) > 0.25) line.push_back(point);
				}
				if (line.size() < 2) continue;
				Simplify(line, 2.5, keep);
				ContourLine contour{ height, 0, 0, glm::ivec2(INT32_MAX), glm::ivec2(INT32_MIN) };
				size_t keptCount = 0;
				for (size_t i = 0; i < line.size(); i++) if (keep[i]) line[keptCount++] = getTile(line[i].x, line[i].y);

				// 정수 좌표로 바꿔 모음에 담음
				std::lock_guard<std::mutex> lock(setMutex[record / 64 % sets.size()]);
				contour.begin = static_cast<uint32_t>(set.points.size());
				contour.count = static_cast<uint32_t>(keptCount);
				for (size_t i = 0; i < keptCount; i++) {
					glm::ivec2 point(glm::round(line[i] * kFixed));
					set.points.push_back(point);
					contour.low  = glm::min(contour.low, point);
					contour.high = glm::max(contour.high, point);
				}
				set.lines.push_back(contour);
				pointCount += keptCount;
				lineCount++;
			}
		});
	}
	printf("  등고선 %llu개, 단순화한 점 %llu개\n", static_cast<unsigned long long>(lineCount), static_cast<unsigned long long>(pointCount));
	timer.Print("등고선 읽기");

	// 2. 육지 구분
	glm::ivec2 maskFirst(loadLow);
	glm::ivec2 maskCount = glm::ivec2(loadHigh) - maskFirst;
	LandMask mask(maskFirst, maskCount);
	for (const std::filesystem::path& path : FindShapes(options.shpRoot / L"행정구역" / L"행정구역 모음")) {
		ShapeFile file(path);
		if (!file.m_isValid) throw std::runtime_error("행정구역 파일을 읽을 수 없음: " + path.string());
		ShapeView shape;
		for (uint32_t i = 0; i < file.GetCount(); i++) if (file.Read(i, shape)) mask.Fill(shape);
	}
	auto sharedElevation = std::make_shared<Elevation>();
	Elevation& elevation = *sharedElevation;
	if (!options.elevation.empty() && !elevation.Load(options.elevation)) throw std::runtime_error("고도 파일을 읽을 수 없음: " + options.elevation.string());
	if (!elevation.IsValid()) printf("  고도 파일이 없어 휴전선 부근의 빈 땅은 0m에 가깝게 저장됨\n");
	mask.FillGaps();
	mask.AddContours(sets, elevation);
	if (elevation.IsValid()) mask.FindEmptyTiles(sets);
	timer.Print("행정구역으로 육지 구분");

	// 3~4. 묶음별 삼각분할
	std::vector<glm::ivec2> groups;
	for (int32_t y = firstGroup.y; y <= lastGroup.y; y++)
		for (int32_t x = firstGroup.x; x <= lastGroup.x; x++) groups.push_back({ x, y });
	std::atomic<int32_t> doneCount{ 0 };     // 끝난 묶음 수
	std::atomic<int32_t> fallbackCount{ 0 }; // 점만으로 삼각분할한 묶음 수
	RunParallel(groups.size(), options.threads, 1, [&](size_t i) {
		GroupResult result = BuildGroup(groups[i], sets, mask, elevation, ground);
		if (result.isFallback) { fallbackCount++; printf("  묶음 %d,%d: 변 고정 실패, 점만 사용\n", groups[i].x, groups[i].y); }
		if (++doneCount % 50 == 0) { printf("  삼각분할 %d / %zu 묶음\n", doneCount.load(), groups.size()); fflush(stdout); }
	});
	timer.Print("삼각분할과 높이 격자");

	// 휴전선 북쪽은 타일이 없어도 땅이므로 가장자리와 상위 줌이 0m로 꺼지지 않게 고도 파일의 높이를 사용
	if (elevation.IsValid()) ground.m_outside = [sharedElevation](double x, double y, int32_t z) { // 건물 단계에서도 부르므로 고도 자료를 함께 가지고 있음
		glm::dvec2 lonLat = Geo::TileToLonLat({ x, y }, z);
		if (lonLat.y < 37.3 || lonLat.x < 124.0 || lonLat.x > 129.5) return 0.0f;
		float height = sharedElevation->GetHeight(lonLat.x, lonLat.y);
		return !World::IsSouthKorea(lonLat.x, lonLat.y) || (lonLat.y > 37.9 && lonLat.x < 128.4 && height > 10.0f) ? height : 0.0f;
	};

	// 5. 줌 15부터 차례로 저장하고 상위 줌을 만듦
	const HeightLevel* level = &ground;  // 지금 저장하는 줌
	std::unique_ptr<HeightLevel> owned;  // 줌 14부터는 여기서 만든 높이를 가리킴
	for (int32_t z = zoom; z >= World::kTerrainMinZoom; z--) {
		std::unique_ptr<HeightLevel> parent = z > World::kTerrainMinZoom ? std::make_unique<HeightLevel>(z - 1) : nullptr;
		if (parent) parent->m_outside = level->m_outside;

		// 타일 저장. 둘레 한 칸씩은 옆 타일의 높이
		std::vector<glm::ivec2> tiles = level->GetTiles();
		RunParallel(tiles.size(), options.threads, 16, [&](size_t i) {
			World::TerrainTile terrain;
			glm::ivec2 tile = tiles[i];
			for (int32_t row = -1; row <= World::kGridSize; row++)
				for (int32_t column = -1; column <= World::kGridSize; column++)
					terrain.GetValue(column, row) = level->GetVertex(tile.x * 64 + column, tile.y * 64 + row);
			if (z < zoom) {
				for (int32_t child = 0; child < 4; child++) { // 한 단계 자세한 타일이 있는지 표시
					std::vector<uint8_t> unused;
					if (store.Get(World::GetTileId(World::TileLayer::Terrain, z + 1, tile.x * 2 + (child & 1), tile.y * 2 + (child >> 1)), unused))
						terrain.childMask |= 1 << child;
				}
			}
			store.Put(World::GetTileId(World::TileLayer::Terrain, z, tile.x, tile.y), World::EncodeTerrain(terrain));
		});
		printf("  줌 %d: %zu장\n", z, tiles.size());

		// 상위 타일의 높이는 둘레 아홉 점의 가중 평균
		if (parent) {
			std::vector<glm::ivec2> parentTiles;
			for (const glm::ivec2& tile : tiles) parentTiles.push_back({ tile.x >> 1, tile.y >> 1 });
			std::sort(parentTiles.begin(), parentTiles.end(), [](const glm::ivec2& left, const glm::ivec2& right) {
				return left.x != right.x ? left.x < right.x : left.y < right.y;
			});
			parentTiles.erase(std::unique(parentTiles.begin(), parentTiles.end()), parentTiles.end());
			RunParallel(parentTiles.size(), options.threads, 16, [&](size_t i) {
				HeightLevel::Block& block = parent->Add(parentTiles[i].x, parentTiles[i].y);
				static const uint32_t kWeights[3] = { 1, 2, 1 };
				for (int32_t y = 0; y < 64; y++) {
					for (int32_t x = 0; x < 64; x++) {
						uint32_t sum = 8; // 16으로 나눌 때 반올림되게
						for (int32_t offsetY = -1; offsetY <= 1; offsetY++)
							for (int32_t offsetX = -1; offsetX <= 1; offsetX++)
								sum += kWeights[offsetX + 1] * kWeights[offsetY + 1] *
									level->GetVertex((parentTiles[i].x * 64 + x) * 2 + offsetX, (parentTiles[i].y * 64 + y) * 2 + offsetY);
						block[y * 64 + x] = static_cast<uint16_t>(sum / 16);
					}
				}
			});
		}
		owned = std::move(parent);
		level = owned.get();
	}
	timer.Print("지형 타일 저장");
}
