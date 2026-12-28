#pragma once
#include <functional>
#include <string>
#include <vector>
#include <glm/glm.hpp>

namespace World
{
	class BuildingStyles;
	class HeightReader;

	glm::dvec3 GetSunDirection(double longitude, double latitude, double hour, int32_t dayOfYear); // 그 자리의 (동, 북, 위) 방향. hour는 한국 시각

	// 하루의 일조 결과
	struct SunlightResult
	{
		enum class State : uint8_t { Sun, Estimated, Building, Terrain }; // 비침, 추정 높이 건물에만 가림, 건물에 가림, 산에 가림
		struct Span { double from, to; State state; }; // 한국 시각. 외국은 0보다 작거나 24보다 클 수 있음
		std::vector<Span> spans; // 해가 떠 있는 동안
		double GetHours(double from, double to, bool withEstimated = false) const;   // from~to시 사이 비치는 시간의 합
		double GetLongest(double from, double to, bool withEstimated = false) const; // 끊기지 않고 비치는 가장 긴 시간. withEstimated: 추정 높이 건물이 없다고 봄
	};

	// 한 지점에서 해가 건물과 산에 가리는 시간을 잰다. 화면에 읽힌 타일과 상관없이 둘레 2km의 모든 건물과 10km의 지형을 사용
	class Sunlight
	{
	public:
		static constexpr double kStep = 1.0 / 12.0;    // 5분마다 검사
		void SetPoint(const std::string& tileFile, const glm::dvec3& lonLat, const BuildingStyles& styles); // 하나씩 숨긴 건물은 없는 것으로 봄
		SunlightResult Measure(HeightReader& heights, int32_t dayOfYear) const;
		const glm::dvec3& GetPoint() const { return m_point; }
		size_t GetWallCount() const { return m_walls.size(); }

	private:
		struct Wall { glm::vec2 from, to; float base, roof; bool isEstimated; }; // 지점 기준 동·북 거리(m)와 해발
		glm::dvec3 m_point{ 0.0 };
		std::vector<Wall> m_walls;
		std::vector<uint32_t> m_directions[360]; // 방위 1도마다 그쪽에 걸친 벽
	};
}
