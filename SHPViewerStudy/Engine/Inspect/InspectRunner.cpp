#include <pch.h>
#include "InspectRunner.h"
#include "PerfStats.h"
#include <atlimage.h>
#include <fstream>
#include <sstream>
#include <algorithm>

// 명령줄에서 flag 뒤의 값 찾기. 따옴표로 묶은 값은 닫는 따옴표까지, 없으면 빈 글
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

// 명령 파일을 읽어 검사 준비
bool InspectRunner::Start(const std::wstring& commandLine, Hooks hooks)
{
	std::wstring scriptPath = FindFlagValue(commandLine, L"/inspect=");
	if (scriptPath.empty()) return false;

	// 저장 폴더
	std::wstring outPath = FindFlagValue(commandLine, L"/out=");
	m_outDir = outPath.empty() ? std::filesystem::path(L"inspect_out") : std::filesystem::path(outPath);
	std::error_code error;
	std::filesystem::create_directories(m_outDir, error);

	// 명령을 단어로 나눠 보관. #으로 시작하는 줄은 설명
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

	// 프로그램을 여는 데 걸린 시간
	for (const auto& [name, milliseconds] : PerfStats::Get().m_loadTimes) {
		char text[256];
		sprintf_s(text, "load\t%s\t%.1f ms\n", name.c_str(), milliseconds);
		m_report += text;
	}
	return true;
}

// 명령 하나 실행. cam과 shot은 화면이 준비되기를 기다리게 함
void InspectRunner::RunCommand(const std::vector<std::string>& words)
{
	if (words[0] == "cam" && words.size() >= 7) {
		m_pose = { words[1], std::stod(words[2]), std::stod(words[3]), std::stod(words[4]), std::stod(words[5]), std::stod(words[6]),
			words.size() > 7 ? std::stod(words[7]) : 20.0 };
		m_hooks.setCamera(m_pose);
	}
	else if (words[0] == "shot" && words.size() >= 2) { // 카메라를 그대로 두고 저장
		m_pose.name        = words[1];
		m_pose.waitSeconds = words.size() > 2 ? std::stod(words[2]) : 20.0;
	}
	else {
		m_hooks.command(words[0], std::vector<std::string>(words.begin() + 1, words.end()));
		return;
	}
	m_poseStart = std::chrono::steady_clock::now();
	m_isWaiting = true;
	m_idleTicks = 0;
}

// 명령을 하나 실행하거나, 화면이 준비되기를 기다려 측정하고 저장
void InspectRunner::Tick()
{
	if (!m_isActive) return;

	// 다음 명령 실행
	if (!m_isWaiting) {
		if (m_commandIndex >= m_commands.size()) {
			m_isActive = false;
			WriteReport();
			m_hooks.finish();
			return;
		}
		const std::vector<std::string>& words = m_commands[m_commandIndex++];
		try { RunCommand(words); }
		catch (const std::exception&) { // 숫자 자리에 다른 글이 있으면 적어 두고 다음 명령으로
			m_report += "읽을 수 없는 명령:";
			for (const std::string& word : words) m_report += " " + word;
			m_report += "\n";
		}
		return;
	}

	// 읽기가 끝난 상태가 잠시 유지되거나 대기 시간이 지나면 측정
	double waitedSeconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - m_poseStart).count();
	m_idleTicks = m_hooks.isIdle() ? m_idleTicks + 1 : 0;
	if (m_idleTicks < 15 && waitedSeconds < m_pose.waitSeconds) return;

	// 40프레임을 그려 걸린 시간 재기 (ms)
	std::vector<double> cpuTimes, gpuTimes, frameTimes;
	for (int32_t i = 0; i < 40; i++) {
		auto start = std::chrono::steady_clock::now();
		m_hooks.render();
		glFinish();
		frameTimes.push_back(std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count());
		cpuTimes.push_back(PerfStats::Get().m_cpuMs);
		gpuTimes.push_back(PerfStats::Get().m_gpuMs);
	}

	// 튀는 값에 흔들리지 않게 가운데 값을 적음
	auto getMedian = [](std::vector<double>& values) {
		std::sort(values.begin(), values.end());
		return values[values.size() / 2];
	};
	const PerfStats& stats = PerfStats::Get();
	char text[1024];
	sprintf_s(text, "cam\t%s\tready %.2f s%s\tframe %.2f ms\tcpu %.2f ms\tgpu %.2f ms\tdraw %d\ttri %lld\ttileMem %.1f MB\t%s\n",
		m_pose.name.c_str(), waitedSeconds, m_idleTicks < 15 ? "(timeout)" : "",
		getMedian(frameTimes), getMedian(cpuTimes), getMedian(gpuTimes), stats.m_lastDrawCalls, static_cast<long long>(stats.m_lastTriangles),
		stats.m_tileMemoryBytes / 1048576.0, stats.m_extra.substr(0, 400).c_str());
	m_report += text;

	// 한 번 더 그려 화면 저장
	m_isCaptureRequested = true;
	m_hooks.render();
	m_isWaiting = false;
}

// 요청이 있으면 지금 화면을 PNG로 저장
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

// RGBA 화소를 위아래를 뒤집어 24비트 PNG로 저장
bool InspectRunner::SavePng(const std::filesystem::path& path, int width, int height, const std::vector<unsigned char>& rgba)
{
	CImage image;
	if (!image.Create(width, height, 24)) return false;
	for (int y = 0; y < height; y++) {
		unsigned char* target = static_cast<unsigned char*>(image.GetPixelAddress(0, height - 1 - y));
		const unsigned char* source = rgba.data() + static_cast<size_t>(y) * width * 4;
		for (int x = 0; x < width; x++) { // RGBA를 BGR로
			target[x * 3]     = source[x * 4 + 2];
			target[x * 3 + 1] = source[x * 4 + 1];
			target[x * 3 + 2] = source[x * 4];
		}
	}
	return SUCCEEDED(image.Save(path.c_str(), Gdiplus::ImageFormatPNG));
}

// 모은 측정값을 report.txt로 저장
void InspectRunner::WriteReport()
{
	std::ofstream file(m_outDir / "report.txt", std::ios::binary);
	file << m_report;
}
