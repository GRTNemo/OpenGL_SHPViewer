#include <pch.h>
#include "AppConfig.h"
#include <fstream>
#include <unordered_map>

// 작업 폴더에 Resource가 없으면 실행 파일 위치부터 위로 올라가며 찾는다
bool AppConfig::FindResourceRoot()
{
	namespace fs = std::filesystem;
	std::error_code error;
	if (fs::exists(fs::current_path(error) / "Resource" / "Shader", error)) return true;

	// 실행 파일 위치부터 위로 찾기
	wchar_t exePath[MAX_PATH] = {};
	GetModuleFileNameW(nullptr, exePath, MAX_PATH);
	for (fs::path dir = fs::path(exePath).parent_path(); !dir.empty(); dir = dir.parent_path()) {
		for (const fs::path& candidate : { dir, dir / "SHPViewerStudy" }) {
			if (!fs::exists(candidate / "Resource" / "Shader", error)) continue;
			fs::current_path(candidate, error);
			return !error;
		}
		if (dir == dir.parent_path()) break;
	}
	return false;
}

// 설정값 읽기. 파일은 처음 부를 때 한 번만 읽고, 값이 없거나 비어 있으면 defaultValue
std::wstring AppConfig::Get(const std::string& name, const std::wstring& defaultValue)
{
	// "이름=값" 줄을 모두 읽음. #이나 ;으로 시작하는 줄은 설명
	static const std::unordered_map<std::string, std::string> values = [] {
		std::unordered_map<std::string, std::string> result;
		std::ifstream file(std::filesystem::path("Resource") / "config.ini");
		std::string line;
		while (std::getline(file, line)) {
			if (line.size() >= 3 && line.compare(0, 3, "\xEF\xBB\xBF") == 0) line.erase(0, 3); // UTF-8 BOM
			if (line.empty() || line[0] == '#' || line[0] == ';') continue;
			size_t equalPos = line.find('=');
			if (equalPos == std::string::npos) continue;
			auto trimBlank = [](std::string text) { // 앞뒤 빈칸 지우기
				size_t begin = text.find_first_not_of(" \t\r");
				if (begin == std::string::npos) return std::string();
				return text.substr(begin, text.find_last_not_of(" \t\r") - begin + 1);
			};
			result[trimBlank(line.substr(0, equalPos))] = trimBlank(line.substr(equalPos + 1));
		}
		return result;
	}();

	auto found = values.find(name);
	if (found == values.end() || found->second.empty()) return defaultValue;

	// UTF-8을 유니코드로
	int length = MultiByteToWideChar(CP_UTF8, 0, found->second.c_str(), -1, nullptr, 0);
	std::wstring wideText(length, L'\0');
	MultiByteToWideChar(CP_UTF8, 0, found->second.c_str(), -1, wideText.data(), length);
	wideText.resize(length - 1); // 끝의 널 문자 제외
	return wideText;
}
