#pragma once
#include <cstdint>
#include <string>
#include <vector>

using namespace std;

struct ShxRecord
{
    uint32_t offset;
    uint32_t contentLength;
};

class ShxParser
{
public:
    void ShxParse(const uint8_t* ptr, std::vector<ShxRecord>& records, uint32_t fileLength); // .shx 파싱
    void FindRecords(const std::vector<uint8_t>& shpBuffer, std::vector<ShxRecord>& records); // .shx가 없을 때 .shp를 훑어 레코드 위치를 찾음
    void ReadRecord(const uint8_t*& ptr, ShxRecord& record);
};