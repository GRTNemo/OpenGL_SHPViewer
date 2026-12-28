#pragma once
#include "SwapEndian.h"
#include "Parser/CoordinateSystem.h"
#include "Parser/DbfWriter.h"
#include "Layer.h"
#include <fstream>

class Layer;

// 면 레이어 저장. 고치지 않은 객체는 원본 파일의 바이트를 그대로 옮기고, 고치거나 새로 만든 객체만 다시 씀
class ShpWriter
{
public:
    // layer.m_filePath 기준으로 .shp/.shx/.dbf를 다시 씀. isDeleted 객체는 빠짐
    bool WriteLayer(Layer& layer);
    const CString& GetErrorMessage() const { return m_errorMessage; } // 저장하지 못한 이유

private:
    CString m_errorMessage;

    bool WriteShapes(Layer& layer, const std::vector<uint8_t>& original, const std::filesystem::path& shpPath, const std::filesystem::path& shxPath, std::vector<DbfRow>& rows, std::vector<int32_t>& fileRecordIds);
    bool ReplaceFiles(const std::vector<std::filesystem::path>& paths); // 임시 파일을 모두 원본 자리로 옮김. 하나라도 실패하면 되돌림

    std::vector<uint8_t> MakePolygonContent(const PolyObject& object, const std::vector<glm::dvec2>& points) const;
    void WriteMainHeader(std::ofstream& out, const std::vector<uint8_t>& original, uint32_t fileBytes, const BoundingBox& box);

    void WriteBE32(std::ofstream& out, int32_t value) { int32_t swapped = SwapEndian(value); out.write(reinterpret_cast<char*>(&swapped), 4); }
};