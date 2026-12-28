#include <pch.h>
#include "World/Sunlight.h"
#include "World/BuildingStyles.h"
#include "World/TileLoader.h"
#include "Geo/GeoProjection.h"

namespace World
{
	// 날짜와 한국 시각으로 해의 방향을 계산
	glm::dvec3 GetSunDirection(double longitude, double latitude, double hour, int32_t dayOfYear)
	{
		latitude *= Geo::kDegToRad;
		const double yearAngle    = 2.0 * Geo::kPi * (dayOfYear - 81) / 364.0;
		const double timeEquation = 9.87 * std::sin(2.0 * yearAngle) - 7.53 * std::cos(yearAngle) - 1.5 * std::sin(yearAngle); // 균시차(분)
		const double solarTime    = hour - 9.0 + longitude / 15.0 + timeEquation / 60.0;
		const double hourAngle    = (solarTime - 12.0) * 15.0 * Geo::kDegToRad;
		const double declination  = 23.44 * Geo::kDegToRad * std::sin(2.0 * Geo::kPi * (dayOfYear + 284) / 365.0); // 적위
		return { -std::cos(declination) * std::sin(hourAngle),
			std::cos(latitude) * std::sin(declination) - std::sin(latitude) * std::cos(declination) * std::cos(hourAngle),
			std::sin(latitude) * std::sin(declination) + std::cos(latitude) * std::cos(declination) * std::cos(hourAngle) };
	}

	// 지점을 정하고 둘레 건물의 벽을 모아 방위별로 나눠 둠
	void Sunlight::SetPoint(const std::string& tileFile, const glm::dvec3& lonLat, const BuildingStyles& styles, bool isFlat)
	{
		constexpr double range = 2000.0; // 건물을 살펴보는 거리 (m)
		m_point = lonLat;
		m_walls.clear();
		for (std::vector<uint32_t>& walls : m_directions) walls.clear();
		if (!IsBuildingArea(glm::dvec2(lonLat))) return;
		const glm::dvec2 center = Geo::LonLatToTile(glm::dvec2(lonLat), kBuildingMaxZoom);
		const double tileMeters = 2.0 * Geo::kPi * Geo::kSemiMajor * std::cos(lonLat.y * Geo::kDegToRad) / std::ldexp(1.0, kBuildingMaxZoom);
		const double reach      = range / tileMeters; // 타일 단위로 바꾼 거리
		std::vector<uint8_t> bytes;
		for (int32_t y = static_cast<int32_t>(std::floor(center.y - reach)); y <= center.y + reach; y++)
		for (int32_t x = static_cast<int32_t>(std::floor(center.x - reach)); x <= center.x + reach; x++) {
			BuildingTile tile;
			if (!ReadBlob(tileFile, TileLayer::Building, { kBuildingMaxZoom, x, y }, bytes) || !DecodeBuildings(bytes.data(), bytes.size(), tile)) continue;
			if (isFlat) FlattenBuildings(tile);
			const glm::dvec2 middle(x + 0.5 - center.x, center.y - y - 0.5); // 지점에서 타일 가운데까지 (타일 단위, 북쪽이 +)
			const double unit = tile.header.range / 32767.0; // 저장된 좌표 1의 길이 (타일 단위)
			size_t point = 0, ring = 0; // 이 건물의 첫 정점과 첫 고리
			for (const BuildingRecord& record : tile.records) {
				const bool isUsed = !styles.IsHiddenAlone(record) && record.ground + record.height > lonLat.z; // 지점보다 낮은 건물은 해를 가리지 못함
				size_t first = point; // 고리의 정점 수를 더해도 vertexCount보다 적은 건물이 있어 따로 셈
				for (uint32_t ringIndex = 0; ringIndex < record.ringCount; ringIndex++) {
					const uint32_t count = tile.ringSizes[ring + ringIndex];
					// 지점에서 고리의 정점까지 (m)
					auto getPosition = [&](uint32_t vertexIndex) {
						return glm::vec2((middle + glm::dvec2(tile.positions[(first + vertexIndex % count) * 2],
							tile.positions[(first + vertexIndex % count) * 2 + 1]) * unit) * tileMeters);
					};
					for (uint32_t i = 0; isUsed && i < count; i++) {
						const Wall wall{ getPosition(i), getPosition(i + 1), record.lowest - 0.5f, record.ground + record.height,
							record.heightSource == static_cast<uint8_t>(HeightSource::Estimated) };
						if ((std::min)(glm::length(wall.from), glm::length(wall.to)) > range) continue;

						// 벽이 걸친 방위마다 번호를 적음. 방위가 0도 아래나 360도 위로 나갈 수 있어 나머지로 되돌림
						const double angle = std::atan2(wall.from.x, wall.from.y) * Geo::kRadToDeg;
						const double turn  = std::remainder(std::atan2(wall.to.x, wall.to.y) * Geo::kRadToDeg - angle, 360.0);
						const int32_t low  = static_cast<int32_t>(std::floor(angle + (std::min)(turn, 0.0) - 1e-3));
						const int32_t high = static_cast<int32_t>(std::floor(angle + (std::max)(turn, 0.0) + 1e-3));
						for (int32_t direction = low; direction <= high; direction++)
							m_directions[(direction + 720) % 360].push_back(static_cast<uint32_t>(m_walls.size()));
						m_walls.push_back(wall);
					}
					first += count;
				}
				point += record.vertexCount;
				ring  += record.ringCount;
			}
		}
	}

	// 하루를 5분씩 나눠 해 쪽으로 선을 그어 보고, 가리는 것에 따라 구간으로 묶음
	SunlightResult Sunlight::Measure(HeightReader& heights, int32_t dayOfYear) const
	{
		using State = SunlightResult::State;
		SunlightResult result;
		const double cosLatitude = std::cos(m_point.y * Geo::kDegToRad), metersPerDegree = Geo::kSemiMajor * Geo::kDegToRad;
		// 외국은 한국 시각 0시에 해가 떠 있을 수 있으므로 그곳의 한밤중부터 하루를 셈
		const double midnight = IsBuildingArea(glm::dvec2(m_point)) ? 0.0 : std::round((135.0 - m_point.x) / 15.0);
		for (int32_t i = 0; i < 288; i++) { // 24시간 / 5분
			const double from = midnight + i * kStep;
			const glm::dvec3 sun = GetSunDirection(m_point.x, m_point.y, from + kStep * 0.5, dayOfYear);
			if (sun.z <= 0.0) continue;
			const glm::dvec2 direction = glm::normalize(glm::dvec2(sun));
			const double slope = sun.z / glm::length(glm::dvec2(sun)); // 1m 갈 때 올라가는 높이
			State state = State::Sun;

			// 건물: 해가 있는 방위에 걸친 벽만 검사
			const int32_t azimuth = static_cast<int32_t>(std::floor(std::atan2(direction.x, direction.y) * Geo::kRadToDeg));
			for (uint32_t index : m_directions[(azimuth + 360) % 360]) {
				const Wall& wall = m_walls[index];
				const glm::dvec2 start(wall.from), edge = glm::dvec2(wall.to) - start;
				const double cross = direction.x * edge.y - direction.y * edge.x;
				if (std::abs(cross) < 1e-9) continue;
				const double along  = (start.x * edge.y - start.y * edge.x) / cross;           // 지점에서 벽까지 거리 (m)
				const double across = (start.x * direction.y - start.y * direction.x) / cross; // 벽의 어디인지 (0 ~ 1)
				const double height = m_point.z + along * slope;
				if (along < 0.0 || across < 0.0 || across > 1.0 || height < wall.base || height > wall.roof) continue;
				state = wall.isEstimated ? State::Estimated : State::Building;
				if (state == State::Building) break; // 추정한 건물 뒤에 높이를 아는 건물이 또 있는지 끝까지 확인
			}
			// 산: 멀어질수록 간격을 넓혀 땅 높이와 견줌
			if (state != State::Building) {
				for (double along = 20.0; along < 10000.0; along += (std::max)(10.0, along * 0.02)) {
					const double height = m_point.z + along * slope + along * along / (2.0 * Geo::kSemiMajor); // 지구가 둥근 만큼 먼 땅은 낮아 보임
					if (height > 3000.0) break;
					if (heights.GetHeight(m_point.x + direction.x * along / (metersPerDegree * cosLatitude),
						m_point.y + direction.y * along / metersPerDegree) > height) {
						state = State::Terrain;
						break;
					}
				}
			}

			// 앞 구간과 이어지고 상태가 같으면 늘림
			if (!result.spans.empty() && result.spans.back().state == state && from - result.spans.back().to < kStep * 0.5)
				result.spans.back().to = from + kStep;
			else
				result.spans.push_back({ from, from + kStep, state });
		}
		return result;
	}

	// from~to시 사이 비치는 시간의 합
	double SunlightResult::GetHours(double from, double to, bool isEstimatedIncluded) const
	{
		double hours = 0.0;
		for (const Span& span : spans) {
			if (span.state == State::Sun || (isEstimatedIncluded && span.state == State::Estimated))
				hours += (std::max)(0.0, (std::min)(to, span.to) - (std::max)(from, span.from));
		}
		return hours;
	}

	// from~to시 사이에서 끊기지 않고 비치는 가장 긴 시간
	double SunlightResult::GetLongest(double from, double to, bool isEstimatedIncluded) const
	{
		double longest = 0.0, current = 0.0, last = 0.0;
		for (const Span& span : spans) {
			if (span.from - last > 1e-6) current = 0.0; // 밤이 끼어 있음
			last = span.to;
			if (span.state != State::Sun && !(isEstimatedIncluded && span.state == State::Estimated)) { current = 0.0; continue; }
			current += (std::max)(0.0, (std::min)(to, span.to) - (std::max)(from, span.from));
			longest = (std::max)(longest, current);
		}
		return longest;
	}
}
