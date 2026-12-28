#include "pch.h"
#include <algorithm>
#include "CameraManager.h"

// 카메라 초기화
void CameraManager::Init(const BoundingBox& boundingBox, int32_t screenWidth, int32_t screenHeight)
{
    // 카메라 위치 설정 (넣은 파일의 객체가 보이도록 위치 이동)
    double centerX     = (boundingBox.minX + boundingBox.maxX) * 0.5;
    double centerY     = (boundingBox.minY + boundingBox.maxY) * 0.5;
    double maxExtent   = std::max(boundingBox.maxX - boundingBox.minX, boundingBox.maxY - boundingBox.minY);
    
    transform.position = glm::dvec3(centerX, centerY, std::max(maxExtent, 2.0));
    transform.rotation = glm::angleAxis(glm::radians(0.0), glm::dvec3(1, 0, 0));
    m_thirdMovePos     = transform.position;

    aspect = (screenWidth <= 0 || screenHeight <= 0) ? 1.0 : static_cast<double>(screenWidth) / screenHeight;
    UpdateMatrix();
}

// 종횡비 갱신
void CameraManager::UpdateAspect(int32_t screenWidth, int32_t screenHeight)
{
    if (screenWidth <= 0 || screenHeight <= 0) return;

    aspect = static_cast<double>(screenWidth) / screenHeight;
    UpdateMatrix();
}

// 로컬 이동
void CameraManager::MoveLocal(double deltaX, double deltaY)
{
    double speed = abs(transform.position.z) * moveSpeedCorrection;
    if (speed < 1.0f) speed = 1.0f;

    transform.MoveLocal(glm::dvec3(-deltaX * speed, deltaY * speed, 0.0f));
    UpdateMatrix();
}

// 월드 이동
void CameraManager::MoveWorld(double deltaX, double deltaY)
{
    double speed = abs(transform.position.z) * moveSpeedCorrection;
    if (speed < 1.0f) speed = 1.0f;

    transform.MoveWorld(glm::dvec3(-deltaX * speed, deltaY * speed, 0.0f));
    UpdateMatrix();
}

/*
// 특정 지점 기준 3차원 이동
void CameraManager::MoveThird(glm::dvec3& currentPos, glm::dvec3& beforePos)
{
    glm::dvec3 deltaPos = currentPos - beforePos;
    transform.position += deltaPos;
    UpdateMatrix();
}
*/

// 로컬 회전
void CameraManager::RotateLocal(double deltaX, double deltaY, double deltaZ)
{
    double yawDelta   = -deltaX * rotateAngleCorrection;
    double pitchDelta = -deltaY * rotateAngleCorrection;
    double rollDelta  = -deltaZ * rotateAngleCorrection;

    // yaw와 pitch를 한번에 적용
    transform.RotateLocal(yawDelta, pitchDelta, rollDelta);
    UpdateMatrix();
}

// 월드 회전
void CameraManager::RotateWorld(double deltaX, double deltaY, double deltaZ)
{
    double yawDelta   = -deltaX * rotateAngleCorrection;
    double pitchDelta = -deltaY * rotateAngleCorrection;
    double rollDelta  = -deltaZ * rotateAngleCorrection;

    // yaw와 pitch를 한번에 적용
    transform.RotateWorld(yawDelta, pitchDelta, rollDelta);
    UpdateMatrix();
}

// 월드 회전
void CameraManager::RotateFirst(double deltaX, double deltaY, double deltaZ)
{
    double yawDelta   = -deltaX * rotateAngleCorrection;
    double pitchDelta = -deltaY * rotateAngleCorrection;
    double rollDelta  = -deltaZ * rotateAngleCorrection;

    // yaw와 pitch를 한번에 적용
    transform.RotateFirst(yawDelta, pitchDelta, rollDelta);
    UpdateMatrix();
}

// 특정 지점 기준 3차원 회전
void CameraManager::RotateThird(double deltaX, double deltaY, double deltaZ, glm::dvec3& point)
{
    glm::dvec3 currentPos = transform.position;
    glm::dvec3 movePos = point - currentPos;

    double yawDelta   = -deltaX * rotateAngleCorrection;
    double pitchDelta = -deltaY * rotateAngleCorrection;
    double rollDelta  = -deltaZ * rotateAngleCorrection;

    // yaw와 pitch를 한번에 적용
    transform.RotateThird(yawDelta, pitchDelta, point);
    UpdateMatrix();
}

// 위치와 바라보는 방향 직접 지정
void CameraManager::SetPose(const glm::dvec3& position, double headingDeg, double tiltDeg)
{
    transform.position = position;
    transform.rotation = glm::angleAxis(glm::radians(-headingDeg), glm::dvec3(0.0, 0.0, 1.0)) *
                         glm::angleAxis(glm::radians(tiltDeg), glm::dvec3(1.0, 0.0, 0.0));
    UpdateMatrix();
}

// 줌 인 / 줌 아웃
void CameraManager::ZoomLocal(double factor)
{
    double speed = abs(transform.position.z) * zoomSpeedCorrection;
    if (speed < 1.0f) speed = 1.0f;

    transform.MoveLocal(glm::dvec3(0.0f, 0.0f, factor * speed));
    UpdateMatrix();
}

// 줌 인 / 줌 아웃
void CameraManager::ZoomWorld(double factor)
{
    double speed = abs(transform.position.z) * zoomSpeedCorrection;
    if (speed < 1.0f) speed = 1.0f;

    transform.MoveWorld(glm::dvec3(0.0f, 0.0f, factor * speed));
    UpdateMatrix();
}

// 특정 지점 기준 3차원 줌인/줌아웃
void CameraManager::ZoomThird(double factor, glm::dvec3& point)
{
    glm::dvec3 dir = point - transform.position;
    double speed = abs(transform.position.z) * zoomSpeedCorrection;
    if (speed < 1.0f) speed = 1.0f;

    transform.MoveWorld(glm::normalize(dir) * factor * speed);
    UpdateMatrix();
}

// 행렬 갱신
void CameraManager::UpdateMatrix()
{
    double safeAspect = (aspect <= 0.0f) ? 1.0f : aspect;

	if (transform.position.z < 1.1) transform.position.z = 1.1; // 카메라가 지면 아래로 내려가지 않도록 제한

    // 뷰행렬
    glm::dvec3 eye    = transform.position;
    glm::dvec3 target = transform.position + transform.GetForward();
    glm::dvec3 up     = transform.GetUp();
    viewMatrix = glm::lookAt(eye, target, up);

	// 투영행렬 (원근 투영)
    projectionMatrix  = glm::perspective(glm::radians(fov), safeAspect, nearPlane, farPlane);
    
    viewProjectionMatrix = projectionMatrix * viewMatrix;

    ExtractFrustumPlanes(); // 절두체 평면 업데이트
}

// 뷰-프로젝션 행렬에서 6개 평면 추출 (Gribb & Hartmann 방법)
void CameraManager::ExtractFrustumPlanes()
{
    const glm::dmat4& vp = viewProjectionMatrix;

    m_frustumPlanes[0] = { { vp[0][3] + vp[0][0], vp[1][3] + vp[1][0], vp[2][3] + vp[2][0] }, vp[3][3] + vp[3][0] }; // Left   Plane
    m_frustumPlanes[1] = { { vp[0][3] - vp[0][0], vp[1][3] - vp[1][0], vp[2][3] - vp[2][0] }, vp[3][3] - vp[3][0] }; // Right  Plane
    m_frustumPlanes[2] = { { vp[0][3] + vp[0][1], vp[1][3] + vp[1][1], vp[2][3] + vp[2][1] }, vp[3][3] + vp[3][1] }; // Bottom Plane
    m_frustumPlanes[3] = { { vp[0][3] - vp[0][1], vp[1][3] - vp[1][1], vp[2][3] - vp[2][1] }, vp[3][3] - vp[3][1] }; // Top    Plane
    m_frustumPlanes[4] = { { vp[0][3] + vp[0][2], vp[1][3] + vp[1][2], vp[2][3] + vp[2][2] }, vp[3][3] + vp[3][2] }; // Near   Plane
    m_frustumPlanes[5] = { { vp[0][3] - vp[0][2], vp[1][3] - vp[1][2], vp[2][3] - vp[2][2] }, vp[3][3] - vp[3][2] }; // Far    Plane

    // 모든 평면 정규화
    for (int32_t i = 0; i < 6; ++i)
        m_frustumPlanes[i].Normalize();
}

FrustumState CameraManager::GetFrustumState(const BoundingBox& box) const
{
    // 건물 높이까지 포함한 상자로 검사 (바닥 기준이면 화면 아래쪽의 높은 건물이 사라짐)
    glm::dvec3 minP(box.minX, box.minY, std::min(0.0, box.height));
    glm::dvec3 maxP(box.maxX, box.maxY, std::max(0.0, box.height));
    bool allInside = true;

    for (int32_t i = 0; i < 6; ++i) {
        // 평면 방향으로 가장 튀어나온 점 (p-vertex)
        glm::dvec3 p = minP;
        if (m_frustumPlanes[i].normal.x >= 0) p.x = maxP.x;
        if (m_frustumPlanes[i].normal.y >= 0) p.y = maxP.y;
        if (m_frustumPlanes[i].normal.z >= 0) p.z = maxP.z;

        // 평면 반대 방향으로 가장 들어간 점 (n-vertex)
        glm::dvec3 n = maxP;
        if (m_frustumPlanes[i].normal.x >= 0) n.x = minP.x;
        if (m_frustumPlanes[i].normal.y >= 0) n.y = minP.y;
        if (m_frustumPlanes[i].normal.z >= 0) n.z = minP.z;

        // p-vertex가 밖이면 완전히 밖 (OUTSIDE)
        if (glm::dot(m_frustumPlanes[i].normal, p) + m_frustumPlanes[i].distance < 0) {
            return FrustumState::OUTSIDE;
        }

        // n-vertex가 밖이면 완전히 포함된 것은 아님 (걸쳐있음)
        if (glm::dot(m_frustumPlanes[i].normal, n) + m_frustumPlanes[i].distance < 0) {
            allInside = false;
        }
    }

    return allInside ? FrustumState::INSIDE : FrustumState::INTERSECT;
}