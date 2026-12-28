#include <pch.h>
#include "DbfParser.h"
#include <iostream>
#include <fstream>
#include <charconv>

// .dbf 헤더
void DbfHeader::Read(const uint8_t*& ptr) {
    memcpy(&version, ptr, 1);
    ptr += 1;

    memcpy(lastUpdate, ptr, 3);
    ptr += 3;

    memcpy(&recordCount, ptr, 4);
    ptr += 4;

    memcpy(&headerSize, ptr, 2);
    ptr += 2;

    memcpy(&recordSize, ptr, 2);
    ptr += 2;

    ptr += 20;
}

// .dbf 파싱
void DbfParser::DbfParse(const vector<uint8_t>& buffer, DBFTable& dbfTable, uint32_t shapeCount) {
    if (buffer.size() < 33) return;
    const uint8_t* ptr = buffer.data(); // 포인터

    // 파일 헤더 읽기
    DbfHeader fileHeader;
    fileHeader.Read(ptr);
    if (fileHeader.headerSize < 33 || fileHeader.headerSize > buffer.size() || fileHeader.recordSize == 0) return;

    // 필드 개수: 0x0D가 나올 때까지 (그 뒤에 다른 정보가 더 있는 파일도 있음)
    uint16_t columnCount = 0;
    while (32 + columnCount * 32 + 32 <= fileHeader.headerSize && buffer[32 + columnCount * 32] != 0x0D) columnCount++;
    dbfTable.columns.resize(columnCount);
    uint32_t rowCount = dbfTable.rowCount = shapeCount;

    // 필드 헤더들 읽기
    uint32_t currentOffset = 1; // 삭제 플래그(1바이트)
    for (uint16_t i = 0; i < columnCount; i++) {
        ColumnInfo& colInfo = dbfTable.columns[i];
        dbfTable.ReadColumnInfo(ptr, i);
        colInfo.offset = currentOffset;
        currentOffset += colInfo.length;

        if (colInfo.type != DBFColumnType::Double) continue;
        if (colInfo.name == "HEIGHT")   dbfTable.heightPos = colInfo.typeIndex;
        if (colInfo.name == "GRND_FLR") dbfTable.floorPos  = colInfo.typeIndex;
        if (colInfo.name == "CONT")     dbfTable.contPos   = colInfo.typeIndex;
    }

    dbfTable.intColumns.resize    (dbfTable.intCount,    vector<int32_t>(rowCount));
    dbfTable.doubleColumns.resize (dbfTable.doubleCount, vector<double>(rowCount));
    dbfTable.logicalColumns.resize(dbfTable.boolCount,   vector<unsigned char>(rowCount));
    dbfTable.stringColumns.resize (dbfTable.stringCount);

    for (const ColumnInfo& colInfo : dbfTable.columns) {
        if (colInfo.type == DBFColumnType::String) {
            FixedStringColumn& strCol = dbfTable.stringColumns[colInfo.typeIndex];
            strCol.width = colInfo.length;
            strCol.Resize(rowCount);

            /*
            TCHAR buf[256];
            _stprintf_s(buf, _T("\n[DBF 문자열] 문자열 길이 = %d,  %d"), static_cast<int32_t>(sizeof(strCol)), static_cast<int32_t>(strCol.width));
            OutputDebugString(buf);
            */
        }
    }

    /*
    // 한 레코드 당 569 바이트의 문자열,  총 472,691개의 레코드
    TCHAR buf[256]; 
    _stprintf_s(buf, _T("\n\n[DBF] 컬럼 개수 = %d,  %d,  %d,  레코드 개수 = %d"), static_cast<int32_t>(m_dbfTable.columns.size()), columnCount, static_cast<int32_t>(m_dbfTable.columns.capacity()), rowCount);
    OutputDebugString(buf);
    _stprintf_s(buf, _T("\n[DBF size]     정수 = %d,  실수 = %d,  논리 = %d,  문자 = %d"), static_cast<int32_t>(m_dbfTable.intColumns.size()), static_cast<int32_t>(m_dbfTable.doubleColumns.size()), static_cast<int32_t>(m_dbfTable.logicalColumns.size()), static_cast<int32_t>(m_dbfTable.stringColumns.size()));
    OutputDebugString(buf);
    _stprintf_s(buf, _T("\n[DBF capacity] 정수 = %d,  실수 = %d,  논리 = %d,  문자 = %d\n\n"), static_cast<int32_t>(m_dbfTable.intColumns.capacity()), static_cast<int32_t>(m_dbfTable.doubleColumns.capacity()), static_cast<int32_t>(m_dbfTable.logicalColumns.capacity()), static_cast<int32_t>(m_dbfTable.stringColumns.capacity()));
    OutputDebugString(buf);
    */


    if (currentOffset > fileHeader.recordSize) return; // 열 길이의 합이 행보다 길면 잘못된 파일
    ptr = buffer.data() + fileHeader.headerSize;

    // 레코드 읽기 (파일이 중간에 끊겼으면 있는 데까지)
    uint32_t storedCount = static_cast<uint32_t>((buffer.size() - fileHeader.headerSize) / fileHeader.recordSize);
    uint32_t readCount   = std::min({ rowCount, fileHeader.recordCount, storedCount });
    for (uint32_t row = 0; row < readCount; row++) {
        const uint8_t* recordPtr = ptr;

        if (*recordPtr == 0x2A) { // 삭제된 데이터
            ptr += fileHeader.recordSize;
            continue;
        }

        for (int col = 0; col < columnCount; col++) {
            ColumnInfo& currentColumn = dbfTable.columns[col];
            const uint8_t* src = recordPtr + currentColumn.offset;
            const char* begin  = reinterpret_cast<const char*>(src);
            const char* end    = begin + currentColumn.length;

            switch (currentColumn.type) {
            case DBFColumnType::Int32:
            {
                // 공백 skip
                while (begin < end && *begin == ' ') begin++;

                int32_t value = 0;
                if (begin < end) {
                    auto result = from_chars(begin, end, value);
                    if (result.ec != errc()) value = 0;
                }
                dbfTable.intColumns[currentColumn.typeIndex][row] = value;
                break;
            }
            case DBFColumnType::Double:
                dbfTable.doubleColumns[currentColumn.typeIndex][row] = GetNumber(begin, currentColumn.length);
                break;
            case DBFColumnType::String:
                memcpy(dbfTable.stringColumns[currentColumn.typeIndex].GetRow(row), src, currentColumn.length);
                break;
            case DBFColumnType::Bool:
                dbfTable.logicalColumns[currentColumn.typeIndex][row] = *src;
                break;
            default:
                break;
            }
        }
        ptr += fileHeader.recordSize;
    }
}

// 고정 길이 글을 실수로, 빈칸이거나 숫자가 아니면 0
double DbfParser::GetNumber(const char* begin, size_t length)
{
    const char* end = begin + length;
    while (begin < end && *begin == ' ') begin++;

    // from_chars대신 std::strtod 사용하기도 함, from_chars는 구버전의 double을 지원을 하지 않음
    double value = 0.0;
    if (begin < end) {
        auto result = from_chars(begin, end, value);
        if (result.ec != errc()) value = 0.0;
    }
    return value;
}