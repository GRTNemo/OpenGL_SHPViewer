#pragma once
#include <string>
#include <utility>
#include <vector>
#include "World/BuildingStyles.h"
#include "World/TileFormat.h"

namespace World
{
	// 고른 건물의 속성을 원본 DBF에서 그 레코드만 읽는다. 원본이 없으면 빈 목록
	class BuildingAttributes
	{
	public:
		void Initialize(const std::string& utf8TileFile, const std::wstring& shpFolder); // shpFolder가 없으면 위쪽 폴더에서 찾음
		std::vector<std::pair<std::wstring, std::wstring>> Read(const BuildingRecord& record) const; // (열 이름, 값) 목록
		std::vector<BuildingFacts> ReadFacts(const std::vector<BuildingRecord>& records) const; // 색칠에 쓸 속성만 한꺼번에. 여러 스레드가 함께 불러도 됨
		bool HasSource() const { return !m_folder.empty(); }
		const std::wstring& GetFolder() const { return m_folder; }
	private:
		std::wstring GetDbfPath(uint32_t sourceId) const; // 없으면 빈 글자
		std::wstring m_folder;               // 원본 SHP 폴더
		std::vector<std::wstring> m_sources; // sourceId -> 폴더 기준 상대 경로
		std::vector<uint32_t> m_records;     // 변환할 때의 레코드 수. 지금 파일이 더 적으면 건물이 지워져 번호가 밀린 것
	};
}
