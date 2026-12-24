#pragma once
#include <functional>
#include <memory>
#include <mutex>
#include <unordered_map>
#include "World/TileFormat.h"

// 한 줌의 지형 높이. 타일마다 64x64 꼭짓점을 가지고, 값이 없는 곳은 outside가 정한 높이(없으면 해수면 0m)
class HeightLevel
{
public:
	static constexpr int32_t kBlock = World::kGridSize - 1; // 64
	using Block = std::vector<uint16_t>;

	explicit HeightLevel(int32_t zoomLevel) : zoom(zoomLevel) {}

	Block& Add(int32_t tileX, int32_t tileY)
	{
		std::lock_guard<std::mutex> lock(m_mutex);
		std::unique_ptr<Block>& block = m_blocks[Key(tileX, tileY)];
		if (!block) block = std::make_unique<Block>(kBlock * kBlock, World::PackHeight(0.0f));
		return *block;
	}
	const Block* Find(int32_t tileX, int32_t tileY) const { auto it = m_blocks.find(Key(tileX, tileY)); return it == m_blocks.end() ? nullptr : it->second.get(); }
	uint16_t Vertex(int32_t x, int32_t y) const
	{
		const Block* block = Find(x >> 6, y >> 6);
		if (block) return (*block)[(y & 63) * kBlock + (x & 63)];
		return World::PackHeight(outside ? outside(static_cast<double>(x) / kBlock, static_cast<double>(y) / kBlock, zoom) : 0.0f);
	}
	// 타일 좌표(소수)의 높이. 화면에 그리는 지형과 같은 삼각형(왼쪽 위-오른쪽 아래 대각선)으로 보간
	float Sample(double tileX, double tileY) const
	{
		double gx = tileX * kBlock, gy = tileY * kBlock;
		int32_t x = static_cast<int32_t>(std::floor(gx)), y = static_cast<int32_t>(std::floor(gy));
		float u = static_cast<float>(gx - x), v = static_cast<float>(gy - y);
		float h00 = World::UnpackHeight(Vertex(x, y)), h11 = World::UnpackHeight(Vertex(x + 1, y + 1));
		if (u >= v) { float h10 = World::UnpackHeight(Vertex(x + 1, y)); return h00 + (h10 - h00) * u + (h11 - h10) * v; }
		float h01 = World::UnpackHeight(Vertex(x, y + 1));
		return h00 + (h01 - h00) * v + (h11 - h01) * u;
	}
	std::vector<glm::ivec2> Tiles() const
	{
		std::vector<glm::ivec2> tiles;
		for (const auto& entry : m_blocks) tiles.push_back({ static_cast<int32_t>(entry.first >> 32), static_cast<int32_t>(entry.first & 0xFFFFFFFF) });
		std::sort(tiles.begin(), tiles.end(), [](const glm::ivec2& a, const glm::ivec2& b) { return a.x != b.x ? a.x < b.x : a.y < b.y; });
		return tiles;
	}

	const int32_t zoom;
	std::function<float(double tileX, double tileY, int32_t zoom)> outside; // 타일이 없는 곳의 높이 (m)

private:
	static uint64_t Key(int32_t x, int32_t y) { return (static_cast<uint64_t>(static_cast<uint32_t>(x)) << 32) | static_cast<uint32_t>(y); }
	std::unordered_map<uint64_t, std::unique_ptr<Block>> m_blocks;
	std::mutex m_mutex;
};
