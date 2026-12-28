#include <pch.h>
#include "World/Sunlight.h"
#include "World/BuildingStyles.h"
#include "World/TileLoader.h"
#include "Geo/GeoProjection.h"

namespace World
{
	glm::dvec3 GetSunDirection(double longitude, double latitude, double hour, int32_t dayOfYear)
	{
		latitude *= Geo::kDegToRad;
		const double year = 2.0 * Geo::kPi * (dayOfYear - 81) / 364.0;
		const double equation = 9.87 * std::sin(2.0 * year) - 7.53 * std::cos(year) - 1.5 * std::sin(year); // 균시차(분)
		const double solarTime = hour - 9.0 + longitude / 15.0 + equation / 60.0;
		const double hourAngle = (solarTime - 12.0) * 15.0 * Geo::kDegToRad;
		const double declination = 23.44 * Geo::kDegToRad * std::sin(2.0 * Geo::kPi * (dayOfYear + 284) / 365.0);
		return { -std::cos(declination) * std::sin(hourAngle),
			std::cos(latitude) * std::sin(declination) - std::sin(latitude) * std::cos(declination) * std::cos(hourAngle),
			std::sin(latitude) * std::sin(declination) + std::cos(latitude) * std::cos(declination) * std::cos(hourAngle) };
	}

	void Sunlight::SetPoint(const std::string& tileFile, const glm::dvec3& lonLat, const BuildingStyles& styles)
	{
		constexpr double range = 2000.0;
		m_point = lonLat;
		m_walls.clear();
		for (std::vector<uint32_t>& walls : m_directions) walls.clear();
		if (!IsBuildingArea(glm::dvec2(lonLat))) return;
		const glm::dvec2 center = Geo::LonLatToTile(glm::dvec2(lonLat), kBuildingMaxZoom);
		const double tileMeters = 2.0 * Geo::kPi * Geo::kSemiMajor * std::cos(lonLat.y * Geo::kDegToRad) / std::ldexp(1.0, kBuildingMaxZoom), reach = range / tileMeters;
		std::vector<uint8_t> bytes;
		for (int32_t y = static_cast<int32_t>(std::floor(center.y - reach)); y <= center.y + reach; y++)
		for (int32_t x = static_cast<int32_t>(std::floor(center.x - reach)); x <= center.x + reach; x++) {
			BuildingTile tile;
			if (!ReadBlob(tileFile, TileLayer::Building, { kBuildingMaxZoom, x, y }, bytes) || !DecodeBuildings(bytes.data(), bytes.size(), tile)) continue;
			const glm::dvec2 middle(x + 0.5 - center.x, center.y - y - 0.5); // 지점에서 타일 가운데까지 (타일 단위, 북쪽이 +)
			const double unit = tile.header.range / 32767.0;
			size_t point = 0, ring = 0;
			for (const BuildingRecord& record : tile.records) {
				const bool isUsed = !styles.IsHiddenAlone(record) && record.ground + record.height > lonLat.z; // 지점보다 낮은 건물은 해를 가리지 못함
				size_t first = point; // 고리의 정점 수를 더해도 vertexCount보다 적은 건물이 있어 따로 셈
				for (uint32_t r = 0; r < record.ringCount; r++) {
					const uint32_t count = tile.ringSizes[ring + r];
					auto position = [&](uint32_t i) { return glm::vec2((middle + glm::dvec2(tile.positions[(first + i % count) * 2], tile.positions[(first + i % count) * 2 + 1]) * unit) * tileMeters); };
					for (uint32_t i = 0; isUsed && i < count; i++) {
						const Wall wall{ position(i), position(i + 1), record.lowest - 0.5f, record.ground + record.height, record.heightSource == static_cast<uint8_t>(HeightSource::Estimated) };
						if ((std::min)(glm::length(wall.from), glm::length(wall.to)) > range) continue;
						const double angle = std::atan2(wall.from.x, wall.from.y) * Geo::kRadToDeg, turn = std::remainder(std::atan2(wall.to.x, wall.to.y) * Geo::kRadToDeg - angle, 360.0);
						const int32_t low = static_cast<int32_t>(std::floor(angle + (std::min)(turn, 0.0) - 1e-3)), high = static_cast<int32_t>(std::floor(angle + (std::max)(turn, 0.0) + 1e-3));
						for (int32_t direction = low; direction <= high; direction++) m_directions[(direction + 720) % 360].push_back(static_cast<uint32_t>(m_walls.size()));
						m_walls.push_back(wall);
					}
					first += count;
				}
				point += record.vertexCount; ring += record.ringCount;
			}
		}
	}

	SunlightResult Sunlight::Measure(HeightReader& heights, int32_t dayOfYear) const
	{
		using State = SunlightResult::State;
		SunlightResult result;
		const double cosLat = std::cos(m_point.y * Geo::kDegToRad), metersPerDegree = Geo::kSemiMajor * Geo::kDegToRad;
		// 외국은 한국 시각 0시에 해가 떠 있을 수 있으므로 그곳의 한밤중부터 하루를 셈
		const double midnight = IsBuildingArea(glm::dvec2(m_point)) ? 0.0 : std::round((135.0 - m_point.x) / 15.0);
		for (int32_t i = 0; i < 288; i++) {
			const double from = midnight + i * kStep;
			const glm::dvec3 sun = GetSunDirection(m_point.x, m_point.y, from + kStep * 0.5, dayOfYear);
			if (sun.z <= 0.0) continue;
			const glm::dvec2 direction = glm::normalize(glm::dvec2(sun));
			const double slope = sun.z / glm::length(glm::dvec2(sun)); // 1m 갈 때 올라가는 높이
			State state = State::Sun;

			const int32_t azimuth = static_cast<int32_t>(std::floor(std::atan2(direction.x, direction.y) * Geo::kRadToDeg));
			for (uint32_t index : m_directions[(azimuth + 360) % 360]) {
				const Wall& wall = m_walls[index];
				const glm::dvec2 start(wall.from), edge = glm::dvec2(wall.to) - start;
				const double cross = direction.x * edge.y - direction.y * edge.x;
				if (std::abs(cross) < 1e-9) continue;
				const double along = (start.x * edge.y - start.y * edge.x) / cross, across = (start.x * direction.y - start.y * direction.x) / cross;
				const double height = m_point.z + along * slope;
				if (along < 0.0 || across < 0.0 || across > 1.0 || height < wall.base || height > wall.roof) continue;
				state = wall.isEstimated ? State::Estimated : State::Building;
				if (state == State::Building) break; // 추정한 건물 뒤에 높이를 아는 건물이 또 있는지 끝까지 확인
			}
			if (state != State::Building) for (double along = 20.0; along < 10000.0; along += (std::max)(10.0, along * 0.02)) {
				const double height = m_point.z + along * slope + along * along / (2.0 * Geo::kSemiMajor); // 지구가 둥근 만큼 먼 땅은 낮아 보임
				if (height > 3000.0) break;
				if (heights.GetHeight(m_point.x + direction.x * along / (metersPerDegree * cosLat), m_point.y + direction.y * along / metersPerDegree) > height) { state = State::Terrain; break; }
			}
			if (!result.spans.empty() && result.spans.back().state == state && from - result.spans.back().to < kStep * 0.5) result.spans.back().to = from + kStep;
			else result.spans.push_back({ from, from + kStep, state });
		}
		return result;
	}

	double SunlightResult::GetHours(double from, double to, bool withEstimated) const
	{
		double hours = 0.0;
		for (const Span& span : spans) if (span.state == State::Sun || (withEstimated && span.state == State::Estimated)) hours += (std::max)(0.0, (std::min)(to, span.to) - (std::max)(from, span.from));
		return hours;
	}

	double SunlightResult::GetLongest(double from, double to, bool withEstimated) const
	{
		double longest = 0.0, current = 0.0, last = 0.0;
		for (const Span& span : spans) {
			if (span.from - last > 1e-6) current = 0.0; // 밤이 끼어 있음
			last = span.to;
			if (span.state != State::Sun && !(withEstimated && span.state == State::Estimated)) { current = 0.0; continue; }
			current += (std::max)(0.0, (std::min)(to, span.to) - (std::max)(from, span.from));
			longest = (std::max)(longest, current);
		}
		return longest;
	}
}
