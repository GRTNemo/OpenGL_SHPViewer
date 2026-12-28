#include <pch.h>
#include <execution>
#include "MeshManager.h"
#include "FeatureObject.h"
#include "QuadTree.h"
#include "Layer.h"
#include "TimeDebug.h"

#include "Map/VWorldDownloader.h"

bool MeshManager::InitRenderMesh()
{
	UploadBuffer(m_polygonVAO, m_polygonVBO, nullptr);
	glGenBuffers(1, &m_visibleIBO);

	BuildMesh();
	BuildFakeMeshes();

	return true;
}

void MeshManager::UploadBuffer(GLuint& vao, GLuint& vbo, GLuint* ibo)
{
	glGenVertexArrays(1, &vao);			// vao 생성(id를 1개 생성해서 변수에 담기)
	glGenBuffers(1, &vbo);				// vbo id 1개 생성
	glBindVertexArray(vao);				// 조작할 vao 등록
	glBindBuffer(GL_ARRAY_BUFFER, vbo);	// 조작할 vbo 등록

	// location 0: position (vec3)
	glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, sizeof(Vertex), (void*)0); // GPU에게 데이터 구조(Vertex) 전달
	glEnableVertexAttribArray(0);		// 방금 세팅한 슬롯(0번)을 활성화

	// location 1: color (vec4)
	glVertexAttribPointer(1, 4, GL_UNSIGNED_BYTE, GL_TRUE, sizeof(Vertex), (void*)(sizeof(float) * 3));
	glEnableVertexAttribArray(1);

	if (ibo) { // ibo가 있는 경우
		glGenBuffers(1, ibo); // ibo id 1개 생성
		glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, *ibo); // 조작할 ibo 등록
	}

	glBindVertexArray(0); // vao 등록 해제
}

// GPU 리소스 해제
void MeshManager::Shutdown()
{
	if (m_visibleIBO) { glDeleteBuffers     (1, &m_visibleIBO); m_visibleIBO = 0; }
	if (m_polygonVBO) { glDeleteBuffers     (1, &m_polygonVBO); m_polygonVBO = 0; }
	if (m_polygonVAO) { glDeleteVertexArrays(1, &m_polygonVAO); m_polygonVAO = 0; }
}


// 메쉬 빌드 진입점, 파일이 열리면 실행
void MeshManager::BuildMesh()
{
	auto meshBuildStart = std::chrono::steady_clock::now();

	// 모든 멤버 클리어
	m_polygonVertices.clear();
	m_polygonIndices.clear();
	m_polygonDrawInfos.clear();
	m_lineIndices.clear();
	m_lineDrawInfos.clear();
	m_unusedVertices = 0;
	m_fakeBaseSize   = 0; // 정점 번호가 모두 바뀌므로 묶음 도형도 전체를 다시 만들어야 함

	switch (m_layer.m_shapeType) {
	case 1: BuildPointMesh();    break;
	case 3: {
		auto lineMeshBuildStart = std::chrono::steady_clock::now();
		BuildPolyLineMesh();
		PrintElapsedTime(L"Build Line Mesh", lineMeshBuildStart);
		break; // 선 정점/인덱스 빌드, 선을 직사각형의 폴리곤으로 만들어 너비를 설정
	}
	case 5: {
		auto polygonMeshBuildStart = std::chrono::steady_clock::now();
		BuildPolygonMesh();
		PrintElapsedTime(L"Build Polygon Mesh", polygonMeshBuildStart);
		break; // 면 정점/인덱스 빌드
	}
	}

	// 기본 색상 적용 (레벨 색상 OFF 상태)
	ApplyLevelColors(false);

	// GPU 업로드  VBO 하나에 모든 정점
	
	auto meshUploadStart = std::chrono::steady_clock::now();
	glBindVertexArray(m_polygonVAO);
	glBindBuffer(GL_ARRAY_BUFFER, m_polygonVBO);
	glBufferData(GL_ARRAY_BUFFER, sizeof(Vertex) * m_polygonVertices.size(), m_polygonVertices.data(), GL_DYNAMIC_DRAW);
	glBindVertexArray(0);
	PrintElapsedTime(L"Mesh GPU 업로드", meshUploadStart);

	// GPU 업로드 완료, CPU 사본 해제 (더 이상 안 쓰임)
	//m_polygonVertices.shrink_to_fit();
	//m_polygonIndices.shrink_to_fit();
	//m_lineIndices.shrink_to_fit();

	PrintElapsedTime(L"BuildMesh 전체", meshBuildStart);
}

void MeshManager::BuildPointMesh()
{
	int32_t pointCount = static_cast<int32_t>(m_layer.pointObjects.size());
	m_polygonDrawInfos.resize(pointCount);
	m_lineDrawInfos.resize(pointCount);
	m_polygonVertices.reserve(pointCount * 12);
	m_polygonIndices.reserve(pointCount * 12);
	m_lineIndices.reserve(pointCount * 12);

	if (pointCount == 0) return;

	double radian = 10.0;
	glm::dvec2 dir[12] = {
		{ 1.0,  0.0}, { 0.866,  0.5},   { 0.5,    0.866},
		{ 0.0,  1.0}, {-0.5,    0.866}, {-0.866,  0.5},
		{-1.0,  0.0}, {-0.866, -0.5},   {-0.5,   -0.866},
		{ 0.0, -1.0}, { 0.5,   -0.866}, { 0.866, -0.5}
	};

	for (int32_t dataId = 0; dataId < pointCount; dataId++) {
		PointObject& pointObj = m_layer.pointObjects[dataId];
		uint32_t polygonVertStart = (uint32_t)m_polygonVertices.size();
		uint32_t polygonIndexStart = (uint32_t)m_polygonIndices.size();
		uint32_t lineIndexStart = (uint32_t)m_lineIndices.size();

		for (int32_t angle = 0; angle < 12; angle++) {
			glm::dvec2 point = pointObj.point + dir[angle] * m_layer.m_objSize;
			m_polygonVertices.push_back({ static_cast<float>(point.x), static_cast<float>(point.y), 10.0, 200, 200, 200, 255 });
		}
		for (int32_t indicesNum = 0; indicesNum < 10; indicesNum++) {
			m_polygonIndices.push_back({ polygonVertStart });
			m_polygonIndices.push_back({ polygonVertStart + indicesNum + 1 });
			m_polygonIndices.push_back({ polygonVertStart + indicesNum + 2 });
		}
		for (int32_t indicesNum = 0; indicesNum < 11; indicesNum++) {
			m_lineIndices.push_back({ polygonVertStart + indicesNum });
			m_lineIndices.push_back({ polygonVertStart + indicesNum + 1 });
		}
		m_lineIndices.push_back({ polygonVertStart + 11 });
		m_lineIndices.push_back({ polygonVertStart });

		uint32_t polygonVertCount  = (uint32_t)m_polygonVertices.size() - polygonVertStart;
		uint32_t polygonIndexCount = (uint32_t)m_polygonIndices.size()  - polygonIndexStart;
		uint32_t lineIndexCount    = (uint32_t)m_lineIndices.size()     - lineIndexStart;

		m_polygonDrawInfos[dataId] = { polygonIndexStart, polygonIndexCount, polygonVertStart, polygonVertCount };
		m_lineDrawInfos[dataId]    = { lineIndexStart, lineIndexCount, 0, 0 };
	}
}


// 선(너비를 부여해 직사각형으로) 빌드
void MeshManager::BuildPolyLineMesh()
{
	int32_t polyLineCount = static_cast<int32_t>(m_layer.polyLineObjects.size());
	m_polygonDrawInfos.resize(polyLineCount);
	m_lineDrawInfos.resize(polyLineCount);
	if (polyLineCount == 0) return;

	// 등고선이면 TIN으로 빌드하고 종료
	/*
	if (m_layer.m_isContour) {
		BuildContourTINMesh();
		return;
	}
	*/

	// 사이즈 할당
	size_t totalSegmentCount = 0;
	for (const PolyObject& polyLine : m_layer.polyLineObjects) {
		for (size_t partNum = 0; partNum < polyLine.parts.size(); partNum++) {
			size_t startPoint = polyLine.parts[partNum];
			size_t endPoint = (partNum + 1 < polyLine.parts.size()) ? polyLine.parts[partNum + 1] : polyLine.points.size();

			if (endPoint > startPoint + 1) totalSegmentCount += endPoint - startPoint - 1;
		}
	}
	m_polygonVertices.reserve(totalSegmentCount * 2);
	m_polygonIndices.reserve(totalSegmentCount * 6);
	m_lineIndices.reserve(totalSegmentCount * 4);



	std::vector<glm::dvec2> subPointsBuffer;
	subPointsBuffer.reserve(100000);

	
	for (int32_t dataId = 0; dataId < m_layer.polyLineObjects.size(); dataId++) {
		PolyObject& polyLine = m_layer.polyLineObjects[dataId];
		uint32_t polygonVertStart = (uint32_t)m_polygonVertices.size();
		uint32_t polygonIndexStart = (uint32_t)m_polygonIndices.size();
		uint32_t lineIndexStart = (uint32_t)m_lineIndices.size();

		for (size_t partNum = 0; partNum < polyLine.parts.size(); partNum++) {
			int32_t startPoint = polyLine.parts[partNum];
			int32_t endPoint = (partNum + 1 < polyLine.parts.size()) ? polyLine.parts[partNum + 1] : static_cast<int32_t>(polyLine.points.size());
			int32_t pointCount = endPoint - startPoint;

			if (pointCount < 2) continue; // 점이 2개 미만이면 선 생성 불가

			uint32_t partBaseVertIdx = (uint32_t)m_polygonVertices.size();



			auto rdpStart = std::chrono::steady_clock::now();
			// 1. 만들어둔 버퍼에 값만 덮어씌움 (메모리 재할당 발생 안 함)
			subPointsBuffer.assign(polyLine.points.begin() + startPoint, polyLine.points.begin() + endPoint);

			// 2. 버퍼를 RDP에 전달
			std::vector<glm::dvec2> points;
			if (m_layer.m_isContour) points = RamerDouglasPeucker(subPointsBuffer);
			else                     points = subPointsBuffer; // 등고선이 아니면 RDP 생략

			points.erase(std::unique(points.begin(), points.end()), points.end()); // 이어진 같은 점은 방향을 구할 수 없어 하나만 남김
			int32_t pointsCount = static_cast<int32_t>(points.size());
			if (pointsCount < 2) continue; // 간략화 후 점이 2개 미만이면 스킵


			// 두께있는 라인을 폴리곤으로 표현 
			// 선분들의 방향(정규화) 벡터를 미리 캐싱해둠 (루프 내 중복 sqrt 연산 제거)
			std::vector<glm::dvec2> segmentDirs(pointsCount - 1);
			for (int32_t j = 0; j < pointsCount - 1; ++j)
				segmentDirs[j] = glm::normalize(points[j + 1] - points[j]);
			

			// 3. 줄어든 점 개수(pointsCount)와 간략화된 배열(points)을 기준으로 루프 순회
			for (int32_t i = 0; i < pointsCount; i++) {
				glm::dvec2 currPt = points[i];

				glm::dvec2 normal(0.0);

				if (i == 0) {
					glm::dvec2 dir = segmentDirs[0];
					normal = glm::dvec2(-dir.y, dir.x);
				}
				else if (i == pointsCount - 1) {
					glm::dvec2 dir = segmentDirs[i - 1];
					normal = glm::dvec2(-dir.y, dir.x);
				}
				else {
					glm::dvec2 dirPrev = segmentDirs[i - 1];
					glm::dvec2 dirNext = segmentDirs[i];

					glm::dvec2 normPrev(-dirPrev.y, dirPrev.x);
					glm::dvec2 normNext(-dirNext.y, dirNext.x);

					glm::dvec2 normSum = normPrev + normNext;
					normal = glm::length(normSum) > 1e-6 ? glm::normalize(normSum) : normPrev; // 온 길을 그대로 되돌아가면 앞 선분을 따름
				}

				glm::dvec2 widthValue = normal * m_layer.m_objSize;
				glm::dvec2 ptLeft = currPt + widthValue;
				glm::dvec2 ptRight = currPt - widthValue;

				// 해당 점에서의 좌/우 버텍스 추가
				m_polygonVertices.push_back({ (float)ptLeft.x,  (float)ptLeft.y,  (float)polyLine.mbrBox.height, 200, 200, 50, 255 });
				m_polygonVertices.push_back({ (float)ptRight.x, (float)ptRight.y, (float)polyLine.mbrBox.height, 200, 200, 50, 255 });

				// 사각형 및 라인 인덱스 구성
				if (i > 0) {
					uint32_t prevLeft = partBaseVertIdx + (i - 1) * 2;
					uint32_t prevRight = partBaseVertIdx + (i - 1) * 2 + 1;
					uint32_t currLeft = partBaseVertIdx + i * 2;
					uint32_t currRight = partBaseVertIdx + i * 2 + 1;

					// 사각형 면 (삼각형 2개)
					m_polygonIndices.push_back(prevLeft);
					m_polygonIndices.push_back(prevRight);
					m_polygonIndices.push_back(currLeft);
					m_polygonIndices.push_back(prevRight);
					m_polygonIndices.push_back(currRight);
					m_polygonIndices.push_back(currLeft);

					// 외각 라인 (좌측 선, 우측 선)
					m_lineIndices.push_back(prevLeft);
					m_lineIndices.push_back(currLeft);
					m_lineIndices.push_back(prevRight);
					m_lineIndices.push_back(currRight);
				}
			}

		}

		uint32_t polygonVertCount = (uint32_t)m_polygonVertices.size() - polygonVertStart;
		uint32_t polygonIndexCount = (uint32_t)m_polygonIndices.size() - polygonIndexStart;
		uint32_t lineIndexCount = (uint32_t)m_lineIndices.size() - lineIndexStart;

		m_polygonDrawInfos[dataId] = { polygonIndexStart, polygonIndexCount, polygonVertStart, polygonVertCount };
		m_lineDrawInfos[dataId] = { lineIndexStart, lineIndexCount, 0, 0 };
	}

}

/*
void MeshManager::BuildContourTINMesh()
{
	const int32_t polyLineCount = static_cast<int32_t>(m_layer.polyLineObjects.size());

	// (x,y,z) 수집 z는 등고선 고도
	std::vector<glm::dvec3> rawPoints;
	rawPoints.reserve(100000);

	std::vector<glm::dvec2> subPointsBuffer;
	subPointsBuffer.reserve(100000);

	int64_t rdpTotalMicroseconds = 0;

	for (int32_t dataId = 0; dataId < polyLineCount; ++dataId) {
		PolyObject& polyLine = m_layer.polyLineObjects[dataId];
		const double elev = polyLine.mbrBox.height; // QuadTree InsertData -> SetHeight(cont) 반영

		for (size_t partNum = 0; partNum < polyLine.parts.size(); ++partNum) {
			const int32_t startPoint = polyLine.parts[partNum];
			const int32_t endPoint = (partNum + 1 < polyLine.parts.size())
				? polyLine.parts[partNum + 1]
				: static_cast<int32_t>(polyLine.points.size());
			if (endPoint - startPoint < 2) continue;

			auto rdpStart = std::chrono::steady_clock::now();
			subPointsBuffer.assign(
				polyLine.points.begin() + startPoint,
				polyLine.points.begin() + endPoint);
			std::vector<glm::dvec2> points = RamerDouglasPeucker(subPointsBuffer);
			rdpTotalMicroseconds += static_cast<int64_t>(
				std::chrono::duration_cast<std::chrono::microseconds>(
					std::chrono::steady_clock::now() - rdpStart).count());

			for (const auto& p : points)
				rawPoints.push_back({ p.x, p.y, elev });
		}
	}

	// XY 기준 중복 제거 (정렬 후 동일 좌표 병합)
	std::vector<glm::dvec3> tinPoints;
	tinPoints.reserve(rawPoints.size());
	{
		struct PointIndex { double x, y, z; };
		std::vector<PointIndex> sortPts;
		sortPts.reserve(rawPoints.size());
		for (const auto& p : rawPoints)
			sortPts.push_back({ p.x, p.y, p.z });

		std::sort(sortPts.begin(), sortPts.end(), [](const PointIndex& a, const PointIndex& b) {
			return (a.x != b.x) ? a.x < b.x : a.y < b.y;
		});

		for (size_t i = 0; i < sortPts.size(); ++i) {
			if (i > 0 && sortPts[i].x == sortPts[i - 1].x && sortPts[i].y == sortPts[i - 1].y)
				continue; // 같은 XY면 먼저 나온 고도 유지
			tinPoints.push_back({ sortPts[i].x, sortPts[i].y, sortPts[i].z });
		}
	}

	m_polygonVertices.clear();
	m_polygonIndices.clear();
	m_lineIndices.clear();

	auto clearDrawInfos = [&]() {
		for (int32_t i = 0; i < polyLineCount; ++i) {
			m_polygonDrawInfos[i] = { 0, 0, 0, 0 };
			m_lineDrawInfos[i] = { 0, 0, 0, 0 };
		}
	};

	if (tinPoints.size() < 3) {
		clearDrawInfos();
		return;
	}

	// CDT 입력용 2D 점
	std::vector<glm::dvec2> pts2d(tinPoints.size());
	for (size_t i = 0; i < tinPoints.size(); ++i)
		pts2d[i] = { tinPoints[i].x, tinPoints[i].y };

	std::vector<uint32_t> triIndices = m_triangulate.TriangulatePointsDelaunay(pts2d);
	if (triIndices.size() < 3) {
		clearDrawInfos();
		return;
	}

	// 버텍스 (Z = 등고선 고도)
	m_polygonVertices.reserve(tinPoints.size());
	for (const auto& p : tinPoints) {
		m_polygonVertices.push_back({
			static_cast<float>(p.x),
			static_cast<float>(p.y),
			static_cast<float>(p.z),
			160, 180, 140, 255
			});
	}
	m_polygonIndices = std::move(triIndices);

	const uint32_t vertCount = static_cast<uint32_t>(m_polygonVertices.size());
	const uint32_t indexCount = static_cast<uint32_t>(m_polygonIndices.size());

	// TIN은 레이어당 1메쉬 → dataId 0에만 할당 (중복 draw 방지)
	for (int32_t i = 0; i < polyLineCount; ++i) {
		if (i == 0)
			m_polygonDrawInfos[i] = { 0, indexCount, 0, vertCount };
		else
			m_polygonDrawInfos[i] = { 0, 0, 0, 0 };
		m_lineDrawInfos[i] = { 0, 0, 0, 0 };
	}

	TCHAR debugText[256];
	_stprintf_s(debugText, _T("[TIME] Contour RDP: %.3f ms | TIN V=%u T=%u\n"),
		rdpTotalMicroseconds / 1000.0, vertCount, indexCount / 3);
	OutputDebugString(debugText);
}
*/

// 객체 하나의 지붕과 벽을 정점·인덱스 배열 끝에 붙이고 위치를 적어 둠
void MeshManager::AppendPolygon(int32_t dataId, const std::vector<glm::dvec2>& roofVertices, const std::vector<uint32_t>& roofIndices)
{
	PolyObject& polygon = m_layer.polygonObjects[dataId];
	uint32_t polygonIndexStart = (uint32_t)m_polygonIndices.size();
	uint32_t polygonVertStart  = (uint32_t)m_polygonVertices.size();
	uint32_t lineIndexStart    = (uint32_t)m_lineIndices.size();

	if (polygon.isDeleted || roofVertices.size() < 3 || roofIndices.empty()) {
		m_polygonDrawInfos[dataId] = { polygonIndexStart, 0, polygonVertStart, 0 };
		m_lineDrawInfos[dataId] = { lineIndexStart, 0, 0, 0 };
		return;
	}

	// 지붕 정점
	uint32_t roofVertexBase = (uint32_t)m_polygonVertices.size();
	for (const auto& point : roofVertices)
		m_polygonVertices.push_back({ (float)point.x, (float)point.y, (float)polygon.mbrBox.height, 190, 190, 220, 255 });

	for (uint32_t index : roofIndices)
		m_polygonIndices.push_back(roofVertexBase + index);

	// 벽 정점 + 라인 인덱스 동시 빌드
	size_t partCount = polygon.parts.size();
	for (size_t partNum = 0; partNum < partCount; partNum++) {
		size_t startPoint = polygon.parts[partNum];
		size_t endPoint = (partNum + 1 < partCount) ? polygon.parts[partNum + 1] : polygon.points.size();
		if (endPoint <= startPoint + 1) continue;

		// SHP ring 닫힘점 제거
		size_t wallEnd = endPoint;
		if (wallEnd > startPoint + 1 && polygon.points[wallEnd - 1].x == polygon.points[startPoint].x && polygon.points[wallEnd - 1].y == polygon.points[startPoint].y) wallEnd--;
		if (wallEnd <= startPoint + 1) continue;

		size_t ringSize = wallEnd - startPoint;
		for (size_t ringNum = 0; ringNum < ringSize; ringNum++) {
			size_t index0 = startPoint + ringNum;
			size_t index1 = startPoint + (ringNum + 1) % ringSize;

			// 정점 저장
			const glm::vec2& point0 = static_cast<glm::vec2>(polygon.points[index0]);
			const glm::vec2& point1 = static_cast<glm::vec2>(polygon.points[index1]);
			float height = static_cast<float>(polygon.mbrBox.height);

			// 인덱스 저장
			uint32_t wallBottom0 = (uint32_t)m_polygonVertices.size();
			uint32_t wallBottom1 = wallBottom0 + 1;
			uint32_t wallTop0 = wallBottom0 + 2;
			uint32_t wallTop1 = wallBottom0 + 3;

			// 정점
			m_polygonVertices.push_back({ point0.x, point0.y, 0.0f,   100, 100, 120, 255 });
			m_polygonVertices.push_back({ point1.x, point1.y, 0.0f,   100, 100, 120, 255 });
			m_polygonVertices.push_back({ point0.x, point0.y, height, 160, 160, 180, 255 });
			m_polygonVertices.push_back({ point1.x, point1.y, height, 160, 160, 180, 255 });

			// 벽면: 삼각형 2개
			m_polygonIndices.push_back(wallBottom0);
			m_polygonIndices.push_back(wallTop0);
			m_polygonIndices.push_back(wallTop1);
			m_polygonIndices.push_back(wallBottom0);
			m_polygonIndices.push_back(wallTop1);
			m_polygonIndices.push_back(wallBottom1);

			// 라인: 벽 상단 모서리(지붕 높이)와 벽 하단 모서리
			m_lineIndices.push_back(wallTop0);    // 상단 수평선: wallTop0 → wallTop1
			m_lineIndices.push_back(wallTop1);
			m_lineIndices.push_back(wallBottom0); // 수직선: wallBottom0 → wallTop0
			m_lineIndices.push_back(wallTop0);
		}
	}

	uint32_t polygonIndexCount = static_cast<uint32_t>(m_polygonIndices.size())  - polygonIndexStart;
	uint32_t polygonVertCount  = static_cast<uint32_t>(m_polygonVertices.size()) - polygonVertStart;
	uint32_t lineIndexCount    = static_cast<uint32_t>(m_lineIndices.size())     - lineIndexStart;

	m_polygonDrawInfos[dataId] = { polygonIndexStart, polygonIndexCount, polygonVertStart, polygonVertCount };
	m_lineDrawInfos[dataId] = { lineIndexStart, lineIndexCount, 0, 0 };
}

// 편집한 객체 하나만 다시 삼각분할. 레이어 전체를 다시 만드는 BuildMesh를 대신함
void MeshManager::UpdatePolygon(int32_t dataId)
{
	const int32_t oldCount = static_cast<int32_t>(m_polygonDrawInfos.size());

	// 버려진 정점이 많이 쌓이면 전체를 정리
	if (m_layer.m_shapeType != 5 || dataId < 0 || dataId > oldCount || m_unusedVertices > m_polygonVertices.size() / 4) {
		const bool isLevelColor = m_isLevelColor;
		BuildMesh();
		if (isLevelColor) ApplyLevelColors(true);
		return;
	}

	if (dataId == oldCount) { m_polygonDrawInfos.push_back({}); m_lineDrawInfos.push_back({}); } // 새로 만든 객체
	const DrawInfo oldPolygon = m_polygonDrawInfos[dataId]; // 쓰던 자리
	const DrawInfo oldLine    = m_lineDrawInfos[dataId];

	// 새로 삼각분할해 배열 끝에 붙임
	std::vector<glm::dvec2> roofVertices;
	std::vector<uint32_t>   roofIndices = m_triangulate.TriangulatePolygonCDT(m_layer.polygonObjects[dataId], roofVertices);
	AppendPolygon(dataId, roofVertices, roofIndices);

	DrawInfo& polygon = m_polygonDrawInfos[dataId];
	DrawInfo& line    = m_lineDrawInfos[dataId];

	const bool isFit = polygon.vertexCount <= oldPolygon.vertexCount &&
		polygon.indexCount <= oldPolygon.indexCount && line.indexCount <= oldLine.indexCount;
	if (isFit) { // 쓰던 자리에 들어가면 그 자리에 덮어씀
		const uint32_t shift = polygon.vertexOffset - oldPolygon.vertexOffset; // 정점 번호에서 뺄 값
		std::copy_n(m_polygonVertices.begin() + polygon.vertexOffset, polygon.vertexCount, m_polygonVertices.begin() + oldPolygon.vertexOffset);
		for (uint32_t i = 0; i < polygon.indexCount; i++) m_polygonIndices[oldPolygon.indexOffset + i] = m_polygonIndices[polygon.indexOffset + i] - shift;
		for (uint32_t i = 0; i < line.indexCount; i++)    m_lineIndices[oldLine.indexOffset + i]       = m_lineIndices[line.indexOffset + i] - shift;
		m_polygonVertices.resize(polygon.vertexOffset);
		m_polygonIndices.resize(polygon.indexOffset);
		m_lineIndices.resize(line.indexOffset);
		polygon.vertexOffset = oldPolygon.vertexOffset;
		polygon.indexOffset  = oldPolygon.indexOffset;
		line.indexOffset     = oldLine.indexOffset;
	}
	else m_unusedVertices += oldPolygon.vertexCount;
	ColorPolygon(dataId, m_isLevelColor);

	// 바뀐 정점을 GPU에 올림
	glBindBuffer(GL_ARRAY_BUFFER, m_polygonVBO);
	if (isFit)
		glBufferSubData(GL_ARRAY_BUFFER, sizeof(Vertex) * polygon.vertexOffset, sizeof(Vertex) * polygon.vertexCount,
			m_polygonVertices.data() + polygon.vertexOffset);
	else glBufferData(GL_ARRAY_BUFFER, sizeof(Vertex) * m_polygonVertices.size(), m_polygonVertices.data(), GL_DYNAMIC_DRAW);
	glBindBuffer(GL_ARRAY_BUFFER, 0);
	if (m_isLevelColor) ApplyLevelColors(true); // 쿼드트리가 바뀌면서 다른 객체의 레벨도 달라질 수 있음
}

// 면(지붕 + 벽) 메쉬 빌드. 폴리곤 객체만 대상
void MeshManager::BuildPolygonMesh()
{
	int32_t polygonCount = static_cast<int32_t>(m_layer.polygonObjects.size());
	m_polygonDrawInfos.resize(polygonCount);
	m_lineDrawInfos.resize(polygonCount);
	if (polygonCount == 0) return;

	// 삼각분할
	struct TriResult {
		std::vector<glm::dvec2> vertices;
		std::vector<uint32_t>   indices;
	};
	std::vector<TriResult> results(polygonCount);
	std::vector<int> indexArray(polygonCount);


	auto cdtStart = std::chrono::high_resolution_clock::now();

	// 병렬 CDT
	std::iota(indexArray.begin(), indexArray.end(), 0);
	std::for_each(std::execution::par, indexArray.begin(), indexArray.end(), [&](int dataId) {
		results[dataId].indices = m_triangulate.TriangulatePolygonCDT(m_layer.polygonObjects[dataId], results[dataId].vertices);
	});

	auto cdtEnd = std::chrono::high_resolution_clock::now();
	OutputDebugStringA(("[TIME] CDT 삼각분할 : " + std::to_string(std::chrono::duration<double, std::milli>(cdtEnd - cdtStart).count()) + " ms\n").c_str());


	// 루프 돌기 전 밖에서 한 번에 계산
	size_t totalVerts = 0;
	size_t totalPolygonIndices = 0;
	size_t totalLineIndices = 0;

	for (int32_t i = 0; i < polygonCount; i++) {
		if (m_layer.polygonObjects[i].isDeleted) continue;

		const auto& poly = m_layer.polygonObjects[i];

		// 1. 지붕 정점 및 인덱스 수
		totalVerts += results[i].vertices.size();
		totalPolygonIndices += results[i].indices.size();

		// 2. 벽면 정점 수: 점 1개당 선분 1개라고 가정 시, 선분당 정점 4개 추가
		totalVerts += poly.points.size() * 4;

		// 3. 벽면 면 인덱스 수: 선분 1개당 삼각형 2개 = 인덱스 6개 추가
		totalPolygonIndices += poly.points.size() * 6;

		// 4. 벽면 라인 인덱스 수: 선분 1개당 선 2개 = 인덱스 4개 추가
		totalLineIndices += poly.points.size() * 4;
	}
	m_polygonVertices.reserve(totalVerts);
	m_polygonIndices.reserve(totalPolygonIndices);
	m_lineIndices.reserve(totalLineIndices);

	// shp에서 받아온 정점을 렌더링하기 위한 형태로 저장하기
	for (int32_t dataId = 0; dataId < polygonCount; dataId++) {
		AppendPolygon(dataId, results[dataId].vertices, results[dataId].indices);
	}

	auto assembleEnd = std::chrono::high_resolution_clock::now();
	OutputDebugStringA(("[TIME] 정점/인덱스 조립(순차) : " + std::to_string(std::chrono::duration<double, std::milli>(assembleEnd - cdtEnd).count()) + " ms\n").c_str());

}

// 트리 빌드 후 각 노드의 LOD 메쉬 생성
void MeshManager::BuildFakeMeshes(int32_t editedId)
{
	if (m_layer.m_shapeType != 5) return;

	// 쿼드트리를 새로 만들었거나 버려진 인덱스가 많으면 전체를 다시 만듦
	const bool isAll = editedId < 0 || m_fakeBaseSize == 0 || m_quadTree.m_nodes[0].m_lodSignature == 0 || m_fakeIndices.size() > m_fakeBaseSize * 2;
	if (isAll) {
		m_fakeIndices.clear();
		for (QuadTreeNode& node : m_quadTree.m_nodes) node.m_lodSignature = 0;
	}
	// 루트 노드부터 재귀적으로 가상 객체 생성 (자식 노드가 없으면 객체 외곽선으로, 있으면 자식 노드의 외곽선으로)
	BuildConvexHullNode(m_quadTree.m_nodes[0], editedId);
	if (isAll) {
		m_fakeIndices.shrink_to_fit();
		m_fakeBaseSize = m_fakeIndices.size();
	}
}

// hull 계산에 쓸 점: 좌표 + m_polygonVertices에서의 원래 인덱스
struct HullPoint {
	double   x, y;
	uint32_t originalIndex; // m_polygonVertices 인덱스
};

bool ComparePointXY(const HullPoint& a, const HullPoint& b) {
	return a.x < b.x || (a.x == b.x && a.y < b.y);
}

// 노드의 객체 중심점들을 이용한 가상 객체 생성, 폴리곤일때만
bool MeshManager::BuildConvexHullNode(QuadTreeNode& node, int32_t editedId)
{
	std::vector<HullPoint> inputPoints;
	bool isLeaf = (node.m_childNodes[0] == -1 && node.m_childNodes[1] == -1 && node.m_childNodes[2] == -1 && node.m_childNodes[3] == -1); // 리프노드인지 여부

	if (isLeaf) { // 객체가 3개 이하이면 생략
		uint64_t signature = 14695981039346656037ull; // 객체 번호 목록의 해시(FNV-1a)
		bool hasEdited = false; // 편집한 객체가 이 노드에 있는지
		for (int32_t objectId : node.m_objectIds) {
			signature = (signature ^ static_cast<uint32_t>(objectId)) * 1099511628211ull;
			hasEdited |= objectId == editedId;
		}
		if (node.m_lodSignature == signature && !hasEdited) return false;
		node.m_lodSignature = signature;

		if (node.m_objectIds.size() < 3) {
			node.m_lodVertexOffset = -1;
			node.m_lodIndexOffset = -1;
			node.m_lodVertexCount = 0;
			node.m_lodIndexCount = 0;
			return true;
		}
		inputPoints.reserve(node.m_objectIds.size());

		for (int32_t objectId : node.m_objectIds) { // 정점 수집
			if (objectId >= static_cast<int32_t>(m_polygonDrawInfos.size())) continue;

			const DrawInfo& info = m_polygonDrawInfos[objectId];
			if (info.vertexCount == 0) continue;

			// 지붕 정점만 수집
			for (uint32_t num = info.vertexOffset; num < info.vertexOffset + info.vertexCount; num++) {
				const Vertex& vertex = m_polygonVertices[num];

				if (vertex.z < 0.05f) continue;
				inputPoints.push_back({ vertex.x, vertex.y, num });
			}
		}
	}
	else {
		// 내부 노드: 자식 먼저 재귀
		bool isChanged = node.m_lodSignature != 1; // 1: 자식이 있는 노드
		for (int32_t childIdx = 0; childIdx < 4; childIdx++) {
			int32_t childNodeId = node.m_childNodes[childIdx];
			if (childNodeId == -1) continue;
			isChanged |= BuildConvexHullNode(m_quadTree.m_nodes[childNodeId], editedId);
		}
		if (!isChanged) return false;
		node.m_lodSignature = 1;

		// 자식 hull이 참조하는 m_lodIndices 슬롯에서 원래 정점 인덱스 수집
		for (int32_t childIdx = 0; childIdx < 4; childIdx++) {
			int32_t childNodeId = node.m_childNodes[childIdx];
			if (childNodeId == -1) continue;
			const QuadTreeNode& child = m_quadTree.m_nodes[childNodeId];
			if (child.m_lodIndexCount == 0) continue;

			for (uint32_t i = child.m_lodVertexOffset;
				i < child.m_lodVertexOffset + child.m_lodVertexCount; i++) {
				uint32_t polygonVertexIndex = m_fakeIndices[i]; // 원래 폴리곤 정점 인덱스
				const Vertex& v = m_polygonVertices[polygonVertexIndex];
				inputPoints.push_back({ v.x, v.y, polygonVertexIndex });
			}
		}

		if (inputPoints.size() < 3) {
			node.m_lodVertexOffset = -1; node.m_lodIndexOffset = -1;
			node.m_lodVertexCount = 0;  node.m_lodIndexCount = 0;
			return true;
		}
	}

	// 정렬 (x, 그다음 y)
	std::sort(inputPoints.begin(), inputPoints.end(), ComparePointXY);

	// 로컬 벡터에서 monotone chain (전역 m_lodVertices를 직접 조작하지 않음)
	int32_t num = static_cast<int32_t>(inputPoints.size());
	std::vector<HullPoint> hull(2 * num);
	int32_t hullPointCount = 0; // hull에 쌓인 점 개수

	// cross product (HullPoint용)
	auto cross = [](const HullPoint& O, const HullPoint& A, const HullPoint& B) { return (A.x - O.x) * (B.y - O.y) - (A.y - O.y) * (B.x - O.x);	};

	// 아래쪽 체인
	for (int32_t i = 0; i < num; i++) {
		while (hullPointCount >= 2 && cross(hull[hullPointCount - 2], hull[hullPointCount - 1], inputPoints[i]) <= 0) hullPointCount--;
		hull[hullPointCount++] = inputPoints[i];
	}
	// 위쪽 체인
	for (int32_t i = num - 2, t = hullPointCount + 1; i >= 0; i--) {
		while (hullPointCount >= t && cross(hull[hullPointCount - 2], hull[hullPointCount - 1], inputPoints[i]) <= 0) hullPointCount--;
		hull[hullPointCount++] = inputPoints[i];
	}
	// 마지막 점은 시작점과 중복이므로 제거
	hullPointCount--;

	if (hullPointCount < 3) { // 일직선 등 → hull 실패
		node.m_lodVertexOffset = -1; node.m_lodIndexOffset = -1;
		node.m_lodVertexCount = 0; node.m_lodIndexCount = 0;
		return true;
	}


	node.m_lodVertexOffset = (uint32_t)m_fakeIndices.size();
	node.m_lodVertexCount = (uint32_t)hullPointCount;

	for (int32_t i = 0; i < hullPointCount; i++)
		m_fakeIndices.push_back(hull[i].originalIndex); // 폴리곤 정점 인덱스

	// fan 삼각분할: 정점 0을 중심으로 (0, i, i+1) 삼각형 생성
	node.m_lodIndexOffset = (uint32_t)m_fakeIndices.size();
	uint32_t base = node.m_lodVertexOffset;
	for (int32_t i = 1; i < hullPointCount - 1; i++) {
		m_fakeIndices.push_back(m_fakeIndices[base]); // 실제 폴리곤 정점 인덱스
		m_fakeIndices.push_back(m_fakeIndices[base + i]);
		m_fakeIndices.push_back(m_fakeIndices[base + i + 1]);
	}
	node.m_lodIndexCount = (uint32_t)m_fakeIndices.size() - node.m_lodIndexOffset;
	return true;
}

// 객체 하나의 정점 색상을 레벨 색상이나 레이어 기본 색상으로 칠함
void MeshManager::ColorPolygon(int32_t dataId, bool useLevelColor)
{
	const DrawInfo& info = m_polygonDrawInfos[dataId];
	if (info.indexCount == 0) return;

	//unsigned char r, g, b;
	UCharColor color;
	if (useLevelColor) SetColorFromLevel(m_quadTree.m_objectLevels[dataId], color);
	else               color = m_layer.m_baseColor;

	uint32_t end = info.indexOffset + info.indexCount;
	for (uint32_t ii = info.indexOffset; ii < end; ii++) {
		uint32_t vertexIndex = m_polygonIndices[ii];
		if (vertexIndex >= m_polygonVertices.size()) continue;
		Vertex& vertex = m_polygonVertices[vertexIndex];

		// z = 0 → 벽 하단 (어둡게), z = 1 → 지붕/벽 상단 (밝게)
		int32_t shade = (vertex.z < 0.5f && m_layer.m_isBuilding) ? 3 : 2;
		vertex.color = color / shade * 2;
	}
}

// 라인/면의 모든 vertex 색상을 다시 칠하고 GPU에 부분 업데이트
// useLevelColor=true: 객체별 트리 레벨 색상, useLevelColor=false: 라인=회색, 면=연회색
// 면은 z값으로 위/아래 명도 자동 보정 (벽 그라디언트)
// glBufferSubData로 vertex 좌표는 유지, 색상만 GPU 갱신
void MeshManager::ApplyLevelColors(bool useLevelColor)
{
	m_isLevelColor = useLevelColor;
	// 면 색상
	int32_t polygonCount = static_cast<int32_t>(m_polygonDrawInfos.size());
	for (int32_t dataId = 0; dataId < polygonCount; dataId++) {
		ColorPolygon(dataId, useLevelColor);
	}

	// GPU 재업로드 (BufferSubData)
	if (!m_polygonVertices.empty()) {
		glBindBuffer(GL_ARRAY_BUFFER, m_polygonVBO);
		glBufferSubData(GL_ARRAY_BUFFER, 0, sizeof(Vertex) * m_polygonVertices.size(), m_polygonVertices.data());
	}
}

std::vector<glm::dvec2> MeshManager::RamerDouglasPeucker(std::vector<glm::dvec2>& points)
{
	double nearSkip = 2.0 * 2.0; // 두 점 간의 거리가 이보다 짧다면 해당 점을 건너뜀
	double epsilon  = 5.0 * 5.0; // 두 점을 이은 선으로부터 이 범위 안에 들어온 점들은 생략

	std::vector<glm::dvec2> nearSkipPoints, epsilonSkipPoints;
	std::vector<bool> isSkipped;
	nearSkipPoints.reserve(points.size());
	epsilonSkipPoints.reserve(points.size());

	for (glm::dvec2& point : points) {
		if (!nearSkipPoints.empty() && (nearSkipPoints.back().x - point.x) * (nearSkipPoints.back().x - point.x) + (nearSkipPoints.back().y - point.y) * (nearSkipPoints.back().y - point.y) < nearSkip) continue;
		nearSkipPoints.push_back(point);
	}

	// rdp 적용
	isSkipped.resize(nearSkipPoints.size(), false);
	RDPEpsilon(nearSkipPoints, isSkipped, 0, nearSkipPoints.size() - 1, epsilon);

	for (int32_t num = 0; num < isSkipped.size(); num++) {
		if (isSkipped[num]) continue;
		epsilonSkipPoints.push_back(nearSkipPoints[num]);
	}
	
	return epsilonSkipPoints;
}

void MeshManager::RDPEpsilon(std::vector<glm::dvec2>& points, std::vector<bool>& isSkipped, int32_t start, int32_t end, double epsilonSq)
{
	if (end <= start + 1) return;

	glm::dvec2 line = points[end] - points[start];
	double lineLenSq = line.x * line.x + line.y * line.y;

	int32_t farPointNum = -1;

	if (line.x == 0.0 && line.y == 0.0) {
		double  farDistanceSq = epsilonSq;
		for (int32_t num = start + 1; num < end; num++) {
			glm::dvec2 startToPoint = points[num] - points[start];
			double distSq = startToPoint.x * startToPoint.x + startToPoint.y * startToPoint.y;
			
			if (distSq > farDistanceSq) {
				farDistanceSq = distSq;
				farPointNum = num;
			}
		}
	}
	else {
		double  farDistance = epsilonSq * lineLenSq;
		for (int32_t num = start + 1; num < end; num++) {
			glm::dvec2 startToPoint = points[num] - points[start];

			double cross = startToPoint.x * line.y - startToPoint.y * line.x;
			double distance = cross * cross;
			if (distance > farDistance) {
				farDistance = distance;
				farPointNum = num;
			}
		}
	}

	if (farPointNum != -1) {
		RDPEpsilon(points, isSkipped, start, farPointNum, epsilonSq);
		RDPEpsilon(points, isSkipped, farPointNum, end, epsilonSq);
	}
	else {
		for (int32_t num = start + 1; num < end; num++)
			isSkipped[num] = true;
	}
}