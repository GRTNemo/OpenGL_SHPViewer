#include <pch.h>
#include "ShpWriter.h"
#include "ShxParser.h"
#include "SHPLoader.h"

namespace
{
    const wchar_t* kTempExtension   = L".saving"; // 다 쓰기 전의 새 파일
    const wchar_t* kBackupExtension = L".before"; // 바꾸는 동안만 있는 원본

    // 파일 이름 뒤에 확장자를 하나 더 붙임
    std::filesystem::path AddExtension(std::filesystem::path path, const wchar_t* extension)
    {
        path += extension;
        return path;
    }

    // 버퍼 끝에 값 하나를 그대로 붙임
    template<typename T>
    void Append(std::vector<uint8_t>& buffer, const T& value)
    {
        const uint8_t* bytes = reinterpret_cast<const uint8_t*>(&value);
        buffer.insert(buffer.end(), bytes, bytes + sizeof(T));
    }
}

// 레이어 저장. 임시 파일에 모두 쓴 뒤에만 원본을 바꿈
bool ShpWriter::WriteLayer(Layer& layer)
{
    m_errorMessage = _T("");

    if (layer.m_filePath.empty() || layer.m_shapeType != 5) {
        m_errorMessage = _T("면(Polygon) 레이어만 저장할 수 있습니다.");
        return false;
    }

    std::filesystem::path shpPath = layer.m_filePath;
    std::filesystem::path shxPath = shpPath; shxPath.replace_extension(".shx");
    std::filesystem::path dbfPath = shpPath; dbfPath.replace_extension(".dbf");

    // 불러온 뒤 다른 프로그램이 바꾼 파일이면 레코드 번호를 믿을 수 없음
    std::error_code error;
    if (std::filesystem::last_write_time(shpPath, error) != layer.m_fileTime || error) {
        m_errorMessage = _T("불러온 뒤에 다른 프로그램이 원본 파일을 바꿨거나 지웠습니다.");
        return false;
    }

    // 원본 읽기
    SHPLoader loader;
    std::vector<uint8_t> shpBuffer = loader.OpenFile(shpPath);
    std::vector<uint8_t> dbfBuffer;
    if (layer.m_hasDbf) dbfBuffer = loader.OpenFile(dbfPath, 33);

    if (shpBuffer.empty() || (layer.m_hasDbf && dbfBuffer.empty())) {
        m_errorMessage = _T("원본 파일을 읽을 수 없습니다.");
        return false;
    }

    // 임시 파일에 쓰기
    std::vector<DbfRow>  rows;          // 새 파일의 순서대로, 속성을 가져올 행
    std::vector<int32_t> fileRecordIds; // 객체별 새 파일의 레코드 번호
    std::vector<std::filesystem::path> paths = { shpPath, shxPath };
    if (layer.m_hasDbf) paths.push_back(dbfPath);

    bool isWritten = WriteShapes(layer, shpBuffer, AddExtension(shpPath, kTempExtension), AddExtension(shxPath, kTempExtension), rows, fileRecordIds);
    if (isWritten && layer.m_hasDbf) {
        DbfWriter dbfWriter;
        isWritten = dbfWriter.WriteDbf(AddExtension(dbfPath, kTempExtension), dbfBuffer, layer.m_dbfTable, rows);
    }
    if (!isWritten || !ReplaceFiles(paths)) {
        for (const std::filesystem::path& path : paths) std::filesystem::remove(AddExtension(path, kTempExtension), error);
        if (m_errorMessage.IsEmpty()) m_errorMessage = _T("파일을 쓸 수 없습니다. 디스크 공간과 폴더 권한을 확인해 주세요.");
        return false;
    }

    // 다음 저장을 위해 새 레코드 번호를 기억
    for (size_t objectId = 0; objectId < layer.polygonObjects.size(); objectId++)
        layer.polygonObjects[objectId].fileRecordId = fileRecordIds[objectId];
    layer.m_fileTime = std::filesystem::last_write_time(shpPath, error);
    layer.m_hasShx   = true;

    return true;
}

// .shp와 .shx 쓰기
bool ShpWriter::WriteShapes(Layer& layer, const std::vector<uint8_t>& original, const std::filesystem::path& shpPath, const std::filesystem::path& shxPath, std::vector<DbfRow>& rows, std::vector<int32_t>& fileRecordIds)
{
    std::ofstream shp(shpPath, std::ios::binary | std::ios::trunc);
    std::ofstream shx(shxPath, std::ios::binary | std::ios::trunc);
    if (!shp.is_open() || !shx.is_open()) return false;

    // 원본의 레코드 위치
    std::vector<ShxRecord> records;
    ShxParser shxParser;
    std::filesystem::path originalShxPath = layer.m_filePath; originalShxPath.replace_extension(".shx");
    std::vector<uint8_t> shxBuffer;
    if (layer.m_hasShx) shxBuffer = SHPLoader().OpenFile(originalShxPath);
    if (!shxBuffer.empty()) shxParser.ShxParse(shxBuffer.data() + 100, records, static_cast<uint32_t>(shxBuffer.size()));
    else                    shxParser.FindRecords(original, records);

    // 레코드 번호 -> 객체 번호, 새로 만든 객체는 뒤에 붙임
    std::vector<int32_t> objectIds(records.size(), -1);
    for (size_t objectId = 0; objectId < layer.polygonObjects.size(); objectId++) {
        int32_t recordId = layer.polygonObjects[objectId].fileRecordId;

        if (recordId >= static_cast<int32_t>(records.size())) {
            m_errorMessage = _T("원본 파일의 레코드 수가 불러올 때와 다릅니다.");
            return false;
        }
        if (recordId >= 0) objectIds[recordId] = static_cast<int32_t>(objectId);
        else if (!layer.polygonObjects[objectId].isDeleted) objectIds.push_back(static_cast<int32_t>(objectId));
    }

    // 고친 객체의 좌표를 원본 좌표계로 되돌릴 준비 (메모리에서는 5186)
    CoordinateTransformer transformer;
    bool isTransformNeeded = layer.m_hasOriginalPrj && layer.m_originalCoordinateSystem.GuessEpsg() != 5186;
    if (isTransformNeeded) transformer.SetInverse(layer.m_originalCoordinateSystem);

    std::vector<uint8_t> emptyHeader(100);
    shp.write(reinterpret_cast<const char*>(emptyHeader.data()), 100); // 머리는 전체 범위를 안 뒤에 씀
    shx.write(reinterpret_cast<const char*>(emptyHeader.data()), 100);

    BoundingBox layerBox;
    uint64_t    currentOffset = 100;
    int32_t     recordNumber  = 0;
    fileRecordIds.assign(layer.polygonObjects.size(), -1);

    for (size_t index = 0; index < objectIds.size(); index++) {
        int32_t objectId = objectIds[index];
        bool    isNew    = index >= records.size();
        const PolyObject* object = (objectId >= 0) ? &layer.polygonObjects[objectId] : nullptr;
        if (object && object->isDeleted) continue;

        bool isEdited = object && object->isHeightEdited;
        std::vector<uint8_t> editedContent;
        const uint8_t* content = nullptr;
        size_t contentBytes    = 0;

        if (isNew || isEdited) {
            std::vector<glm::dvec2> points = object->points;
            if (isTransformNeeded) for (glm::dvec2& point : points) point = transformer.TransformPointInverse(point);

            editedContent = MakePolygonContent(*object, points);
            content       = editedContent.data();
            contentBytes  = editedContent.size();
        }
        else {
            // 원본 바이트를 그대로 옮김
            size_t offset = records[index].offset;
            if (offset < 100 || offset + 8 > original.size()) { m_errorMessage = _T("원본 파일이 손상되어 있습니다."); return false; }

            uint32_t contentWords;
            memcpy(&contentWords, original.data() + offset + 4, 4);
            contentBytes = static_cast<size_t>(SwapEndian(contentWords)) * 2;
            content      = original.data() + offset + 8;
            if (contentBytes < 4 || offset + 8 + contentBytes > original.size()) { m_errorMessage = _T("원본 파일이 손상되어 있습니다."); return false; }
        }

        // 전체 범위 (빈 도형은 범위가 없음)
        uint32_t contentType;
        memcpy(&contentType, content, 4);
        if (contentType != 0 && contentBytes >= 36) {
            BoundingBox recordBox;
            memcpy(&recordBox, content + 4, 32);
            layerBox = layerBox.CombineBox(recordBox);
        }

        WriteBE32(shp, recordNumber + 1);
        WriteBE32(shp, static_cast<int32_t>(contentBytes / 2));
        shp.write(reinterpret_cast<const char*>(content), contentBytes);

        WriteBE32(shx, static_cast<int32_t>(currentOffset / 2));
        WriteBE32(shx, static_cast<int32_t>(contentBytes / 2));

        // 속성은 원본의 같은 행에서, 새 객체는 메모리의 표에서 가져옴
        int32_t tableRow = (object && object->dbfRecordId >= 0) ? object->dbfRecordId : objectId;
        rows.push_back({ isNew ? -1 : static_cast<int32_t>(index), tableRow, isEdited });
        if (objectId >= 0) fileRecordIds[objectId] = recordNumber;

        currentOffset += 8 + contentBytes;
        recordNumber++;
    }

    if (currentOffset > 0x7FFFFFFF) { m_errorMessage = _T("SHP 파일은 2GB를 넘을 수 없습니다."); return false; }

    WriteMainHeader(shp, original, static_cast<uint32_t>(currentOffset), layerBox);
    WriteMainHeader(shx, original, 100 + recordNumber * 8, layerBox);
    shp.close();
    shx.close();

    return shp.good() && shx.good();
}

// 임시 파일을 원본 자리로 옮김. 원본은 모두 성공할 때까지 이름만 바꿔 둠
bool ShpWriter::ReplaceFiles(const std::vector<std::filesystem::path>& paths)
{
    std::error_code error;
    std::vector<std::filesystem::path> movedPaths; // 되돌려야 할 원본

    for (const std::filesystem::path& path : paths) {
        if (std::filesystem::exists(path)) {
            std::filesystem::rename(path, AddExtension(path, kBackupExtension), error);
            if (error) break;
        }
        movedPaths.push_back(path);

        std::filesystem::rename(AddExtension(path, kTempExtension), path, error);
        if (error) break;
    }

    if (error) {
        for (const std::filesystem::path& path : movedPaths) {
            std::error_code ignored;
            if (std::filesystem::exists(AddExtension(path, kBackupExtension)))
                std::filesystem::rename(AddExtension(path, kBackupExtension), path, ignored); // 이미 옮긴 새 파일은 덮어씀
            else
                std::filesystem::remove(path, ignored); // 원래 없던 .shx
        }
        m_errorMessage = _T("다른 프로그램이 파일을 쓰고 있어 바꿀 수 없습니다.");
        return false;
    }

    for (const std::filesystem::path& path : paths) std::filesystem::remove(AddExtension(path, kBackupExtension), error);
    return true;
}

// 면 레코드의 내용
std::vector<uint8_t> ShpWriter::MakePolygonContent(const PolyObject& object, const std::vector<glm::dvec2>& points) const
{
    BoundingBox box;
    for (const glm::dvec2& point : points) {
        BoundingBox pointBox{ point.x, point.y, point.x, point.y };
        box = box.CombineBox(pointBox);
    }

    std::vector<uint8_t> content;
    Append(content, static_cast<uint32_t>(5)); // 면
    Append(content, box.minX); Append(content, box.minY);
    Append(content, box.maxX); Append(content, box.maxY);
    Append(content, static_cast<int32_t>(object.parts.size()));
    Append(content, static_cast<int32_t>(points.size()));
    for (int32_t part : object.parts)       Append(content, part);
    for (const glm::dvec2& point : points)  Append(content, point);

    return content;
}

// 파일 머리(100바이트). 원본에서 길이와 가로·세로 범위만 바꿈
void ShpWriter::WriteMainHeader(std::ofstream& out, const std::vector<uint8_t>& original, uint32_t fileBytes, const BoundingBox& box)
{
    std::vector<uint8_t> header(original.begin(), original.begin() + 100);
    uint32_t fileWords = SwapEndian(fileBytes / 2);
    memcpy(header.data() + 24, &fileWords, 4);
    if (box.minX <= box.maxX) memcpy(header.data() + 36, &box, 32); // 객체가 하나도 없으면 원본 범위를 둠

    out.seekp(0);
    out.write(reinterpret_cast<const char*>(header.data()), header.size());
}