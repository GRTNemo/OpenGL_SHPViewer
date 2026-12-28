#pragma once
#include <cstdint>
#include <string>
#include <condition_variable>
#include <mutex>
#include <vector>
#include <queue>
#include <thread>
#include <unordered_set>
#include <unordered_map>
#include <GLES3/gl3.h>
#include <glm/glm.hpp>
#include "Render/ShaderLoadAndUse.h"
#include "Parser/CoordinateSystem.h"

class CameraManager;
class LayerManager;

struct MapVertex
{
    float x;
    float y;
    float z;
    float u;
    float v;
};

struct TileKey
{
    int32_t zoom;
    int32_t x;
    int32_t y;

    bool operator==(const TileKey& other) const
    {
        return zoom == other.zoom && x == other.x && y == other.y;
    }
};

struct TileKeyHash
{
    size_t operator()(const TileKey& key) const
    {
        size_t hashZoom = std::hash<int32_t>{}(key.zoom);
        size_t hashX = std::hash<int32_t>{}(key.x);
        size_t hashY = std::hash<int32_t>{}(key.y);

        return hashZoom ^ (hashX << 1) ^ (hashY << 2);
    }
};

struct VWorldTile
{
    GLuint texture = 0;
    uint64_t lastUsed = 0; // 마지막으로 그린 시점 (m_updateCount 값)

    glm::dvec2 bottomLeft;
    glm::dvec2 bottomRight;
    glm::dvec2 topRight;
    glm::dvec2 topLeft;
};

struct VWorldDownloadRequest
{
    TileKey key;
};

struct VWorldDownloadResult
{
    TileKey key;
    std::vector<uint8_t> imageData;
    bool success = false;
};

class VWorldMapManager
{
public:
    bool Initialize(const std::wstring& apiKey);
    void Update(CameraManager& camera, LayerManager& layerManager);
    void Render(CameraManager& camera);
    void Shutdown();
    bool IsIdle() const;            // 내려받는 중인 타일이 없는지
    int64_t GetMemoryBytes() const { return static_cast<int64_t>(m_tiles.size()) * 256 * 256 * 4; } // 타일 그림이 쓰는 메모리 (한 장 256x256, 4바이트)

private:
    bool InitBuffer();
    bool InitShader();
    void BuildVisibleTiles(CameraManager& camera);
    void BuildTile(int32_t zoom, int32_t tileX, int32_t tileY);
    bool ProcessDownloadResults();

    void WorldToLonLat(const glm::dvec2& worldPoint, double& longitude, double& latitude);
    glm::dvec2 LonLatToWorld(double longitude, double latitude);

    void TileBounds(int32_t zoom, int32_t tileX, int32_t tileY, double& longitudeMin, double& latitudeMin, double& longitudeMax, double& latitudeMax);
    TileKey LonLatToTile(double longitude, double latitude, int32_t zoom);

    void RemoveOldTiles(); // 오래 안 쓴 타일을 지움
    void DownloadThread();

private:
    std::wstring m_apiKey;

    Shader m_shader;
    GLint m_viewProjectionLocation = -1;
    GLint m_textureLocation = -1;

    GLuint m_vao = 0;
    GLuint m_vbo = 0;
    GLuint m_ibo = 0;

    std::unordered_map<TileKey, VWorldTile, TileKeyHash> m_tiles;
    std::vector<TileKey> m_visibleTiles; // 화면에 필요한 타일
    std::vector<TileKey> m_drawTiles;    // 실제로 그릴 타일 (못 받은 자리는 상위 타일)
    uint64_t m_updateCount = 0;          // 그릴 목록을 갱신한 횟수
    static constexpr size_t kMaxCachedTiles = 600; // 메모리에 두는 타일 수 (약 150MB)

    CoordinateTransformer m_coordinateTransformer;


    std::vector<std::thread> m_downloadThreads;
    mutable std::mutex m_downloadMutex;
    std::condition_variable m_downloadCondition;
    std::queue<VWorldDownloadRequest> m_downloadRequests;
    std::queue<VWorldDownloadResult> m_downloadResults;
    std::unordered_set<TileKey, TileKeyHash> m_loadingTiles;
    bool m_stopDownloadThread = false;

    glm::dmat4 m_previousViewProjection = glm::dmat4(0.0);
    bool m_hasPreviousViewProjection = false;
    std::unordered_set<TileKey, TileKeyHash> m_requiredTiles;
};