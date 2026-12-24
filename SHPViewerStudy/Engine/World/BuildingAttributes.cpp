#include <pch.h>
#include "World/BuildingAttributes.h"
#include <sqlite3.h>
#include <filesystem>
#include <fstream>

namespace World
{
	static std::wstring ToWide(const std::string& text, UINT codePage)
	{
		int length = MultiByteToWideChar(codePage, 0, text.c_str(), static_cast<int>(text.size()), nullptr, 0);
		std::wstring wide(length, L'\0');
		MultiByteToWideChar(codePage, 0, text.c_str(), static_cast<int>(text.size()), wide.data(), length);
		return wide;
	}

	void BuildingAttributes::Initialize(const std::string& utf8TileFile, const std::wstring& shpFolder)
	{
		std::error_code error;
		if (!shpFolder.empty() && std::filesystem::exists(shpFolder, error)) { // 끝의 \는 떼어 냄. 변환기에 넘길 때 따옴표를 망가뜨림
			m_folder = std::filesystem::absolute(shpFolder, error).wstring();
			while (m_folder.size() > 3 && (m_folder.back() == L'\\' || m_folder.back() == L'/')) m_folder.pop_back();
		}
		else { // 설정이 없으면 위쪽 폴더에서 "SHP 파일/shp"를 찾음
			for (std::filesystem::path dir = std::filesystem::current_path(error); ; dir = dir.parent_path()) {
				if (std::filesystem::exists(dir / L"SHP 파일" / L"shp", error)) { m_folder = (dir / L"SHP 파일" / L"shp").wstring(); break; }
				if (dir == dir.parent_path()) break;
			}
		}
		sqlite3* db = nullptr; sqlite3_stmt* select = nullptr;
		if (sqlite3_open_v2(utf8TileFile.c_str(), &db, SQLITE_OPEN_READONLY, nullptr) == SQLITE_OK && sqlite3_busy_timeout(db, 5000) == SQLITE_OK && sqlite3_prepare_v2(db, "SELECT id, path FROM source WHERE id < 100", -1, &select, nullptr) == SQLITE_OK) {
			while (sqlite3_step(select) == SQLITE_ROW) {
				size_t id = static_cast<size_t>(sqlite3_column_int(select, 0));
				if (m_sources.size() <= id) m_sources.resize(id + 1);
				m_sources[id] = ToWide(reinterpret_cast<const char*>(sqlite3_column_text(select, 1)), CP_UTF8);
			}
		}
		sqlite3_finalize(select); sqlite3_close(db);
	}

	std::vector<std::pair<std::wstring, std::wstring>> BuildingAttributes::Read(const BuildingRecord& record) const
	{
		std::vector<std::pair<std::wstring, std::wstring>> result;
		if (m_folder.empty() || record.sourceId >= m_sources.size() || m_sources[record.sourceId].empty()) return result;
		std::filesystem::path path = std::filesystem::path(m_folder) / m_sources[record.sourceId];
		path.replace_extension(L".dbf");
		std::ifstream file(path, std::ios::binary);
		uint8_t header[32];
		if (!file.read(reinterpret_cast<char*>(header), 32)) return result;
		const uint32_t count = header[4] | (header[5] << 8) | (header[6] << 16) | (static_cast<uint32_t>(header[7]) << 24);
		const uint32_t headerSize = header[8] | (header[9] << 8), recordSize = header[10] | (header[11] << 8);
		if (record.recordId >= count || headerSize < 33) return result;

		UINT codePage = 949; // .cpg에 UTF-8이라고 적혀 있을 때만 UTF-8
		std::ifstream cpg(std::filesystem::path(path).replace_extension(L".cpg"));
		std::string name;
		if (cpg >> name && (name.find("UTF") != std::string::npos || name.find("utf") != std::string::npos || name == "65001")) codePage = CP_UTF8;

		std::vector<char> fields(headerSize - 32), row(recordSize);
		file.read(fields.data(), fields.size());
		file.seekg(static_cast<std::streamoff>(headerSize) + static_cast<std::streamoff>(record.recordId) * recordSize);
		if (!file.read(row.data(), row.size())) return result;
		size_t offset = 1;
		for (size_t i = 0; i + 32 <= fields.size() && fields[i] != 0x0D; i += 32) {
			size_t width = static_cast<uint8_t>(fields[i + 16]);
			if (offset + width > row.size()) break;
			std::string field(fields.data() + i, strnlen(fields.data() + i, 11)), value(row.data() + offset, width);
			offset += width;
			value.resize(strnlen(value.data(), value.size()));
			size_t begin = value.find_first_not_of(' ');
			if (begin == std::string::npos) continue; // 빈 값은 보여 주지 않음
			result.push_back({ ToWide(field, codePage), ToWide(value.substr(begin, value.find_last_not_of(' ') - begin + 1), codePage) });
		}
		return result;
	}
}
