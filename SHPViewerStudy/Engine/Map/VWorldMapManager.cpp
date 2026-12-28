#include <pch.h>
#include "VWorldMapManager.h"
#include "VWorldDownloader.h"
#include "VWorldTexture.h"
#include "CameraManager.h"
#include "LayerManager.h"
#include "PerfStats.h"
#include <glm/gtc/type_ptr.hpp>
#include <cmath>
#include <algorithm>

bool VWorldMapManager::Initialize(const std::wstring& apiKey)
{
    m_apiKey = apiKey;

    if (!InitBuffer()) return false;
    if (!InitShader()) return false;

    CoordinateSystem targetCoordinate;
    targetCoordinate.SetTargetCoordinate(5186);

    m_coordinateTransformer.parameter.sourceEllipsoid.Set(targetCoordinate);
    m_coordinateTransformer.parameter.sourceProjection.Set(targetCoordinate, m_coordinateTransformer.parameter.sourceEllipsoid);

    m_coordinateTransformer.parameter.destinationEllipsoid.Set(targetCoordinate);
    m_coordinateTransformer.parameter.destinationProjection.Set(targetCoordinate, m_coordinateTransformer.parameter.destinationEllipsoid);

    m_stopDownloadThread = false;

    // 동시 다운로드 스레드 개수 설정 (보통 4~8개)
    uint32_t threadCount = 6;

    for (uint32_t i = 0; i < threadCount; ++i) {
        m_downloadThreads.emplace_back(&VWorldMapManager::DownloadThread, this);
    }

    return true;
}
void VWorldMapManager::Update(CameraManager& camera, LayerManager& layerManager)
{
    bool isDownloaded = ProcessDownloadResults();

    if (isDownloaded)
        layerManager.ReDraw();

    glm::dmat4 currentViewProjection = camera.GetViewProjectionMatrix();

    bool cameraChanged =
        !m_hasPreviousViewProjection ||
        currentViewProjection != m_previousViewProjection;

    if (!cameraChanged && !isDownloaded) // 새 타일을 받았으면 그릴 목록도 갱신
        return;

    m_previousViewProjection = currentViewProjection;
    m_hasPreviousViewProjection = true;

    BuildVisibleTiles(camera);

    layerManager.ReDraw();
}

bool VWorldMapManager::InitBuffer()
{
    glGenVertexArrays(1, &m_vao);
    glGenBuffers(1, &m_vbo);
    glGenBuffers(1, &m_ibo);

    glBindVertexArray(m_vao);

    glBindBuffer(GL_ARRAY_BUFFER, m_vbo);
    glBufferData(GL_ARRAY_BUFFER, sizeof(MapVertex) * 4, nullptr, GL_DYNAMIC_DRAW);

    uint32_t indices[6] = { 0, 1, 2, 0, 2, 3 };

    glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, m_ibo);
    glBufferData(GL_ELEMENT_ARRAY_BUFFER, sizeof(indices), indices, GL_STATIC_DRAW);

    glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, sizeof(MapVertex), (void*)0);
    glEnableVertexAttribArray(0);

    glVertexAttribPointer(1, 2, GL_FLOAT, GL_FALSE, sizeof(MapVertex), (void*)(sizeof(float) * 3));
    glEnableVertexAttribArray(1);

    glBindVertexArray(0);

    return true;
}

bool VWorldMapManager::InitShader()
{
    if (!m_shader.CreateProgram("Resource/Shader/map.vert", "Resource/Shader/map.frag"))
        return false;

    m_viewProjectionLocation = glGetUniformLocation(m_shader.GetProgram(), "u_viewProjection");
    m_textureLocation = glGetUniformLocation(m_shader.GetProgram(), "u_mapTexture");

    return m_viewProjectionLocation != -1 && m_textureLocation != -1;
}

// 타일을 크게 보이는 것만 4장으로 나누며 내려간다 (가까운 곳은 자세히, 먼 곳은 넓은 타일)
void VWorldMapManager::BuildVisibleTiles(CameraManager& camera)
{
    const int32_t kRootZoom        = 6;   // 나누기 시작하는 줌
    const int32_t kMaxZoom         = 19;  // 가장 자세한 줌
    const size_t  kMaxVisibleTiles = 300; // 한 화면에 쓰는 타일 최대 개수
    const double  kSplitRatio      = 1.6; // 타일까지 거리가 타일 한 변의 몇 배보다 가까우면 나눌지

    // 카메라 아래 타일과 둘레 8장에서 시작
    double longitude, latitude;
    WorldToLonLat(glm::dvec2(camera.transform.position), longitude, latitude);
    TileKey center = LonLatToTile(longitude, latitude, kRootZoom);

    std::vector<TileKey> currentTiles; // 지금 줌에서 살펴볼 타일
    std::vector<TileKey> nextTiles;    // 나눠서 다음 줌에서 볼 타일
    for (int32_t y = -1; y <= 1; y++)
        for (int32_t x = -1; x <= 1; x++)
            currentTiles.push_back({ kRootZoom, center.x + x, center.y + y });

    m_visibleTiles.clear();
    const int32_t maxIndex = (1 << kRootZoom) - 1;

    // 줌 단계별로 넓혀 가므로 개수 제한에 걸려도 먼 곳부터 빠지지 않고 덜 자세해질 뿐이다
    while (!currentTiles.empty()) {
        nextTiles.clear();
        for (const TileKey& key : currentTiles) {
            if (key.zoom == kRootZoom && (key.x < 0 || key.y < 0 || key.x > maxIndex || key.y > maxIndex)) continue;

            // 타일을 둘러싼 상자가 화면 밖이면 제외
            double longitudeMin, latitudeMin, longitudeMax, latitudeMax;
            TileBounds(key.zoom, key.x, key.y, longitudeMin, latitudeMin, longitudeMax, latitudeMax);
            BoundingBox box;
            glm::dvec2 corners[4] = { LonLatToWorld(longitudeMin, latitudeMin), LonLatToWorld(longitudeMax, latitudeMin),
                                      LonLatToWorld(longitudeMax, latitudeMax), LonLatToWorld(longitudeMin, latitudeMax) };
            box.minX = box.maxX = corners[0].x;
            box.minY = box.maxY = corners[0].y;
            for (const glm::dvec2& corner : corners) {
                box.minX = std::min(box.minX, corner.x);
                box.maxX = std::max(box.maxX, corner.x);
                box.minY = std::min(box.minY, corner.y);
                box.maxY = std::max(box.maxY, corner.y);
            }
            box.height = 0.0;
            if (camera.GetFrustumState(box) == FrustumState::OUTSIDE) continue;

            // 카메라에서 가까운 타일은 4장으로 나눔
            const glm::dvec3& eye = camera.transform.position;
            double distanceX = std::max({ box.minX - eye.x, 0.0, eye.x - box.maxX });
            double distanceY = std::max({ box.minY - eye.y, 0.0, eye.y - box.maxY });
            double distance  = std::sqrt(distanceX * distanceX + distanceY * distanceY + eye.z * eye.z);
            bool isSplit = key.zoom < kMaxZoom && distance < (box.maxX - box.minX) * kSplitRatio &&
                m_visibleTiles.size() + nextTiles.size() + currentTiles.size() < kMaxVisibleTiles;
            if (!isSplit) { m_visibleTiles.push_back(key); continue; }
            for (int32_t child = 0; child < 4; child++) nextTiles.push_back({ key.zoom + 1, key.x * 2 + (child & 1), key.y * 2 + (child >> 1) });
        }
        std::swap(currentTiles, nextTiles);
    }

    // 아직 못 받은 타일 자리에는 이미 받은 상위 타일을 대신 그린다 (넓은 타일부터 그려 자세한 타일이 위에 오도록 정렬)
    std::unordered_set<TileKey, TileKeyHash> drawTiles;
    for (const TileKey& key : m_visibleTiles)
        for (TileKey drawKey = key; drawKey.zoom >= kRootZoom; drawKey = { drawKey.zoom - 1, drawKey.x >> 1, drawKey.y >> 1 })
            if (m_tiles.find(drawKey) != m_tiles.end()) { drawTiles.insert(drawKey); break; }
    m_drawTiles.assign(drawTiles.begin(), drawTiles.end());
    std::sort(m_drawTiles.begin(), m_drawTiles.end(), [](const TileKey& left, const TileKey& right) { return left.zoom < right.zoom; });

    // 필요한 타일 내려받기 요청
    {
        std::lock_guard<std::mutex> lock(m_downloadMutex);
        m_requiredTiles.clear();
        m_requiredTiles.insert(m_visibleTiles.begin(), m_visibleTiles.end());
    }
    for (const TileKey& key : m_visibleTiles) BuildTile(key.zoom, key.x, key.y);

    RemoveOldTiles();
}

// 오래 안 쓴 타일부터 지워 메모리를 일정하게 유지
void VWorldMapManager::RemoveOldTiles()
{
    m_updateCount++;
    for (const TileKey& key : m_drawTiles) m_tiles[key].lastUsed = m_updateCount;
    if (m_tiles.size() <= kMaxCachedTiles) return;

    std::vector<std::pair<uint64_t, TileKey>> removableTiles; // 이번에 그리지 않는 타일 (마지막으로 쓴 시점, 키)
    for (const auto& [key, tile] : m_tiles)
        if (tile.lastUsed != m_updateCount) removableTiles.push_back({ tile.lastUsed, key });
    std::sort(removableTiles.begin(), removableTiles.end(), [](const auto& left, const auto& right) { return left.first < right.first; });
    for (const auto& [lastUsed, key] : removableTiles) {
        if (m_tiles.size() <= kMaxCachedTiles) break;
        glDeleteTextures(1, &m_tiles[key].texture);
        m_tiles.erase(key);
    }
}

void VWorldMapManager::BuildTile(int32_t zoom, int32_t tileX, int32_t tileY)
{
    TileKey key;
    key.zoom = zoom;
    key.x = tileX;
    key.y = tileY;

    if (m_tiles.find(key) != m_tiles.end())
        return;

    {
        std::lock_guard<std::mutex> lock(m_downloadMutex);

        if (m_loadingTiles.find(key) != m_loadingTiles.end())
            return;

        m_loadingTiles.insert(key);
        m_downloadRequests.push({ key });
    }

    m_downloadCondition.notify_one();
}

bool VWorldMapManager::ProcessDownloadResults()
{
	bool isDownloaded = false;
    while (true)
    {
        VWorldDownloadResult result;

        {
            std::lock_guard<std::mutex> lock(m_downloadMutex);

            if (m_downloadResults.empty())
                break;

            result = std::move(m_downloadResults.front());
            m_downloadResults.pop();

            m_loadingTiles.erase(result.key);
        }

        if (!result.success)
            continue;

        GLuint texture = VWorldTexture::Create(result.imageData);

        if (texture == 0)
            continue;

        double longitudeMin;
        double latitudeMin;
        double longitudeMax;
        double latitudeMax;

        TileBounds(result.key.zoom, result.key.x, result.key.y, longitudeMin, latitudeMin, longitudeMax, latitudeMax);

        VWorldTile tile;

        tile.bottomLeft = LonLatToWorld(longitudeMin, latitudeMin);
        tile.bottomRight = LonLatToWorld(longitudeMax, latitudeMin);
        tile.topRight = LonLatToWorld(longitudeMax, latitudeMax);
        tile.topLeft = LonLatToWorld(longitudeMin, latitudeMax);

        tile.texture = texture;
        tile.lastUsed = m_updateCount;

        m_tiles[result.key] = std::move(tile);
		isDownloaded = true;
    }
	return isDownloaded;
}

void VWorldMapManager::Render(CameraManager& camera)
{
    if (m_drawTiles.empty())
        return;

    glm::mat4 viewProjection = glm::mat4(camera.GetViewProjectionMatrix());

    m_shader.UseProgram();
    glUniformMatrix4fv(m_viewProjectionLocation, 1, GL_FALSE, glm::value_ptr(viewProjection));

    glBindVertexArray(m_vao);

    for (const TileKey& key : m_drawTiles) {
        auto tileIt = m_tiles.find(key);
        if (tileIt == m_tiles.end())
            continue;

        VWorldTile& tile = tileIt->second;

        MapVertex vertices[4] =
        {
            { static_cast<float>(tile.bottomLeft.x),  static_cast<float>(tile.bottomLeft.y),  0.0f, 0.0f, 1.0f },
            { static_cast<float>(tile.bottomRight.x), static_cast<float>(tile.bottomRight.y), 0.0f, 1.0f, 1.0f },
            { static_cast<float>(tile.topRight.x),    static_cast<float>(tile.topRight.y),    0.0f, 1.0f, 0.0f },
            { static_cast<float>(tile.topLeft.x),     static_cast<float>(tile.topLeft.y),     0.0f, 0.0f, 0.0f }
        };

        glBindBuffer(GL_ARRAY_BUFFER, m_vbo);
        glBufferSubData(GL_ARRAY_BUFFER, 0, sizeof(vertices), vertices);

        glActiveTexture(GL_TEXTURE0);
        glBindTexture(GL_TEXTURE_2D, tile.texture);
        glUniform1i(m_textureLocation, 0);

        glDrawElements(GL_TRIANGLES, 6, GL_UNSIGNED_INT, nullptr);
        PerfStats::Get().AddDraw(GL_TRIANGLES, 6);
    }

    glBindVertexArray(0);

    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_2D, 0);
}

// 내려받는 중이거나 화면에 올리기를 기다리는 타일이 없는지
bool VWorldMapManager::IsIdle() const
{
    std::lock_guard<std::mutex> lock(m_downloadMutex);
    return m_loadingTiles.empty() && m_downloadResults.empty();
}

void VWorldMapManager::Shutdown()
{
    {
        std::lock_guard<std::mutex> lock(m_downloadMutex);
        m_stopDownloadThread = true;
    }

    // 모든 대기 중인 스레드 깨우기
    m_downloadCondition.notify_all();

    // 모든 스레드 종료 대기
    for (auto& thread : m_downloadThreads) {
        if (thread.joinable())
            thread.join();
    }
    m_downloadThreads.clear();

    for (auto& [key, tile] : m_tiles) {
        if (tile.texture)
            glDeleteTextures(1, &tile.texture);
    }

    m_tiles.clear();
    m_visibleTiles.clear();
    m_drawTiles.clear();

    if (m_ibo) { glDeleteBuffers(1, &m_ibo); m_ibo = 0; }
    if (m_vbo) { glDeleteBuffers(1, &m_vbo); m_vbo = 0; }
    if (m_vao) { glDeleteVertexArrays(1, &m_vao); m_vao = 0; }

    if (m_shader.GetProgram()) {
        glDeleteProgram(m_shader.GetProgram());
    }
}

void VWorldMapManager::WorldToLonLat(const glm::dvec2& worldPoint, double& longitude, double& latitude)
{
    glm::dvec2 point = worldPoint;

    m_coordinateTransformer.InverseProjection(point);

    longitude = point.x;
    latitude = point.y;
}
glm::dvec2 VWorldMapManager::LonLatToWorld(double longitude, double latitude)
{
    glm::dvec2 point = { longitude, latitude };

    m_coordinateTransformer.Projection(point);

    return point;
}

void VWorldMapManager::TileBounds(int32_t zoom, int32_t tileX, int32_t tileY, double& longitudeMin, double& latitudeMin, double& longitudeMax, double& latitudeMax)
{
    double tileCount = std::ldexp(1.0, zoom);

    longitudeMin = static_cast<double>(tileX) / tileCount * 360.0 - 180.0;
    longitudeMax = static_cast<double>(tileX + 1) / tileCount * 360.0 - 180.0;

    auto tileYToLatitude = [&](double y)
    {
        double mercatorY = glm::pi<double>() * (1.0 - 2.0 * y / tileCount);
        return glm::degrees(std::atan(std::sinh(mercatorY)));
    };

    latitudeMax = tileYToLatitude(tileY);
    latitudeMin = tileYToLatitude(tileY + 1);
}
TileKey VWorldMapManager::LonLatToTile(double longitude, double latitude, int32_t zoom)
{
    double tileCount = std::ldexp(1.0, zoom);
    double latitudeRad = glm::radians(latitude);

    TileKey key;
    key.zoom = zoom;
    key.x = static_cast<int32_t>(std::floor((longitude + 180.0) / 360.0 * tileCount));
    key.y = static_cast<int32_t>(std::floor((1.0 - std::asinh(std::tan(latitudeRad)) / glm::pi<double>()) * 0.5 * tileCount));

    key.x = std::max(0, std::min(key.x, static_cast<int32_t>(tileCount) - 1));
    key.y = std::max(0, std::min(key.y, static_cast<int32_t>(tileCount) - 1));

    return key;
}

void VWorldMapManager::DownloadThread()
{
    while (true)
    {
        VWorldDownloadRequest request;

        {
            std::unique_lock<std::mutex> lock(m_downloadMutex);

            m_downloadCondition.wait(lock, [this]()
            {
                return m_stopDownloadThread || !m_downloadRequests.empty();
            });

            if (m_stopDownloadThread)
                break;

            request = std::move(m_downloadRequests.front());
            m_downloadRequests.pop();

            if (m_requiredTiles.find(request.key) == m_requiredTiles.end())
            {
                m_loadingTiles.erase(request.key);
                continue;
            }
        }

        VWorldDownloadResult result;
        result.key = request.key;

        std::wstring path = L"/req/wmts/1.0.0/" + m_apiKey + L"/Base/" +
            std::to_wstring(request.key.zoom) + L"/" +
            std::to_wstring(request.key.y) + L"/" +
            std::to_wstring(request.key.x) + L".png";

        result.success = VWorldDownloader::Download( L"api.vworld.kr", path, result.imageData);

        {
            std::lock_guard<std::mutex> lock(m_downloadMutex);

            if (m_requiredTiles.find(result.key) == m_requiredTiles.end())
            {
                m_loadingTiles.erase(result.key);
                continue;
            }

            m_downloadResults.push(std::move(result));
        }
    }
}