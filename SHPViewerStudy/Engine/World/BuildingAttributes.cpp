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
		if (sqlite3_open_v2(utf8TileFile.c_str(), &db, SQLITE_OPEN_READONLY, nullptr) == SQLITE_OK && sqlite3_busy_timeout(db, 5000) == SQLITE_OK && sqlite3_prepare_v2(db, "SELECT id, path, records FROM source WHERE id < 100", -1, &select, nullptr) == SQLITE_OK) {
			while (sqlite3_step(select) == SQLITE_ROW) {
				size_t id = static_cast<size_t>(sqlite3_column_int(select, 0));
				if (m_sources.size() <= id) { m_sources.resize(id + 1); m_records.resize(id + 1); }
				m_records[id] = static_cast<uint32_t>(sqlite3_column_int64(select, 2));
				m_sources[id] = ToWide(reinterpret_cast<const char*>(sqlite3_column_text(select, 1)), CP_UTF8);
			}
		}
		sqlite3_finalize(select); sqlite3_close(db);
	}

	std::wstring BuildingAttributes::GetDbfPath(uint32_t sourceId) const
	{
		if (m_folder.empty() || sourceId >= m_sources.size() || m_sources[sourceId].empty()) return L"";
		return (std::filesystem::path(m_folder) / m_sources[sourceId]).replace_extension(L".dbf").wstring();
	}

	std::vector<BuildingFacts> BuildingAttributes::ReadFacts(const std::vector<BuildingRecord>& records) const
	{
		std::vector<BuildingFacts> facts(records.size());
		std::vector<uint32_t> order(records.size());
		for (uint32_t i = 0; i < order.size(); i++) order[i] = i;
		std::sort(order.begin(), order.end(), [&](uint32_t a, uint32_t b) { return BuildingStyles::GetBuildingId(records[a]) < BuildingStyles::GetBuildingId(records[b]); }); // 파일에 적힌 순서로 읽음
		constexpr uint32_t kBlock = 256 << 10; // 가까이 있는 레코드는 한 번에 읽을 크기
		std::vector<char> block;
		for (size_t begin = 0; begin < order.size(); ) {
			const uint32_t source = records[order[begin]].sourceId;
			size_t end = begin;
			while (end < order.size() && records[order[end]].sourceId == source) end++;
			const std::wstring path = GetDbfPath(source);
			std::ifstream file(path, std::ios::binary); // 편집 화면에서 저장할 수 있도록 타일 하나를 읽는 동안만 엶
			for (int32_t i = 0; i < 5 && !path.empty() && !file; i++) { Sleep(200); file.clear(); file.open(path, std::ios::binary); } // 마침 저장하는 중이면 잠시 기다림
			uint8_t header[32];
			if (path.empty() || !file.read(reinterpret_cast<char*>(header), 32)) { begin = end; continue; }
			const uint32_t count = header[4] | (header[5] << 8) | (header[6] << 16) | (static_cast<uint32_t>(header[7]) << 24);
			const uint32_t headerSize = header[8] | (header[9] << 8), recordSize = header[10] | (header[11] << 8);
			if (headerSize < 33 || recordSize < 2 || count < m_records[source]) { // 건물이 지워진 파일은 번호가 밀려 다른 건물의 속성이 나오므로 쓰지 않음
				 begin = end; continue; }
			std::vector<char> fields(headerSize - 32);
			file.read(fields.data(), fields.size());
			struct Column { const char* name; uint32_t offset = 0, width = 0; } columns[] = { { "USEAPR_DAY" }, { "GRND_FLR" }, { "STRCT_CD" }, { "TOTALAREA" } };
			for (uint32_t i = 0, offset = 1; i + 32 <= fields.size() && fields[i] != 0x0D; i += 32) {
				const uint32_t width = static_cast<uint8_t>(fields[i + 16]);
				if (offset + width > recordSize) break;
				for (Column& column : columns) if (strncmp(fields.data() + i, column.name, 11) == 0) { column.offset = offset; column.width = width; }
				offset += width;
			}
			while (begin < end) {
				const uint32_t first = records[order[begin]].recordId;
				size_t stop = begin; // 이번에 함께 읽을 레코드
				while (stop < end && static_cast<uint64_t>(records[order[stop]].recordId - first + 1) * recordSize <= kBlock) stop++;
				stop = (std::max)(stop, begin + 1);
				while (stop > begin && records[order[stop - 1]].recordId >= count) stop--; // 원본이 바뀌어 없어진 레코드
				if (stop == begin) break;
				block.resize(static_cast<size_t>(records[order[stop - 1]].recordId - first + 1) * recordSize);
				file.clear();
				file.seekg(static_cast<std::streamoff>(headerSize) + static_cast<std::streamoff>(first) * recordSize);
				if (!file.read(block.data(), block.size())) break;
				for (; begin < stop; begin++) {
					const char* row = block.data() + static_cast<size_t>(records[order[begin]].recordId - first) * recordSize;
					auto number = [&](const Column& column, size_t length) { return column.width ? std::strtod(std::string(row + column.offset, (std::min<size_t>)(column.width, length)).c_str(), nullptr) : 0.0; }; // 비었거나 ***이면 0
					BuildingFacts& fact = facts[order[begin]];
					const double year = number(columns[0], 4);
					fact.year      = year >= 1800.0 && year <= 2100.0 ? static_cast<uint16_t>(year) : 0;
					fact.floors    = static_cast<uint16_t>(std::clamp(number(columns[1], 32), 0.0, 1000.0));
					fact.structure = static_cast<uint8_t>(std::clamp(number(columns[2], 2), 0.0, 99.0));
					fact.totalArea = static_cast<float>(number(columns[3], 32));
				}
			}
			begin = end;
		}
		return facts;
	}

	std::vector<std::pair<std::wstring, std::wstring>> BuildingAttributes::Read(const BuildingRecord& record) const
	{
		std::vector<std::pair<std::wstring, std::wstring>> result;
		const std::filesystem::path path = GetDbfPath(record.sourceId);
		if (path.empty()) return result;
		std::ifstream file(path, std::ios::binary);
		uint8_t header[32];
		if (!file.read(reinterpret_cast<char*>(header), 32)) return result;
		const uint32_t count = header[4] | (header[5] << 8) | (header[6] << 16) | (static_cast<uint32_t>(header[7]) << 24);
		const uint32_t headerSize = header[8] | (header[9] << 8), recordSize = header[10] | (header[11] << 8);
		if (count < m_records[record.sourceId]) return { { L"속성", L"원본에서 건물이 지워져 번호가 달라졌습니다. 전체를 다시 변환하세요." } };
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
