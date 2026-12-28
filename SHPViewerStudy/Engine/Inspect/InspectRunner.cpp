#include <pch.h>
#include "InspectRunner.h"
#include "PerfStats.h"
#include <atlimage.h>
#include <fstream>
#include <sstream>
#include <algorithm>

static std::wstring FindFlagValue(const std::wstring& commandLine, const std::wstring& flag)
{
	size_t begin = commandLine.find(flag);
	if (begin == std::wstring::npos) return L"";
	bool isQuoted = begin > 0 && commandLine[begin - 1] == L'"';
	begin += flag.size();
	if (begin < commandLine.size() && commandLine[begin] == L'"') { begin++; isQuoted = true; }
	size_t end = commandLine.find(isQuoted ? L'"' : L' ', begin);
	return commandLine.substr(begin, end == std::wstring::npos ? std::wstring::npos : end - begin);
}

bool InspectRunner::Start(const std::wstring& commandLine, Hooks hooks)
{
	std::wstring scriptPath = FindFlagValue(commandLine, L"/inspect=");
	if (scriptPath.empty()) return false;
	std::wstring outPath = FindFlagValue(commandLine, L"/out=");
	m_outDir = outPath.empty() ? std::filesystem::path(L"inspect_out") : std::filesystem::path(outPath);
	std::error_code error;
	std::filesystem::create_directories(m_outDir, error);

	std::ifstream file{ std::filesystem::path(scriptPath) };
	std::string line;
	while (std::getline(file, line)) {
		std::istringstream stream(line);
		std::vector<std::string> words;
		for (std::string word; stream >> word; ) words.push_back(word);
		if (!words.empty() && words[0][0] != '#') m_commands.push_back(words);
	}
	m_hooks = std::move(hooks);
	m_isActive = true;

	for (const auto& [name, milliseconds] : PerfStats::Get().m_loadTimes) {
		char text[256]; sprintf_s(text, "load\t%s\t%.1f ms\n", name.c_str(), milliseconds);
		m_report += text;
	}
	return true;
}

void InspectRunner::Tick()
{
	if (!m_isActive) return;

	if (!m_isWaiting) {
		if (m_commandIndex >= m_commands.size()) {
			m_isActive = false;
			WriteReport();
			m_hooks.finish();
			return;
		}
		const std::vector<std::string>& words = m_commands[m_commandIndex++];
		if (words[0] == "cam" && words.size() >= 7) {
			m_pose = { words[1], std::stod(words[2]), std::stod(words[3]), std::stod(words[4]), std::stod(words[5]), std::stod(words[6]), words.size() > 7 ? std::stod(words[7]) : 20.0 };
			m_hooks.setCamera(m_pose);
			m_poseStart = std::chrono::steady_clock::now();
			m_isWaiting = true;
			m_idleTicks = 0;
		}
		else if (words[0] == "shot" && words.size() >= 2) { // 카메라를 그대로 두고 저장
			m_pose.name = words[1];
			m_pose.waitSeconds = words.size() > 2 ? std::stod(words[2]) : 20.0;
			m_poseStart = std::chrono::steady_clock::now();
			m_isWaiting = true;
			m_idleTicks = 0;
		}
		else m_hooks.command(words[0], std::vector<std::string>(words.begin() + 1, words.end()));
		return;
	}

	// 읽기가 끝난 상태가 잠시 유지되거나 대기 시간이 지나면 측정
	double waited = std::chrono::duration<double>(std::chrono::steady_clock::now() - m_poseStart).count();
	m_idleTicks = m_hooks.isIdle() ? m_idleTicks + 1 : 0;
	if (m_idleTicks < 15 && waited < m_pose.waitSeconds) return;

	std::vector<double> cpuTimes, gpuTimes, frameTimes;
	for (int32_t i = 0; i < 40; i++) {
		auto start = std::chrono::steady_clock::now();
		m_hooks.render();
		glFinish();
		frameTimes.push_back(std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count());
		cpuTimes.push_back(PerfStats::Get().m_cpuMs);
		gpuTimes.push_back(PerfStats::Get().m_gpuMs);
	}
	auto median = [](std::vector<double>& values) { std::sort(values.begin(), values.end()); return values[values.size() / 2]; };
	const PerfStats& stats = PerfStats::Get();
	char text[1024];
	sprintf_s(text, "cam\t%s\tready %.2f s%s\tframe %.2f ms\tcpu %.2f ms\tgpu %.2f ms\tdraw %d\ttri %lld\ttileMem %.1f MB\t%s\n", m_pose.name.c_str(), waited, m_idleTicks < 15 ? "(timeout)" : "",
		median(frameTimes), median(cpuTimes), median(gpuTimes), stats.m_lastDrawCalls, static_cast<long long>(stats.m_lastTriangles), stats.m_tileMemoryBytes / 1048576.0, stats.m_extra.substr(0, 400).c_str());
	m_report += text;

	m_isCaptureRequested = true;
	m_hooks.render();
	m_isWaiting = false;
}

void InspectRunner::CaptureIfNeeded()
{
	if (!m_isCaptureRequested) return;
	m_isCaptureRequested = false;
	GLint viewport[4];
	glGetIntegerv(GL_VIEWPORT, viewport);
	std::vector<unsigned char> pixels(static_cast<size_t>(viewport[2]) * viewport[3] * 4);
	glPixelStorei(GL_PACK_ALIGNMENT, 1);
	glReadPixels(viewport[0], viewport[1], viewport[2], viewport[3], GL_RGBA, GL_UNSIGNED_BYTE, pixels.data());
	if (!SavePng(m_outDir / (m_pose.name + ".png"), viewport[2], viewport[3], pixels)) m_report += "png save failed\n";
}

bool InspectRunner::SavePng(const std::filesystem::path& path, int width, int height, const std::vector<unsigned char>& rgba)
{
	CImage image;
	if (!image.Create(width, height, 24)) return false;
	for (int y = 0; y < height; y++) {
		unsigned char* target = static_cast<unsigned char*>(image.GetPixelAddress(0, height - 1 - y));
		const unsigned char* source = rgba.data() + static_cast<size_t>(y) * width * 4;
		for (int x = 0; x < width; x++) { target[x * 3] = source[x * 4 + 2]; target[x * 3 + 1] = source[x * 4 + 1]; target[x * 3 + 2] = source[x * 4]; }
	}
	return SUCCEEDED(image.Save(path.c_str(), Gdiplus::ImageFormatPNG));
}

void InspectRunner::WriteReport()
{
	std::ofstream file(m_outDir / "report.txt", std::ios::binary);
	file << m_report;
}
