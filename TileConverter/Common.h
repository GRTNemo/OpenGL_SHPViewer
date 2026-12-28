#pragma once
#include <atomic>
#include <chrono>
#include <cstdio>
#include <functional>
#include <string>
#include <thread>
#include <vector>
#include <glm/glm.hpp>
#include "ShapeReader.h"
#include "TileStore.h"
#include "Geo/GeoProjection.h"

// 명령줄에서 받은 변환 설정
struct Options
{
	std::filesystem::path shpRoot;   // 등고선, 행정구역, 건물 폴더가 들어 있는 폴더
	std::filesystem::path output;    // 만들 타일 파일
	std::filesystem::path elevation; // 등고선이 없는 땅을 채울 고도 (없어도 됨)
	double  box[4]     = { 124.5, 32.9, 132.0, 38.7 }; // 변환할 범위 (경도 최소, 위도 최소, 경도 최대, 위도 최대). 기본은 대한민국 전체
	int32_t threads    = 12;    // 동시에 돌릴 스레드 수
	bool    isTerrain  = true;  // 지형 타일도 만들지 여부 (지금은 쓰는 곳 없음)
	bool    isBuilding = true;  // 건물 타일도 만들지 여부
	bool    isUpdate   = false; // 이미 만든 타일 파일에서 범위 안의 건물만 다시 만듦
};

// 0 ~ count-1을 여러 스레드가 chunk개씩 나누어 처리
inline void RunParallel(size_t count, int32_t threads, size_t chunk, const std::function<void(size_t)>& work)
{
	std::atomic<size_t> next{ 0 }; // 아직 아무도 맡지 않은 첫 번호
	std::vector<std::thread> pool;
	std::exception_ptr error;
	std::mutex errorMutex;
	for (int32_t threadNum = 0; threadNum < threads; threadNum++) pool.emplace_back([&] {
		try {
			for (size_t begin; (begin = next.fetch_add(chunk)) < count; )
				for (size_t i = begin; i < (std::min)(begin + chunk, count); i++) work(i);
		}
		catch (...) {
			std::lock_guard<std::mutex> lock(errorMutex);
			error = std::current_exception();
			next = count; // 다른 스레드도 남은 일을 맡지 않고 끝나게 함
		}
	});
	for (std::thread& thread : pool) thread.join();
	if (error) std::rethrow_exception(error);
}

// 단계마다 걸린 시간 출력
class StepTimer
{
public:
	// 지난 출력 뒤로 걸린 시간을 적고 다시 재기 시작
	void Print(const char* name)
	{
		auto now = std::chrono::steady_clock::now();
		printf("[%7.1f초] %s\n", std::chrono::duration<double>(now - m_last).count(), name);
		fflush(stdout);
		m_last = now;
	}
private:
	std::chrono::steady_clock::time_point m_last = std::chrono::steady_clock::now(); // 지난 출력 시각
};

std::vector<std::filesystem::path> FindShapes(const std::filesystem::path& folder); // 폴더 안 SHP 목록 (이름순)
void ConvertTerrain(const Options& options, TileStore& store, class HeightLevel& ground);         // 지형 타일 만들기. ground에는 가장 자세한 줌의 높이가 남음
void ConvertBuildings(const Options& options, TileStore& store, const class HeightLevel& ground); // 건물 타일 만들기
void UpdateBuildings(Options options, TileStore& store); // 범위 안의 건물 타일만 다시 만들기
