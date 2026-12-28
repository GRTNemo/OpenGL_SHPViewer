#include <pch.h>
#include "DbfWriter.h"
#include "DbfParser.h"
#include "DBFTable.h"
#include <fstream>
#include <cstdio>

// DBF 저장
bool DbfWriter::WriteDbf(const std::filesystem::path& path, const std::vector<uint8_t>& original, DBFTable& dbfTable, const std::vector<DbfRow>& rows)
{
    if (original.size() < 33) return false;

    DbfHeader header;
    const uint8_t* ptr = original.data();
    header.Read(ptr);
    if (header.headerSize < 33 || header.headerSize > original.size() || header.recordSize == 0) return false;

    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    if (!out.is_open()) return false;

    // 머리는 고친 날짜와 행 수만 바꿈 (열 정보와 글자 종류를 지킴)
    std::vector<uint8_t> headerBytes(original.begin(), original.begin() + header.headerSize);
    CTime    now      = CTime::GetCurrentTime();
    uint32_t rowCount = static_cast<uint32_t>(rows.size());
    headerBytes[1] = static_cast<uint8_t>(now.GetYear() - 1900);
    headerBytes[2] = static_cast<uint8_t>(now.GetMonth());
    headerBytes[3] = static_cast<uint8_t>(now.GetDay());
    memcpy(headerBytes.data() + 4, &rowCount, 4);
    out.write(reinterpret_cast<const char*>(headerBytes.data()), headerBytes.size());

    // 높이 열
    const ColumnInfo* heightColumn = nullptr;
    for (const ColumnInfo& column : dbfTable.columns)
        if (column.name == "HEIGHT" && column.type == DBFColumnType::Double) heightColumn = &column;

    std::vector<char> record(header.recordSize);
    for (const DbfRow& row : rows) {
        size_t offset      = header.headerSize + static_cast<size_t>(row.fileRow < 0 ? 0 : row.fileRow) * header.recordSize;
        bool   hasOriginal = row.fileRow >= 0 && row.fileRow < static_cast<int32_t>(header.recordCount) && offset + header.recordSize <= original.size();

        if (hasOriginal) memcpy(record.data(), original.data() + offset, record.size());
        else             std::fill(record.begin(), record.end(), ' ');

        auto writeField = [&](const ColumnInfo& column) {
            if (column.offset + column.length > record.size()) return;
            std::string text = GetFieldText(dbfTable, column, row.tableRow);
            memcpy(record.data() + column.offset, text.data(), column.length);
        };

        if (row.fileRow < 0) {
            for (const ColumnInfo& column : dbfTable.columns) writeField(column);
        }
        else if (row.isEdited && heightColumn && heightColumn->offset + heightColumn->length <= record.size()) {
            // 옮기기만 한 객체의 높이는 원본 그대로 둠
            double originalHeight = DbfParser::GetNumber(record.data() + heightColumn->offset, heightColumn->length);
            if (originalHeight != dbfTable.doubleColumns[heightColumn->typeIndex][row.tableRow]) writeField(*heightColumn);
        }

        out.write(record.data(), record.size());
    }

    uint8_t eof = 0x1A;
    out.write(reinterpret_cast<char*>(&eof), 1);
    out.close();
    return out.good();
}

// 표의 값을 열 길이에 맞춘 글로 바꿈
std::string DbfWriter::GetFieldText(const DBFTable& dbfTable, const ColumnInfo& column, int32_t row) const
{
    std::string text;
    char buffer[400] = {}; // 숫자 열은 길어야 255자

    switch (column.type) {
    case DBFColumnType::Int32:
        snprintf(buffer, sizeof(buffer), "%*d", static_cast<int>(column.length), dbfTable.intColumns[column.typeIndex][row]);
        text = buffer;
        break;
    case DBFColumnType::Double:
        // 길이를 넘으면 소수 자리를 줄임
        for (int decimals = column.decimals; decimals >= 0; decimals--) {
            snprintf(buffer, sizeof(buffer), "%*.*f", static_cast<int>(column.length), decimals, dbfTable.doubleColumns[column.typeIndex][row]);
            text = buffer;
            if (text.size() <= column.length) break;
        }
        break;
    case DBFColumnType::Bool: {
        unsigned char value = dbfTable.logicalColumns[column.typeIndex][row];
        text = value ? static_cast<char>(value) : ' '; // 읽을 때 글자 그대로 담아 둠
        break;
    }
    case DBFColumnType::String:
        text = dbfTable.stringColumns[column.typeIndex].GetView(row);
        break;
    default:
        break; // 날짜 등은 빈칸
    }

    text.resize(column.length, ' ');
    return text;
}