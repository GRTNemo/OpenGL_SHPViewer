#pragma once
#include <string>
#include <filesystem>

// 실행 설정 (Resource/config.ini, git에 올리지 않음). 형식은 Resource/config.sample.ini 참고
class AppConfig
{
public:
	static bool FindResourceRoot();                      // Resource 폴더가 있는 위치를 찾아 작업 폴더로 지정
	static std::wstring Get(const std::string& name, const std::wstring& defaultValue = L""); // 설정값 읽기
	static std::wstring GetVWorldKey() { return Get("VWorldKey"); }                           // 브이월드 인증키
};
