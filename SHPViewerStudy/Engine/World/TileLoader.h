#pragma once
#include <atomic>
#include <condition_variable>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <unordered_set>
#include <vector>
#include "World/TileFormat.h"
#include "World/WorldFrame.h"

namespace World
{
	// 필요한 타일 목록을 받아 여러 스레드에서 읽는다. 목록은 프레임마다 통째로 바뀌므로 화면에서 벗어난 요청은 저절로 취소된다
	template <class Result>
	class TileQueue
	{
	public:
		using Loader = std::function<std::unique_ptr<Result>(const TileKey&)>; // 스레드 하나가 계속 사용
		struct Request { TileKey key; float priority; };                       // 값이 작을수록 먼저

		~TileQueue() { Stop(); }
		void Start(int32_t threadCount, std::function<Loader()> makeLoader)
		{
			m_isStopped = false;
			for (int32_t i = 0; i < threadCount; i++) m_threads.emplace_back([this, makeLoader] {
				Loader load = makeLoader();
				while (true) {
					TileKey key;
					{
						std::unique_lock<std::mutex> lock(m_mutex);
						m_wake.wait(lock, [this] { return m_isStopped || !m_requests.empty(); });
						if (m_isStopped) return;
						key = m_requests.back().key; m_requests.pop_back();
						m_working.insert(key.Id());
					}
					std::unique_ptr<Result> result = load(key);
					std::lock_guard<std::mutex> lock(m_mutex);
					m_results.push_back({ key, std::move(result) }); // 끝난 결과를 화면 쪽이 가져갈 때까지 m_working에 남겨 두 번 읽지 않음
				}
			});
		}
		void Stop()
		{
			{ std::lock_guard<std::mutex> lock(m_mutex); m_isStopped = true; m_requests.clear(); }
			m_wake.notify_all();
			for (std::thread& thread : m_threads) thread.join();
			m_threads.clear();
			m_results.clear(); m_working.clear();
		}
		void SetRequests(std::vector<Request>& requests)
		{
			std::sort(requests.begin(), requests.end(), [](const Request& a, const Request& b) { return a.priority > b.priority; });
			std::lock_guard<std::mutex> lock(m_mutex);
			m_requests.clear();
			for (const Request& request : requests) if (!m_working.count(request.key.Id())) m_requests.push_back(request);
			if (!m_requests.empty()) m_wake.notify_all();
		}
		bool TakeResult(TileKey& key, std::unique_ptr<Result>& result)
		{
			std::lock_guard<std::mutex> lock(m_mutex);
			if (m_results.empty()) return false;
			key = m_results.front().first; result = std::move(m_results.front().second);
			m_results.erase(m_results.begin());
			m_working.erase(key.Id());
			return true;
		}
		bool IsIdle() { std::lock_guard<std::mutex> lock(m_mutex); return m_requests.empty() && m_working.empty(); }

	private:
		std::vector<std::thread> m_threads;
		std::mutex m_mutex;
		std::condition_variable m_wake;
		std::vector<Request> m_requests;
		std::unordered_set<int64_t> m_working;
		std::vector<std::pair<TileKey, std::unique_ptr<Result>>> m_results;
		bool m_isStopped = true;
	};

	struct TerrainData {
		TerrainTile tile;
		std::vector<uint8_t> normals;      // 65x65, 동쪽·북쪽 기울기를 0~255로
		float minHeight = 0.0f, maxHeight = 0.0f;
	};
	struct BuildingVertex { // 16바이트
		int16_t  x, y;       // 타일 안 위치 (header.range 기준)
		uint16_t height;     // 절대 높이 (PackHeight)
		uint16_t above;      // 건물 바닥에서 잰 높이 (0.05m 단위)
		int8_t   normal[3];
		uint8_t  random;     // 건물마다 다른 값 (색 변화)
		uint16_t along;      // 벽을 따라 잰 거리 (0.1m 단위, 지붕은 0)
		uint8_t  usage;      // 건물 용도 앞 두 자리
		uint8_t  isRoof;
	};
	struct BuildingData {
		BuildingTile tile;                 // 고르기·충돌 계산용 원본
		std::vector<BuildingVertex> vertices;
		std::vector<uint32_t> indices;
		float minHeight = 0.0f, maxHeight = 0.0f;
	};
	struct ImageData { int32_t width = 0, height = 0; std::vector<uint8_t> pixels; };

	std::function<std::unique_ptr<TerrainData>(const TileKey&)>  MakeTerrainLoader(const std::string& utf8Path);
	std::function<std::unique_ptr<BuildingData>(const TileKey&)> MakeBuildingLoader(const std::string& utf8Path);
	enum class MapStyle { Base, Satellite };
	std::function<std::unique_ptr<ImageData>(const TileKey&)>    MakeVWorldLoader(const std::wstring& apiKey, MapStyle style);

	float InterpolateHeight(const TerrainTile& tile, double u, double v); // 타일 안 위치(0~1)의 높이. 화면의 삼각형과 같은 방식
	void  BuildBuildingMesh(BuildingData& data, double tileMeters);       // 외곽선 -> 벽과 지붕 정점
}
