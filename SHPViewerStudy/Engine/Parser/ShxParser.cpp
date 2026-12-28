#include <pch.h>
#include "ShxParser.h"
#include "SwapEndian.h"
#include <fstream>

// .shx 레코드 파싱
void ShxParser::ShxParse(const uint8_t* ptr, std::vector<ShxRecord>& records, uint32_t fileLength)
{
    uint32_t recordCount = (fileLength < 100) ? 0 : (fileLength - 100) / 8;
    records.resize(recordCount);

    for (uint32_t recordId = 0; recordId < recordCount; recordId++) ReadRecord(ptr, records[recordId]);
}

// .shx가 없을 때 .shp를 처음부터 훑어 레코드 위치를 찾음
void ShxParser::FindRecords(const std::vector<uint8_t>& shpBuffer, std::vector<ShxRecord>& records)
{
    records.clear();
    size_t offset = 100; // 파일 머리 다음

    while (offset + 12 <= shpBuffer.size()) {
        uint32_t contentWords;
        memcpy(&contentWords, shpBuffer.data() + offset + 4, 4);
        size_t contentLength = static_cast<size_t>(SwapEndian(contentWords)) * 2;
        if (contentLength < 4 || offset + 8 + contentLength > shpBuffer.size()) break;

        records.push_back({ static_cast<uint32_t>(offset), static_cast<uint32_t>(contentLength) });
        offset += 8 + contentLength;
    }
}

// .shx 레코드
void ShxParser::ReadRecord(const uint8_t*& ptr, ShxRecord& record) 
{
    memcpy(&record.offset, ptr, 4);
    record.offset = SwapEndian(record.offset) * 2;
    ptr += 4;

    memcpy(&record.contentLength, ptr, 4);
    record.contentLength = SwapEndian(record.contentLength) * 2;
    ptr += 4;
}