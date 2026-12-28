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
	void BeginFrame();    // 한 프레임을 그리기 전에 호출
	void EndFrame();      // 화면 교체 직전 호출

	// 그리기 호출 하나를 셈
	void AddDraw(GLenum mode, int64_t indexCount, int32_t instanceCount = 1)
	{
		m_drawCalls++;
		if (mode == GL_TRIANGLES) m_triangles += indexCount / 3 * instanceCount;
	}
	void AddLoadTime(const std::string& name, std::chrono::steady_clock::time_point start); // 여는 과정 시간 기록

	int32_t     m_drawCalls       = 0;   // 지금 프레임의 그리기 호출 수
	int64_t     m_triangles       = 0;   // 지금 프레임의 삼각형 수
	int32_t     m_lastDrawCalls   = 0;   // 직전 프레임 값
	int64_t     m_lastTriangles   = 0;   // 직전 프레임 값
	double      m_cpuMs           = 0.0; // BeginFrame부터 EndFrame까지 걸린 시간 (ms)
	double      m_gpuMs           = 0.0; // 가장 최근에 끝난 GPU 측정값 (ms)
	int64_t     m_tileMemoryBytes = 0;   // 지도·지형·건물 타일이 쓰는 GPU 메모리
	std::string m_extra;                 // 화면별 추가 정보
	std::vector<std::pair<std::string, double>> m_loadTimes; // 여는 과정 이름과 걸린 시간 (ms)

private:
	static constexpr int32_t kQueryCount = 4;    // GPU 결과가 몇 프레임 늦게 나오므로 돌려 쓰는 개수
	GLuint  m_queries[kQueryCount]   = {};       // GPU 시간 측정 객체
	bool    m_isPending[kQueryCount] = {};       // 결과를 기다리는 중인지
	int32_t m_frameIndex  = 0;                   // 지금까지 그린 프레임 수
	bool    m_hasGpuTimer = false;               // 그래픽 드라이버가 GPU 시간 측정을 지원하는지
	bool    m_isQueryOpen = false;               // 이번 프레임의 GPU 측정을 시작했는지
	std::chrono::steady_clock::time_point m_cpuStart; // 이번 프레임을 시작한 시각
};
