#include <pch.h>
#include "PerfStats.h"
#include <cstring>

#ifndef GL_TIME_ELAPSED_EXT
#define GL_TIME_ELAPSED_EXT 0x88BF
#endif
typedef void (GL_APIENTRY* GetQueryObjectui64v)(GLuint id, GLenum name, GLuint64* value);
static GetQueryObjectui64v s_getQueryResult = nullptr;

void PerfStats::InitGpuTimer()
{
	const char* extensions = reinterpret_cast<const char*>(glGetString(GL_EXTENSIONS));
	if (!extensions || !strstr(extensions, "GL_EXT_disjoint_timer_query")) return;
	s_getQueryResult = reinterpret_cast<GetQueryObjectui64v>(eglGetProcAddress("glGetQueryObjectui64vEXT"));
	if (!s_getQueryResult) return;
	glGenQueries(kQueryCount, m_queries);
	m_hasGpuTimer = true;
}

void PerfStats::BeginFrame()
{
	m_drawCalls = 0;
	m_triangles = 0;
	m_cpuStart = std::chrono::steady_clock::now();
	if (!m_hasGpuTimer) return;

	// 끝난 측정 결과를 기다리지 않고 확인
	for (int32_t i = 0; i < kQueryCount; i++) {
		if (!m_isPending[i]) continue;
		GLuint isReady = 0;
		glGetQueryObjectuiv(m_queries[i], GL_QUERY_RESULT_AVAILABLE, &isReady);
		if (!isReady) continue;
		GLuint64 nanoseconds = 0;
		s_getQueryResult(m_queries[i], GL_QUERY_RESULT, &nanoseconds);
		m_gpuMs = nanoseconds / 1.0e6;
		m_isPending[i] = false;
	}

	int32_t slot = m_frameIndex % kQueryCount;
	if (!m_isPending[slot]) {
		glBeginQuery(GL_TIME_ELAPSED_EXT, m_queries[slot]);
		m_isQueryOpen = true;
	}
}

void PerfStats::EndFrame()
{
	if (m_isQueryOpen) {
		glEndQuery(GL_TIME_ELAPSED_EXT);
		m_isPending[m_frameIndex % kQueryCount] = true;
		m_isQueryOpen = false;
	}
	m_frameIndex++;
	m_cpuMs = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - m_cpuStart).count();
	m_lastDrawCalls = m_drawCalls;
	m_lastTriangles = m_triangles;
}

void PerfStats::AddLoadTime(const std::string& name, std::chrono::steady_clock::time_point start)
{
	m_loadTimes.push_back({ name, std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count() });
}
