#pragma once

#include <CDT/CDT.h>
#include "FeatureObject.h"

class Triangulate
{
public:
	std::vector<uint32_t> TriangulatePolygonCDT (const PolyObject& polygon, std::vector<glm::dvec2>& flatRingOut); // CDT 들로네 삼각분할

	// 점 집합 Delaunay (등고선 TIN용, constraint edge 없음)
	std::vector<uint32_t> TriangulatePointsDelaunay(const std::vector<glm::dvec2>& points);
};