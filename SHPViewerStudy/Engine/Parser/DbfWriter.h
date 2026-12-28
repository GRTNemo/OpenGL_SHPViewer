#pragma once
#include <filesystem>
#include <vector>
struct DBFTable;
struct ColumnInfo;

// 새 .dbf의 한 행을 어디서 가져올지
struct DbfRow
{
    int32_t fileRow  = -1;    // 원본 파일의 행 번호, 새로 만든 객체는 -1
    int32_t tableRow = -1;    // 메모리에 있는 표의 행 번호
    bool    isEdited = false; // 고친 객체면 높이를 표의 값과 비교해 다시 씀
};

class DbfWriter
{
public:
    // 원본의 머리와 행을 그대로 옮기고, 바뀐 높이와 새로 만든 행만 표에서 씀
    bool WriteDbf(const std::filesystem::path& path, const std::vector<uint8_t>& original, DBFTable& dbfTable, const std::vector<DbfRow>& rows);

private:
    std::string GetFieldText(const DBFTable& dbfTable, const ColumnInfo& column, int32_t row) const; // 파일에 쓸 고정 길이 글
};