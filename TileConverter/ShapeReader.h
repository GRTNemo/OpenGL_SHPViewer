#pragma once
#include <windows.h>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <string>
#include <vector>

// 파일을 메모리에 올리지 않고 주소로 접근 (2GB가 넘는 SHP도 처리). 읽기 전용이라 원본은 바뀌지 않는다
class MappedFile
{
public:
	explicit MappedFile(const std::filesystem::path& path)
	{
		m_file = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
		if (m_file == INVALID_HANDLE_VALUE) return;
		LARGE_INTEGER size;
		GetFileSizeEx(m_file, &size);
		m_size = static_cast<uint64_t>(size.QuadPart);
		if (m_size == 0) return;
		m_mapping = CreateFileMappingW(m_file, nullptr, PAGE_READONLY, 0, 0, nullptr);
		if (m_mapping) m_data = static_cast<const uint8_t*>(MapViewOfFile(m_mapping, FILE_MAP_READ, 0, 0, 0));
	}
	~MappedFile()
	{
		if (m_data) UnmapViewOfFile(m_data);
		if (m_mapping) CloseHandle(m_mapping);
		if (m_file != INVALID_HANDLE_VALUE) CloseHandle(m_file);
	}
	MappedFile(const MappedFile&) = delete;
	MappedFile& operator=(const MappedFile&) = delete;
	const uint8_t* Data() const { return m_data; }
	uint64_t       Size() const { return m_size; }

private:
	HANDLE m_file = INVALID_HANDLE_VALUE, m_mapping = nullptr;
	const uint8_t* m_data = nullptr;
	uint64_t m_size = 0;
};

struct ShapeView // SHP 레코드 하나 (선·면)
{
	double  box[4];           // minX, minY, maxX, maxY
	int32_t partCount = 0, pointCount = 0;
	const uint8_t* parts = nullptr;
	const uint8_t* points = nullptr;
	int32_t GetPartStart(int32_t part) const { int32_t value; memcpy(&value, parts + part * 4, 4); return value; }
	int32_t GetPartEnd(int32_t part) const { return part + 1 < partCount ? GetPartStart(part + 1) : pointCount; }
	void    Point(int32_t index, double& x, double& y) const { memcpy(&x, points + static_cast<size_t>(index) * 16, 8); memcpy(&y, points + static_cast<size_t>(index) * 16 + 8, 8); }
};

// SHP + SHX + DBF 한 묶음
class ShapeFile
{
public:
	explicit ShapeFile(const std::filesystem::path& shpPath)
		: path(shpPath), m_shp(shpPath), m_shx(std::filesystem::path(shpPath).replace_extension(L".shx")), m_dbf(std::filesystem::path(shpPath).replace_extension(L".dbf"))
	{
		if (m_shp.Size() < 100 || m_shx.Size() < 100 || m_dbf.Size() < 33) return;
		memcpy(box, m_shp.Data() + 36, 32);
		m_count = static_cast<uint32_t>((m_shx.Size() - 100) / 8);
		uint32_t dbfCount; uint16_t headerLength, recordLength;
		memcpy(&dbfCount, m_dbf.Data() + 4, 4); memcpy(&headerLength, m_dbf.Data() + 8, 2); memcpy(&recordLength, m_dbf.Data() + 10, 2);
		m_dbfHeader = headerLength; m_dbfRecord = recordLength;
		if (dbfCount != m_count || m_dbf.Size() < static_cast<uint64_t>(headerLength) + static_cast<uint64_t>(dbfCount) * recordLength) return;
		uint32_t offset = 1;
		for (uint32_t at = 32; at + 32 <= headerLength && m_dbf.Data()[at] != 0x0D; at += 32) {
			char name[12] = {}; memcpy(name, m_dbf.Data() + at, 11);
			m_fields.push_back({ name, offset, m_dbf.Data()[at + 16] });
			offset += m_dbf.Data()[at + 16];
		}
		isValid = true;
	}

	uint32_t Count() const { return m_count; }

	bool Read(uint32_t index, ShapeView& view) const
	{
		const uint8_t* entry = m_shx.Data() + 100 + static_cast<uint64_t>(index) * 8;
		uint64_t offset = static_cast<uint64_t>(ReadBig(entry)) * 2 + 8, length = static_cast<uint64_t>(ReadBig(entry + 4)) * 2; // 부호 없는 값으로 읽어 4GB까지 처리
		if (offset + length > m_shp.Size() || length < 44) return false;
		const uint8_t* data = m_shp.Data() + offset;
		int32_t type; memcpy(&type, data, 4);
		if (type != 3 && type != 5) return false;
		memcpy(view.box, data + 4, 32); memcpy(&view.partCount, data + 36, 4); memcpy(&view.pointCount, data + 40, 4);
		if (view.partCount <= 0 || view.pointCount <= 0 || 44 + static_cast<uint64_t>(view.partCount) * 4 + static_cast<uint64_t>(view.pointCount) * 16 > length) return false;
		view.parts  = data + 44;
		view.points = data + 44 + static_cast<size_t>(view.partCount) * 4;
		return true;
	}

	int32_t Field(const char* name) const { for (size_t i = 0; i < m_fields.size(); i++) if (m_fields[i].name == name) return static_cast<int32_t>(i); return -1; }
	std::string Text(uint32_t record, int32_t field) const
	{
		if (field < 0) return "";
		const char* data = reinterpret_cast<const char*>(m_dbf.Data() + m_dbfHeader + static_cast<uint64_t>(record) * m_dbfRecord + m_fields[field].offset);
		size_t begin = 0, end = m_fields[field].length;
		while (begin < end && (data[begin] == ' ' || data[begin] == 0)) begin++;
		while (end > begin && (data[end - 1] == ' ' || data[end - 1] == 0)) end--;
		return std::string(data + begin, end - begin);
	}
	double Number(uint32_t record, int32_t field, double defaultValue = 0.0) const // '****'처럼 숫자가 아니면 기본값
	{
		std::string text = Text(record, field);
		char* end = nullptr;
		double value = strtod(text.c_str(), &end);
		return text.empty() || *end != 0 ? defaultValue : value;
	}

	std::filesystem::path path;
	double box[4] = {};
	bool   isValid = false;

private:
	static uint32_t ReadBig(const uint8_t* p) { return (static_cast<uint32_t>(p[0]) << 24) | (p[1] << 16) | (p[2] << 8) | p[3]; }
	struct FieldInfo { std::string name; uint32_t offset, length; };
	MappedFile m_shp, m_shx, m_dbf;
	uint32_t m_count = 0;
	uint64_t m_dbfHeader = 0, m_dbfRecord = 0;
	std::vector<FieldInfo> m_fields;
};
