#pragma once
#include <cstdint>
#include <string>
#include <vector>
#include <chrono>
#include <GLES3/gl3.h>

// 한 프레임의 그리기 비용 측정 (CPU 시간, GPU 시간, 드로우 콜, 삼각형)
class PerfStats
{
public:
	static PerfStats& Get() { static PerfStats instance; return instance; }

	void InitGpuTimer();  // GL 컨텍스트 생성 후 호출
	void BeginFrame();
	void EndFrame();      // 화면 교체 직전 호출

	void AddDraw(GLenum mode, int64_t indexCount, int32_t instanceCount = 1) {
		m_drawCalls++;
		if (mode == GL_TRIANGLES) m_triangles += indexCount / 3 * instanceCount;
	}
	void AddLoadTime(const std::string& name, std::chrono::steady_clock::time_point start); // 여는 과정 시간 기록

	int32_t m_drawCalls = 0;
	int64_t m_triangles = 0;
	int32_t m_lastDrawCalls = 0;   // 직전 프레임 값
	int64_t m_lastTriangles = 0;
	double  m_cpuMs = 0.0;
	double  m_gpuMs = 0.0;
	int64_t m_tileMemoryBytes = 0; // 지도·지형·건물 타일이 쓰는 GPU 메모리
	std::string m_extra;           // 화면별 추가 정보
	std::vector<std::pair<std::string, double>> m_loadTimes;

private:
	static constexpr int32_t kQueryCount = 4;
	GLuint m_queries[kQueryCount] = {};
	bool   m_isPending[kQueryCount] = {};
	int32_t m_frameIndex = 0;
	bool   m_hasGpuTimer = false;
	bool   m_isQueryOpen = false;
	std::chrono::steady_clock::time_point m_cpuStart;
};
