#pragma once
#include <functional>
#include <memory>
#include <mutex>
#include <unordered_map>
#include "World/TileFormat.h"

// 한 줌의 지형 높이. 타일마다 64x64 꼭짓점을 가지고, 값이 없는 곳은 m_outside가 정한 높이(없으면 해수면 0m)
class HeightLevel
{
public:
	static constexpr int32_t kBlock = World::kGridSize - 1; // 타일 한 변의 칸 수 (64)
	using Block = std::vector<uint16_t>;

	explicit HeightLevel(int32_t zoomLevel) : m_zoom(zoomLevel) {}

	// 타일의 높이 배열을 반환. 없으면 0m로 채워 새로 만듦
	Block& Add(int32_t tileX, int32_t tileY)
	{
		std::lock_guard<std::mutex> lock(m_mutex);
		std::unique_ptr<Block>& block = m_blocks[GetKey(tileX, tileY)];
		if (!block) block = std::make_unique<Block>(kBlock * kBlock, World::PackHeight(0.0f));
		return *block;
	}
	// 타일의 높이 배열. 없으면 nullptr
	const Block* Find(int32_t tileX, int32_t tileY) const
	{
		auto found = m_blocks.find(GetKey(tileX, tileY));
		return found == m_blocks.end() ? nullptr : found->second.get();
	}
	// 꼭짓점의 저장된 높이 (0.05m 단위 정수). x, y는 줌 전체에서 센 꼭짓점 번호
	uint16_t GetVertex(int32_t x, int32_t y) const
	{
		const Block* block = Find(x >> 6, y >> 6);
		if (block) return (*block)[(y & 63) * kBlock + (x & 63)];
		return World::PackHeight(m_outside ? m_outside(static_cast<double>(x) / kBlock, static_cast<double>(y) / kBlock, m_zoom) : 0.0f);
	}
	// 타일 좌표(소수)의 높이 (m). 화면에 그리는 지형과 같은 삼각형(왼쪽 위-오른쪽 아래 대각선)으로 보간
	float GetHeight(double tileX, double tileY) const
	{
		double gridX = tileX * kBlock;
		double gridY = tileY * kBlock;
		int32_t x = static_cast<int32_t>(std::floor(gridX));
		int32_t y = static_cast<int32_t>(std::floor(gridY));
		float u = static_cast<float>(gridX - x);
		float v = static_cast<float>(gridY - y);
		float height00 = World::UnpackHeight(GetVertex(x, y));
		float height11 = World::UnpackHeight(GetVertex(x + 1, y + 1));
		if (u >= v) { // 오른쪽 위 삼각형
			float height10 = World::UnpackHeight(GetVertex(x + 1, y));
			return height00 + (height10 - height00) * u + (height11 - height10) * v;
		}
		float height01 = World::UnpackHeight(GetVertex(x, y + 1));
		return height00 + (height01 - height00) * v + (height11 - height01) * u;
	}
	// 높이가 있는 타일 번호 목록 (x, y 순서로 정렬)
	std::vector<glm::ivec2> GetTiles() const
	{
		std::vector<glm::ivec2> tiles;
		for (const auto& entry : m_blocks)
			tiles.push_back({ static_cast<int32_t>(entry.first >> 32), static_cast<int32_t>(entry.first & 0xFFFFFFFF) });
		std::sort(tiles.begin(), tiles.end(), [](const glm::ivec2& left, const glm::ivec2& right) {
			return left.x != right.x ? left.x < right.x : left.y < right.y;
		});
		return tiles;
	}

	const int32_t m_zoom; // 줌 단계
	std::function<float(double tileX, double tileY, int32_t zoom)> m_outside; // 타일이 없는 곳의 높이 (m)

private:
	// 타일 번호를 한 정수로 합침 (위 32비트 x, 아래 32비트 y)
	static uint64_t GetKey(int32_t x, int32_t y) { return (static_cast<uint64_t>(static_cast<uint32_t>(x)) << 32) | static_cast<uint32_t>(y); }
	std::unordered_map<uint64_t, std::unique_ptr<Block>> m_blocks; // 타일 번호 -> 높이 배열
	std::mutex m_mutex; // 여러 스레드가 Add할 때 m_blocks 보호
};
