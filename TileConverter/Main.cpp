#include "Common.h"
#include "HeightLevel.h"
#include <cwchar>

// 폴더 안 SHP 목록 (이름순)
std::vector<std::filesystem::path> FindShapes(const std::filesystem::path& folder)
{
	std::vector<std::filesystem::path> files;
	for (const auto& entry : std::filesystem::directory_iterator(folder))
		if (_wcsicmp(entry.path().extension().c_str(), L".shp") == 0) files.push_back(entry.path());
	std::sort(files.begin(), files.end());
	return files;
}

// 원본 SHP -> 타일 파일
//   TileConverter <shp 폴더> <결과.tiles> [--box 경도최소 위도최소 경도최대 위도최대] [--threads 개수] [--elevation 고도.bin] [--no-building] [--force]
// 원본의 크기와 수정 시각이 지난 변환 때와 같으면 다시 만들지 않는다
int wmain(int argc, wchar_t** argv)
{
	SetConsoleOutputCP(CP_UTF8);
	SetPriorityClass(GetCurrentProcess(), BELOW_NORMAL_PRIORITY_CLASS); // 변환 중에도 PC를 쓸 수 있게

	// 명령줄 읽기
	Options options;
	bool isForced = false; // 원본이 그대로여도 다시 만듦
	std::vector<std::wstring> paths;
	for (int i = 1; i < argc; i++) {
		std::wstring argument = argv[i];
		if (argument == L"--box" && i + 4 < argc) for (int side = 0; side < 4; side++) options.box[side] = _wtof(argv[++i]);
		else if (argument == L"--threads" && i + 1 < argc) options.threads = std::clamp(_wtoi(argv[++i]), 1, 64);
		else if (argument == L"--elevation" && i + 1 < argc) options.elevation = argv[++i];
		else if (argument == L"--no-building") options.isBuilding = false;
		else if (argument == L"--force") isForced = true;
		else if (argument == L"--update") options.isUpdate = true;
		else paths.push_back(argument);
	}
	if (paths.size() != 2 || options.box[0] >= options.box[2] || options.box[1] >= options.box[3]) {
		printf("사용법: TileConverter <shp 폴더> <결과.tiles> [--box 경도최소 위도최소 경도최대 위도최대] [--threads 개수] "
			"[--elevation 고도.bin] [--no-building] [--force] [--update]\n  --update: 이미 만든 타일 파일에서 --box 안의 건물만 다시 만듦\n");
		return 1;
	}
	options.shpRoot = paths[0];
	options.output  = paths[1];
	try {
		// 일부 건물만 고치기
		if (options.isUpdate) {
			if (!std::filesystem::exists(options.output)) throw std::runtime_error("고칠 타일 파일이 없음");
			StepTimer total;
			TileStore store(reinterpret_cast<const char*>(options.output.u8string().c_str()), true);
			UpdateBuildings(options, store);
			store.Finish();
			total.Print("전체");
			return 0;
		}
		// 원본 목록을 문자열로 만들어 지난 변환과 비교
		std::string signature = "v3";
		if (!options.elevation.empty()) signature += "|" + std::to_string(std::filesystem::file_size(options.elevation));
		for (double value : options.box) signature += "|" + std::to_string(value);
		for (const wchar_t* folder : { L"등고선/등고선_모음", L"행정구역/행정구역 모음", L"건물/건물 모음" })
			for (const std::filesystem::path& path : FindShapes(options.shpRoot / folder))
				signature += "|" + std::to_string(std::filesystem::file_size(path)) + "," +
					std::to_string(std::filesystem::last_write_time(path).time_since_epoch().count());
		if (!isForced && std::filesystem::exists(options.output)) {
			sqlite3* database = nullptr;
			sqlite3_stmt* statement = nullptr;
			std::string oldSignature;
			if (sqlite3_open(reinterpret_cast<const char*>(options.output.u8string().c_str()), &database) == SQLITE_OK &&
				sqlite3_prepare_v2(database, "SELECT value FROM meta WHERE name='signature'", -1, &statement, nullptr) == SQLITE_OK &&
				sqlite3_step(statement) == SQLITE_ROW)
				oldSignature = reinterpret_cast<const char*>(sqlite3_column_text(statement, 0));
			sqlite3_finalize(statement);
			sqlite3_close(database);
			if (options.isBuilding && oldSignature == signature) { printf("원본이 바뀌지 않아 변환하지 않음\n"); return 0; }
		}
		// 전체 변환
		std::filesystem::create_directories(options.output.parent_path());
		std::filesystem::path working = options.output;
		working += L".part"; // 다 만든 뒤에 이름을 바꿔 중간에 멈춘 파일을 쓰지 않게 함
		std::filesystem::remove(working);
		StepTimer total;
		{
			TileStore store(reinterpret_cast<const char*>(working.u8string().c_str()));
			HeightLevel ground(World::kTerrainMaxZoom);
			ConvertTerrain(options, store, ground);
			if (options.isBuilding) ConvertBuildings(options, store, ground);
			char box[128];
			snprintf(box, sizeof(box), "%.6f,%.6f,%.6f,%.6f", options.box[0], options.box[1], options.box[2], options.box[3]);
			store.SetMeta("box", box);
			store.SetMeta("attribution", "국토교통부 GIS건물통합정보, 국토지리정보원 등고선, NOAA NCEI ETOPO 2022");
			if (options.isBuilding) store.SetMeta("signature", signature);
		} // 여기서 타일 파일을 닫아야 이름을 바꿀 수 있음
		std::filesystem::rename(working, options.output);
		printf("결과 %.1f MB\n", std::filesystem::file_size(options.output) / 1048576.0);
		total.Print("전체");
	}
	catch (const std::exception& error) { printf("오류: %s\n", error.what()); return 1; }
	return 0;
}
