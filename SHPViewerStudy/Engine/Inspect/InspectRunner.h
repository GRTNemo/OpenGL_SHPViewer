#pragma once
#include <string>
#include <vector>
#include <functional>
#include <filesystem>
#include <chrono>

// 검사 모드: 정해진 위치로 카메라를 옮겨 화면과 측정값을 파일로 저장한다.
//   shot 이름 [대기초]                           카메라를 그대로 두고 저장
// 실행: SHPViewer.exe /inspect=명령파일 /out=저장폴더
// 명령 파일 한 줄 = 명령 하나 (Tools/inspect/*.txt 참고)
//   set  이름 값                                  화면 설정 바꾸기
//   cam  이름 경도 위도 높이 방위각 숙임각 [대기초]  이동 후 저장 (숙임각 0=바로 아래, 90=수평)
class InspectRunner
{
public:
	struct Pose { std::string name; double longitude = 0, latitude = 0, height = 0, heading = 0, tilt = 0, waitSeconds = 20; };
	struct Hooks
	{
		std::function<void(const Pose&)> setCamera;
		std::function<bool()>            isIdle;        // 읽기·내려받기가 끝났는지
		std::function<void()>            render;        // 한 프레임 강제로 그리기
		std::function<void(const std::string&, const std::vector<std::string>&)> command; // set 등 화면별 명령
		std::function<void()>            finish;
	};

	bool Start(const std::wstring& commandLine, Hooks hooks); // 명령줄에 /inspect가 없으면 false
	const std::filesystem::path& GetOutFolder() const { return m_outDir; }
	bool IsActive() const { return m_isActive; }
	void Tick();             // 타이머마다 호출
	void CaptureIfNeeded();  // 화면 교체 직전 호출
	static bool HasFlag(const std::wstring& commandLine) { return commandLine.find(L"/inspect=") != std::wstring::npos; }
	static bool SavePng(const std::filesystem::path& path, int width, int height, const std::vector<unsigned char>& rgba); // 아래 줄부터 저장된 RGBA

private:
	void WriteReport();

	Hooks m_hooks;
	bool  m_isActive = false;
	std::vector<std::vector<std::string>> m_commands;
	size_t m_commandIndex = 0;
	bool   m_isWaiting = false, m_isCaptureRequested = false;
	int32_t m_idleTicks = 0;
	Pose   m_pose;
	std::chrono::steady_clock::time_point m_poseStart;
	std::filesystem::path m_outDir;
	std::string m_report;
};
