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

struct Options {
	std::filesystem::path shpRoot, output;
	std::filesystem::path elevation; // 등고선이 없는 땅을 채울 고도 (없어도 됨)
	double  box[4] = { 124.5, 32.9, 132.0, 38.7 }; // 변환할 범위 (경도 최소, 위도 최소, 경도 최대, 위도 최대). 기본은 대한민국 전체
	int32_t threads = 12;
	bool    isTerrain = true, isBuilding = true;
	bool    isUpdate = false; // 이미 만든 타일 파일에서 범위 안의 건물만 다시 만듦
};

// 0 ~ count-1을 여러 스레드가 조금씩 나누어 처리
inline void ParallelFor(size_t count, int32_t threads, size_t chunk, const std::function<void(size_t)>& work)
{
	std::atomic<size_t> next{ 0 };
	std::vector<std::thread> pool;
	std::exception_ptr error;
	std::mutex errorMutex;
	for (int32_t t = 0; t < threads; t++) pool.emplace_back([&] {
		try {
			for (size_t begin; (begin = next.fetch_add(chunk)) < count; )
				for (size_t i = begin; i < (std::min)(begin + chunk, count); i++) work(i);
		}
		catch (...) { std::lock_guard<std::mutex> lock(errorMutex); error = std::current_exception(); next = count; }
	});
	for (std::thread& thread : pool) thread.join();
	if (error) std::rethrow_exception(error);
}

class StepTimer
{
public:
	void Print(const char* name)
	{
		auto now = std::chrono::steady_clock::now();
		printf("[%7.1f초] %s\n", std::chrono::duration<double>(now - m_last).count(), name); fflush(stdout);
		m_last = now;
	}
private:
	std::chrono::steady_clock::time_point m_last = std::chrono::steady_clock::now();
};

std::vector<std::filesystem::path> FindShapes(const std::filesystem::path& folder); // 폴더 안 SHP 목록 (이름순)
void ConvertTerrain(const Options& options, TileStore& store, class HeightLevel& ground);
void ConvertBuildings(const Options& options, TileStore& store, const class HeightLevel& ground);
void UpdateBuildings(Options options, TileStore& store);
