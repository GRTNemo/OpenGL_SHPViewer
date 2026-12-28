#include <pch.h>
#include <fstream>
#include "SHPLoader.h"
#include "ShpParser.h"
#include "ShxParser.h"
#include "DbfParser.h"
#include "CoordinateSystem.h"
#include "LayerManager.h"
#include "ProjTransformer.h"

#include "TimeDebug.h"

void ShpfileHeader::ReadHeader(const uint8_t*& ptr)
{
    memcpy(&fileCode, ptr, 4);
    fileCode = SwapEndian(fileCode);
    ptr += 24;

    memcpy(&fileLength, ptr, 4);
    fileLength = SwapEndian(fileLength) * 2;
    ptr += 4;

    memcpy(&version, ptr, 4);
    ptr += 4;

    memcpy(&shapeType, ptr, 4);
    ptr += 4;

    memcpy(&boundinBoxXY, ptr, 32);
    ptr += 32;

    memcpy(&boundinBoxZM, ptr, 32);
    ptr += 32;
}

// 파일 열기
vector<uint8_t> SHPLoader::OpenFile(const std::filesystem::path& filePath, int32_t minSize)
{
    std::ifstream file(filePath, std::ios::binary | std::ios::ate);
    if (!file.is_open()) return {};      // 파일 없으면 종료

    std::streamsize size = file.tellg(); // 전체 크기, 현재 포인터의 위치(끝) 읽음
    if (size < minSize) return {};       // 크기가 이상하면 종료

    file.seekg(0, std::ios::beg);        // 포인터를 다시 맨 앞으로 이동
    std::vector<uint8_t> buffer(size);   // 크기만큼 버퍼를 한 번에 할당
    if (!file.read(reinterpret_cast<char*>(buffer.data()), size)) return {};

    return buffer;
}

bool SHPLoader::Parse(std::filesystem::path filePath, LayerManager& layerManager)
{
    // 파서 생성
    ShxParser shxParser;
    ShpParser shpParser;
    DbfParser dbfParser;
    CoordinateSystem prjCoordinate;
    ShpfileHeader shpHeader;
    std::vector<ShxRecord> shxRecords;
    CoordinateTransformer transformer; // 좌표계 변환 클래스
    const uint8_t* shpPtr = nullptr; // 파일 시작점

	bool hasShx = true, hasDbf = true, hasPrj = true;
    std::filesystem::path shpPath = filePath, shxPath = filePath, dbfPath = filePath, prjPath = filePath;
	
    CString extension = shpPath.extension().c_str();
    extension.MakeLower(); // .SHP도 같은 파일
    if (extension != _T(".shp") && extension != _T(".shx") && extension != _T(".dbf")) return false;

    // 파일 경로, 존재 확인
    shpPath.replace_extension(".shp");
    shxPath.replace_extension(".shx");
    dbfPath.replace_extension(".dbf");
    prjPath.replace_extension(".prj");

    if (!std::filesystem::exists(shpPath)) return false;
    if (!std::filesystem::exists(shxPath)) hasShx = false;
    if (!std::filesystem::exists(dbfPath)) hasDbf = false;
    if (!std::filesystem::exists(prjPath)) hasPrj = false;

    // 파일 열기
    auto openFileStart = std::chrono::steady_clock::now();
	std::vector<uint8_t> shpBuffer, shxBuffer, dbfBuffer, prjBuffer;
               shpBuffer = OpenFile(shpPath);
    if(hasShx) shxBuffer = OpenFile(shxPath);
    if(hasDbf) dbfBuffer = OpenFile(dbfPath, 33);
    if(hasPrj) prjBuffer = OpenFile(prjPath, 1);
    PrintElapsedTime(L"파일 읽기", openFileStart);

    // 다른 프로그램이 잠갔거나 너무 작은 파일
    if (shpBuffer.empty()) return false;
    hasShx = hasShx && !shxBuffer.empty();
    hasDbf = hasDbf && !dbfBuffer.empty();
    hasPrj = hasPrj && !prjBuffer.empty();

	// 헤더 파싱
                  shpPtr = shpBuffer.data(); shpHeader.ReadHeader(shpPtr);
    
    // 레이어 생성
    Layer& newLayer = layerManager.CreateLayer(shpPath.stem().string(), shpHeader.shapeType, shpHeader.boundinBoxXY);
    newLayer.m_hasShx   = hasShx;
	newLayer.m_hasDbf   = hasDbf;
    newLayer.m_filePath = shpPath;
    newLayer.m_fileTime = std::filesystem::last_write_time(shpPath);

	// 레코드 파싱
    auto shxStart = std::chrono::steady_clock::now();
    if (hasShx) shxParser.ShxParse(shxBuffer.data() + 100, shxRecords, static_cast<uint32_t>(shxBuffer.size())); // shx 레코드 파싱
    else        shxParser.FindRecords(shpBuffer, shxRecords);
    PrintElapsedTime(L"SHX 파싱", shxStart);

    auto dbfStart = std::chrono::steady_clock::now();
    if (hasDbf) dbfParser.DbfParse(dbfBuffer, newLayer.m_dbfTable, static_cast<uint32_t>(shxRecords.size()));              // dbf 헤더 + 레코드 파싱, layer.dbfTable에 저장
    PrintElapsedTime(L"DBF 파싱", dbfStart);

    if (newLayer.m_dbfTable.floorPos != -1 || newLayer.m_dbfTable.heightPos != -1) newLayer.m_isBuilding = true; // 높이/층수 정보가 있으면 건물 레이어로 간주
    if (newLayer.m_dbfTable.contPos != -1 && shpHeader.shapeType == 3) newLayer.m_isContour = true; // 등고선 높이가 있는 선이면 등고선 레이어로 간주

    auto shpStart = std::chrono::steady_clock::now();
    shpParser.ShpParse(shpBuffer, shxRecords, shpHeader, newLayer);  // shp 레코드 파싱, layer에 저장
    PrintElapsedTime(L"SHP 파싱", shpStart);

    
    // 좌표계 파싱 & 변환
    if (hasPrj) { 
        prjCoordinate.PrjParse(prjBuffer);


        auto prjTransformStart = std::chrono::steady_clock::now();
        transformer.TransformCoordinate(prjCoordinate, newLayer);
        PrintElapsedTime(L"좌표 변환", prjTransformStart);

        newLayer.m_originalCoordinateSystem = prjCoordinate;
        newLayer.m_hasOriginalPrj = true;

        /*
        // PROJ 라이브러리 사용
        int srcEpsg = prjCoordinate.GuessEpsg();
        if (srcEpsg == 0) {
            OutputDebugString(_T("[PROJ] EPSG 판단 불가, 헬머트 변환으로 대체\n"));
            // 기존 헬머트 코드
            transformer.TransformCoordinate(prjCoordinate, newLayer);
        }
        else if (srcEpsg == 5186) {
            OutputDebugString(_T("[PROJ] 이미 5186, 변환 불필요\n"));
        }
        else {
            ProjTransformer projTransformer;
            if (projTransformer.Init(srcEpsg, 5186))
                projTransformer.TransformLayer(newLayer);
        }
        */
    }

	newLayer.m_quadTree->BuildQuadTree(); // 쿼드트리 빌드
    return true;
}