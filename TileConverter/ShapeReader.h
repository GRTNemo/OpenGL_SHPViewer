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
	const uint8_t* GetData() const { return m_data; }
	uint64_t       GetSize() const { return m_size; }

private:
	HANDLE m_file         = INVALID_HANDLE_VALUE; // 파일 핸들
	HANDLE m_mapping      = nullptr;              // 파일 매핑 핸들
	const uint8_t* m_data = nullptr;              // 파일 첫 바이트의 주소. 열지 못했거나 빈 파일이면 nullptr
	uint64_t m_size       = 0;                    // 파일 크기 (바이트)
};

// SHP 레코드 하나 (선·면)
struct ShapeView
{
	double  box[4];         // minX, minY, maxX, maxY
	int32_t partCount  = 0; // 선이나 고리의 수
	int32_t pointCount = 0; // 모든 선과 고리의 점 수
	const uint8_t* parts  = nullptr; // 파일 안의 부분 시작 번호 배열 (int32)
	const uint8_t* points = nullptr; // 파일 안의 점 배열 (x, y double 쌍)

	// 부분의 첫 점 번호
	int32_t GetPartStart(int32_t part) const
	{
		int32_t value;
		memcpy(&value, parts + part * 4, 4);
		return value;
	}
	int32_t GetPartEnd(int32_t part) const { return part + 1 < partCount ? GetPartStart(part + 1) : pointCount; } // 부분의 마지막 점 다음 번호
	// 점의 원본 좌표를 x, y에 담음
	void GetPoint(int32_t index, double& x, double& y) const
	{
		memcpy(&x, points + static_cast<size_t>(index) * 16, 8);
		memcpy(&y, points + static_cast<size_t>(index) * 16 + 8, 8);
	}
};

// SHP + SHX + DBF 한 묶음
class ShapeFile
{
public:
	explicit ShapeFile(const std::filesystem::path& shpPath)
		: m_path(shpPath), m_shp(shpPath),
		  m_shx(std::filesystem::path(shpPath).replace_extension(L".shx")),
		  m_dbf(std::filesystem::path(shpPath).replace_extension(L".dbf"))
	{
		if (m_shp.GetSize() < 100 || m_shx.GetSize() < 100 || m_dbf.GetSize() < 33) return;
		memcpy(m_box, m_shp.GetData() + 36, 32);
		m_count = static_cast<uint32_t>((m_shx.GetSize() - 100) / 8);

		// DBF 머리글. 레코드 수가 SHX와 다르거나 파일이 잘렸으면 쓰지 않음
		uint32_t dbfCount;
		uint16_t headerLength;
		uint16_t recordLength;
		memcpy(&dbfCount,     m_dbf.GetData() + 4, 4);
		memcpy(&headerLength, m_dbf.GetData() + 8, 2);
		memcpy(&recordLength, m_dbf.GetData() + 10, 2);
		m_dbfHeader = headerLength;
		m_dbfRecord = recordLength;
		if (dbfCount != m_count || m_dbf.GetSize() < static_cast<uint64_t>(headerLength) + static_cast<uint64_t>(dbfCount) * recordLength) return;

		// 필드 목록. 레코드의 첫 바이트는 삭제 표시라 1부터 시작
		uint32_t offset = 1;
		for (uint32_t position = 32; position + 32 <= headerLength && m_dbf.GetData()[position] != 0x0D; position += 32) {
			if (offset + m_dbf.GetData()[position + 16] > recordLength) return; // 열 길이의 합이 레코드보다 긴 손상된 파일
			char name[12] = {};
			memcpy(name, m_dbf.GetData() + position, 11);
			m_fields.push_back({ name, offset, m_dbf.GetData()[position + 16] });
			offset += m_dbf.GetData()[position + 16];
		}
		m_isValid = true;
	}

	uint32_t GetCount() const { return m_count; }

	// 레코드의 도형을 읽음. 선·면이 아니거나 손상됐으면 false
	bool Read(uint32_t index, ShapeView& view) const
	{
		const uint8_t* entry = m_shx.GetData() + 100 + static_cast<uint64_t>(index) * 8;
		uint64_t offset = static_cast<uint64_t>(ReadBig(entry)) * 2 + 8; // 부호 없는 값으로 읽어 4GB까지 처리
		uint64_t length = static_cast<uint64_t>(ReadBig(entry + 4)) * 2;
		if (offset + length > m_shp.GetSize() || length < 44) return false;
		const uint8_t* data = m_shp.GetData() + offset;
		int32_t type; // 3: 선, 5: 면
		memcpy(&type, data, 4);
		if (type != 3 && type != 5) return false;
		memcpy(view.box, data + 4, 32);
		memcpy(&view.partCount, data + 36, 4);
		memcpy(&view.pointCount, data + 40, 4);
		if (view.partCount <= 0 || view.pointCount <= 0 ||
			44 + static_cast<uint64_t>(view.partCount) * 4 + static_cast<uint64_t>(view.pointCount) * 16 > length) return false;
		view.parts  = data + 44;
		view.points = data + 44 + static_cast<size_t>(view.partCount) * 4;
		for (int32_t part = 0; part < view.partCount; part++) // 손상된 번호로 파일 밖을 읽지 않게 함
			if (view.GetPartStart(part) < 0 || view.GetPartStart(part) > view.GetPartEnd(part) || view.GetPartEnd(part) > view.pointCount) return false;
		return true;
	}

	// 이름으로 필드 번호를 찾음. 없으면 -1
	int32_t FindField(const char* name) const
	{
		for (size_t i = 0; i < m_fields.size(); i++)
			if (m_fields[i].name == name) return static_cast<int32_t>(i);
		return -1;
	}
	// 앞뒤 빈칸을 뺀 필드 값
	std::string GetText(uint32_t record, int32_t field) const
	{
		if (field < 0) return "";
		const char* data = reinterpret_cast<const char*>(m_dbf.GetData() + m_dbfHeader + static_cast<uint64_t>(record) * m_dbfRecord + m_fields[field].offset);
		size_t begin = 0;
		size_t end   = m_fields[field].length;
		while (begin < end && (data[begin] == ' ' || data[begin] == 0)) begin++;
		while (end > begin && (data[end - 1] == ' ' || data[end - 1] == 0)) end--;
		return std::string(data + begin, end - begin);
	}
	// 필드 값을 숫자로 반환. '****'처럼 숫자가 아니면 기본값
	double GetNumber(uint32_t record, int32_t field, double defaultValue = 0.0) const
	{
		std::string text = GetText(record, field);
		char* end = nullptr;
		double value = strtod(text.c_str(), &end);
		return text.empty() || *end != 0 ? defaultValue : value;
	}

	std::filesystem::path m_path; // SHP 파일 경로
	double m_box[4]  = {};        // 전체 범위 (minX, minY, maxX, maxY)
	bool   m_isValid = false;     // 세 파일을 모두 읽을 수 있고 레코드 수가 맞는지

private:
	// 큰 자리부터 저장된 4바이트 정수 읽기
	static uint32_t ReadBig(const uint8_t* bytes) { return (static_cast<uint32_t>(bytes[0]) << 24) | (bytes[1] << 16) | (bytes[2] << 8) | bytes[3]; }

	struct FieldInfo
	{
		std::string name;   // 필드 이름
		uint32_t    offset; // 레코드 안의 시작 위치 (바이트)
		uint32_t    length; // 필드 길이 (바이트)
	};
	MappedFile m_shp, m_shx, m_dbf;
	uint32_t m_count     = 0; // 레코드 수
	uint64_t m_dbfHeader = 0; // DBF 머리글 길이 (바이트)
	uint64_t m_dbfRecord = 0; // DBF 레코드 하나의 길이 (바이트)
	std::vector<FieldInfo> m_fields; // DBF 필드 목록
};
