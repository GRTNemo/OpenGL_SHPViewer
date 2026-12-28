#pragma once
#include <functional>
#include <string>
#include <vector>
#include <glm/glm.hpp>

namespace World
{
	class BuildingStyles;
	class HeightReader;

	// 해가 있는 방향. 그 자리의 (동, 북, 위) 기준이고 hour는 한국 시각
	glm::dvec3 GetSunDirection(double longitude, double latitude, double hour, int32_t dayOfYear);

	// 하루의 일조 결과
	struct SunlightResult
	{
		enum class State : uint8_t { Sun, Estimated, Building, Terrain }; // 비침, 추정 높이 건물에만 가림, 건물에 가림, 산에 가림
		struct Span
		{
			double from, to; // 한국 시각. 외국은 0보다 작거나 24보다 클 수 있음
			State  state;
		};
		std::vector<Span> spans; // 해가 떠 있는 동안
		// 추정 높이 건물에만 가린 시간은 isEstimatedIncluded가 true면 비치는 것으로 셈
		double GetHours(double from, double to, bool isEstimatedIncluded = false) const;   // from~to시 사이 비치는 시간의 합
		double GetLongest(double from, double to, bool isEstimatedIncluded = false) const; // 끊기지 않고 비치는 가장 긴 시간
	};

	// 한 지점에서 해가 건물과 산에 가리는 시간을 잰다. 화면에 읽힌 타일과 상관없이 둘레 2km의 모든 건물과 10km의 지형을 사용
	class Sunlight
	{
	public:
		static constexpr double kStep = 1.0 / 12.0; // 5분마다 검사 (시간 단위)
		// 지점을 정하고 둘레 건물의 벽을 모음. 하나씩 숨긴 건물은 없는 것으로 봄
		void SetPoint(const std::string& tileFile, const glm::dvec3& lonLat, const BuildingStyles& styles, bool isFlat); // isFlat: 땅의 높낮이를 껐는지
		SunlightResult Measure(HeightReader& heights, int32_t dayOfYear) const; // 그 날 하루의 일조
		const glm::dvec3& GetPoint() const { return m_point; }
		size_t GetWallCount() const { return m_walls.size(); }

	private:
		struct Wall
		{
			glm::vec2 from, to;   // 지점 기준 동·북 거리 (m)
			float base, roof;     // 벽의 아래와 위 (해발 m)
			bool  isEstimated;    // 높이를 추정한 건물인지
		};
		glm::dvec3 m_point{ 0.0 };               // 재는 지점 (경도, 위도, 해발)
		std::vector<Wall> m_walls;               // 둘레 2km 건물의 벽
		std::vector<uint32_t> m_directions[360]; // 방위 1도마다 그쪽에 걸친 벽의 번호
	};
}
