#pragma once
#include <string>
#include <utility>
#include <vector>
#include "World/TileFormat.h"

namespace World
{
	// 고른 건물의 속성을 원본 DBF에서 그 레코드만 읽는다. 원본이 없으면 빈 목록
	class BuildingAttributes
	{
	public:
		void Initialize(const std::string& utf8TileFile, const std::wstring& shpFolder);
		std::vector<std::pair<std::wstring, std::wstring>> Read(const BuildingRecord& record) const;
		bool HasSource() const { return !m_folder.empty(); }
		const std::wstring& Folder() const { return m_folder; }
	private:
		std::wstring m_folder;                 // 원본 SHP 폴더
		std::vector<std::wstring> m_sources;   // sourceId -> 폴더 기준 상대 경로
	};
}
