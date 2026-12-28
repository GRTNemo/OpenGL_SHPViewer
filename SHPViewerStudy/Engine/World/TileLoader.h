#pragma once
#include <atomic>
#include <condition_variable>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <unordered_map>
#include <unordered_set>
#include <vector>
#include "World/BuildingStyles.h"
#include "World/MapLayers.h"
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
		struct Request
		{
			TileKey key;
			float   priority; // 값이 작을수록 먼저
		};

		~TileQueue() { Stop(); }
		// 스레드를 만들어 요청을 기다리게 함. makeLoader는 스레드마다 한 번 부름
		void Start(int32_t threadCount, std::function<Loader()> makeLoader)
		{
			m_isStopped = false;
			for (int32_t i = 0; i < threadCount; i++) {
				m_threads.emplace_back([this, makeLoader] {
					Loader load = makeLoader();
					while (true) {
						// 가장 급한 요청 하나 꺼내기
						TileKey key;
						{
							std::unique_lock<std::mutex> lock(m_mutex);
							m_wake.wait(lock, [this] { return m_isStopped || !m_requests.empty(); });
							if (m_isStopped) return;
							key = m_requests.back().key;
							m_requests.pop_back();
							m_working.insert(key.GetId());
						}
						std::unique_ptr<Result> result = load(key);
						std::lock_guard<std::mutex> lock(m_mutex);
						m_results.push_back({ key, std::move(result) }); // 끝난 결과를 화면 쪽이 가져갈 때까지 m_working에 남겨 두 번 읽지 않음
					}
				});
			}
		}
		// 읽던 타일이 끝나기를 기다려 스레드를 모두 끝냄
		void Stop()
		{
			{
				std::lock_guard<std::mutex> lock(m_mutex);
				m_isStopped = true;
				m_requests.clear();
			}
			m_wake.notify_all();
			for (std::thread& thread : m_threads) thread.join();
			m_threads.clear();
			m_results.clear();
			m_working.clear();
		}
		// 요청 목록을 통째로 바꿈. 이미 읽는 중인 타일은 뺌
		void SetRequests(std::vector<Request>& requests)
		{
			// 뒤에서부터 꺼내므로 급한 것을 뒤로
			std::sort(requests.begin(), requests.end(), [](const Request& left, const Request& right) { return left.priority > right.priority; });
			std::lock_guard<std::mutex> lock(m_mutex);
			m_requests.clear();
			for (const Request& request : requests) {
				if (!m_working.count(request.key.GetId())) m_requests.push_back(request);
			}
			if (!m_requests.empty()) m_wake.notify_all();
		}
		// 끝난 결과 하나를 꺼냄. 없으면 false
		bool TakeResult(TileKey& key, std::unique_ptr<Result>& result)
		{
			std::lock_guard<std::mutex> lock(m_mutex);
			if (m_results.empty()) return false;
			key    = m_results.front().first;
			result = std::move(m_results.front().second);
			m_results.erase(m_results.begin());
			m_working.erase(key.GetId());
			return true;
		}
		// 기다리는 요청도, 읽는 중이거나 가져가지 않은 결과도 없는지
		bool IsIdle()
		{
			std::lock_guard<std::mutex> lock(m_mutex);
			return m_requests.empty() && m_working.empty();
		}

	private:
		std::vector<std::thread> m_threads;
		std::mutex m_mutex;                    // 아래 값을 함께 지킴
		std::condition_variable m_wake;        // 요청이 생기거나 끝낼 때 스레드를 깨움
		std::vector<Request> m_requests;       // 기다리는 요청. 급한 것이 뒤
		std::unordered_set<int64_t> m_working; // 읽는 중이거나 결과를 아직 가져가지 않은 타일
		std::vector<std::pair<TileKey, std::unique_ptr<Result>>> m_results; // 끝난 순서대로
		bool m_isStopped = true;               // true면 스레드가 끝남
	};

	struct TerrainData
	{
		TerrainTile tile;
		std::vector<uint8_t> normals; // 65x65, 동쪽·북쪽 기울기를 0~255로
		float minHeight = 0.0f, maxHeight = 0.0f; // 해발(m)
	};
	struct BuildingVertex // 16바이트
	{
		int16_t  x, y;       // 타일 안 위치 (header.range 기준)
		uint16_t height;     // 절대 높이 (PackHeight)
		uint16_t above;      // 건물 바닥에서 잰 높이 (0.05m 단위)
		int8_t   normal[2];  // 벽이 바라보는 동·북 방향. 둘 다 0이면 지붕
		uint8_t  random;     // 건물마다 다른 값 (색 변화)
		uint8_t  usage;      // 건물 용도 앞 두 자리
		uint16_t along;      // 벽을 따라 잰 거리 (0.1m 단위, 지붕은 0)
		uint16_t index;      // 타일 안 건물 번호 (건물별 색을 찾을 때 사용)
	};
	struct BuildingData
	{
		BuildingTile tile;                    // 고르기·충돌 계산용 원본
		std::vector<BuildingVertex> vertices; // 벽과 지붕
		std::vector<uint32_t> indices;        // 삼각형
		float minHeight = 0.0f, maxHeight = 0.0f; // 해발(m)
	};
	struct ImageData
	{
		int32_t width = 0, height = 0; // width가 0이면 서버에 없는 그림 (다시 받지 않음)
		std::vector<uint8_t> pixels;   // RGBA, 위쪽 줄부터
	};

	// 스레드마다 하나씩 만들어 쓰는 읽기 함수. 지형과 건물은 타일이 없으면 nullptr
	// isFlat: 땅의 높낮이를 없앰. 땅은 모두 kFlatHeight, 바다는 0m가 되고 건물도 그 위에 놓임
	std::function<std::unique_ptr<TerrainData>(const TileKey&)>  MakeTerrainLoader(const std::string& utf8Path, const std::string& utf8WorldPath, bool isFlat);
	std::function<std::unique_ptr<BuildingData>(const TileKey&)> MakeBuildingLoader(const std::string& utf8Path, bool isFlat);
	constexpr float kFlatHeight = 0.2f;              // 높낮이를 껐을 때 땅의 높이 (m). 0m인 바다와 구분되면서 걸어서 넘을 수 있는 턱
	inline float FlattenHeight(float height) { return std::abs(height) < 0.12f ? 0.0f : kFlatHeight; } // 0.12m는 terrain.frag에서 바다로 보는 높이
	void FlattenBuildings(BuildingTile& tile);       // 건물의 바닥을 kFlatHeight로 옮김
	using FactsReader = std::function<std::vector<BuildingFacts>(const std::vector<BuildingRecord>&)>; // 건물들의 속성을 원본에서 읽음. 여러 스레드가 함께 부름
	std::function<std::unique_ptr<std::vector<BuildingFacts>>(const TileKey&)> MakeFactsLoader(const std::string& utf8Path, FactsReader readFacts);

	// 받는 중인 요청들. 프로그램을 끝낼 때 응답을 기다리지 않고 끊는다
	class Downloads
	{
	public:
		// 새 요청(HINTERNET) 등록. 이미 끝내는 중이면 false
		bool Add(void* request)
		{
			std::lock_guard<std::mutex> lock(m_mutex);
			if (!m_isStopped) m_requests.insert(request);
			return !m_isStopped;
		}
		// 다 받은 요청 빼기. false면 이미 닫혔음
		bool Remove(void* request)
		{
			std::lock_guard<std::mutex> lock(m_mutex);
			return m_requests.erase(request) > 0;
		}
		void Cancel(); // 받는 중인 요청을 모두 끊고 더 받지 않음
		// 서버가 그림 대신 보낸 이유 (인증키가 틀렸거나 하루에 받을 수 있는 양을 넘김). 그림을 받으면 지움. source: 지도 그림을 주는 곳의 번호
		void SetError(int32_t source, const std::wstring& text);
		std::wstring GetError(int32_t source)
		{
			std::lock_guard<std::mutex> lock(m_mutex);
			auto found = m_errors.find(source);
			return found != m_errors.end() ? found->second : L"";
		}
	private:
		std::mutex m_mutex;
		std::unordered_map<int32_t, std::wstring> m_errors; // 지도 그림을 주는 곳마다 거절한 이유. 없으면 빈 글
		std::unordered_set<void*> m_requests; // 받는 중인 요청
		bool m_isStopped = false;             // Cancel을 부르면 true
	};
	// 지도 그림 읽는 함수. TileKey.layer는 지도 그림을 주는 곳의 번호. 받지 못했으면 nullptr, 서버에 없는 그림이면 크기가 0
	std::function<std::unique_ptr<ImageData>(const TileKey&)>    MakeImageLoader(const std::wstring& apiKey, const std::string& utf8WorldPath,
		std::shared_ptr<Downloads> downloads);
	// 건물 자료가 있는 범위. 우리나라만 있음
	inline bool IsBuildingArea(const glm::dvec2& lonLat) { return lonLat.x > 124.0 && lonLat.x < 132.5 && lonLat.y > 32.5 && lonLat.y < 39.0; }
	bool HasTiles(const std::string& utf8Path); // 타일 파일로 쓸 수 있는지
	bool ReadBlob(const std::string& utf8Path, TileLayer layer, const TileKey& key, std::vector<uint8_t>& bytes); // 타일 하나의 압축된 데이터 그대로. 없으면 false
	std::unique_ptr<ImageData> DecodeImage(const std::vector<uint8_t>& bytes); // JPEG·PNG 풀기. 실패하면 nullptr

	bool IsSeaTile(const TileKey& missing, bool hasWorldFile); // 파일에 없는 지형 타일이 바다인지. false면 자료가 끝난 곳이라 상위 타일을 사용

	// 땅 높이를 화면과 상관없이 가장 자세한 타일로 계산. 화면에 아직 안 읽힌 곳도 정확하다
	class HeightReader
	{
	public:
		void Initialize(const std::string& utf8Path, const std::string& utf8WorldPath, bool isFlat);
		float GetHeight(double longitude, double latitude); // 해발(m). 바다와 자료 없는 곳은 0
	private:
		std::function<std::unique_ptr<TerrainData>(const TileKey&)> m_load; // 파일에서 읽는 함수
		std::unordered_map<int64_t, std::unique_ptr<TerrainData>> m_tiles;  // 최근에 읽은 타일. 없는 타일은 nullptr
		bool m_hasWorldFile = false;                                        // 전 세계 타일 파일이 있는지
	};

	float InterpolateHeight(const TerrainTile& tile, double u, double v); // 타일 안 위치(0~1)의 높이. 화면의 삼각형과 같은 방식
	void  BuildBuildingMesh(BuildingData& data, double tileMeters);       // 외곽선 -> 벽과 지붕 정점
}
