#pragma once
#include <string>
#include <vector>
#include <functional>
#include <filesystem>
#include <chrono>

// 검사 모드: 정해진 위치로 카메라를 옮겨 화면과 측정값을 파일로 저장한다.
// 실행: SHPViewer.exe /inspect=명령파일 /out=저장폴더
// 명령 파일 한 줄 = 명령 하나 (Tools/inspect/*.txt 참고)
//   set  이름 값                                  화면 설정 바꾸기
//   cam  이름 경도 위도 높이 방위각 숙임각 [대기초]  이동 후 저장 (숙임각 0=바로 아래, 90=수평)
//   shot 이름 [대기초]                           카메라를 그대로 두고 저장
class InspectRunner
{
public:
	// 카메라를 둘 위치와 저장할 이름
	struct Pose
	{
		std::string name;               // 저장할 파일 이름
		double      longitude   = 0;
		double      latitude    = 0;
		double      height      = 0;    // 높이 (m)
		double      heading     = 0;    // 방위각 (도)
		double      tilt        = 0;    // 숙임각 (도). 0=바로 아래, 90=수평
		double      waitSeconds = 20;   // 읽기가 끝나지 않아도 이 시간이 지나면 저장 (초)
	};
	struct Hooks
	{
		std::function<void(const Pose&)> setCamera;     // 카메라 옮기기
		std::function<bool()>            isIdle;        // 읽기·내려받기가 끝났는지
		std::function<void()>            render;        // 한 프레임 강제로 그리기
		std::function<void(const std::string&, const std::vector<std::string>&)> command; // set 등 화면별 명령
		std::function<void()>            finish;        // 명령을 모두 마쳤을 때
	};

	bool Start(const std::wstring& commandLine, Hooks hooks); // 명령줄에 /inspect가 없으면 false
	const std::filesystem::path& GetOutFolder() const { return m_outDir; }
	bool IsActive() const { return m_isActive; }
	void Tick();             // 타이머마다 호출
	void CaptureIfNeeded();  // 화면 교체 직전 호출
	static bool HasFlag(const std::wstring& commandLine) { return commandLine.find(L"/inspect=") != std::wstring::npos; }
	static bool SavePng(const std::filesystem::path& path, int width, int height, const std::vector<unsigned char>& rgba); // 아래 줄부터 저장된 RGBA

private:
	void RunCommand(const std::vector<std::string>& words); // 명령 하나 실행
	void WriteReport();

	Hooks   m_hooks;                                    // 화면이 연결한 동작
	bool    m_isActive = false;                         // 검사 모드로 실행 중인지
	std::vector<std::vector<std::string>> m_commands;   // 명령마다 띄어쓰기로 나눈 단어들
	size_t  m_commandIndex       = 0;                   // 다음에 실행할 명령
	bool    m_isWaiting          = false;               // 화면이 다 읽히기를 기다리는 중인지
	bool    m_isCaptureRequested = false;               // 다음 프레임을 파일로 저장할지
	int32_t m_idleTicks          = 0;                   // 읽기가 끝난 상태가 이어진 Tick 수
	Pose    m_pose;                                     // 지금 저장할 위치와 이름
	std::chrono::steady_clock::time_point m_poseStart;  // 기다리기 시작한 시각
	std::filesystem::path m_outDir;                     // 저장 폴더
	std::string m_report;                               // report.txt에 적을 내용
};
