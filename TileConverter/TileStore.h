#pragma once
#include <sqlite3.h>
#include <mutex>
#include <string>
#include <stdexcept>
#include <vector>
#include "World/TileFormat.h"

// 타일 파일 쓰기 (여러 스레드에서 호출 가능)
class TileStore
{
public:
	explicit TileStore(const std::string& utf8Path, bool isUpdate = false) : m_isUpdate(isUpdate) // 고칠 때는 하나의 트랜잭션으로 묶어, 실패하면 원래대로 되돌림
	{
		if (sqlite3_open(utf8Path.c_str(), &m_db) != SQLITE_OK) throw std::runtime_error("타일 파일을 만들 수 없음: " + utf8Path);
		sqlite3_busy_timeout(m_db, 20000); // 뷰어가 읽는 중이면 기다림
		Run("PRAGMA cache_size=-200000"); // 고치는 내용이 다 들어가야 마지막 저장 순간에만 파일이 잠김
		if (!isUpdate) Run("PRAGMA page_size=8192; PRAGMA journal_mode=MEMORY; PRAGMA synchronous=OFF;");
		Run("CREATE TABLE IF NOT EXISTS tiles(id INTEGER PRIMARY KEY, data BLOB NOT NULL);"
			"CREATE TABLE IF NOT EXISTS source(id INTEGER PRIMARY KEY, kind TEXT, path TEXT, size INTEGER, modified INTEGER, records INTEGER);"
			"CREATE TABLE IF NOT EXISTS meta(name TEXT PRIMARY KEY, value TEXT);");
		sqlite3_prepare_v2(m_db, "INSERT OR REPLACE INTO tiles(id,data) VALUES(?,?)", -1, &m_insert, nullptr);
		sqlite3_prepare_v2(m_db, "SELECT data FROM tiles WHERE id=?", -1, &m_select, nullptr);
		Run("BEGIN");
	}
	~TileStore()
	{
		sqlite3_finalize(m_insert);
		sqlite3_finalize(m_select);
		if (m_db) sqlite3_exec(m_db, m_isUpdate ? "ROLLBACK" : "COMMIT", nullptr, nullptr, nullptr); // 고치기를 마쳤으면 Finish에서 이미 저장함
		sqlite3_close(m_db);
	}
	void Finish() { Run("COMMIT"); } // 고친 내용을 한 번에 저장

	// 타일 저장. 같은 번호가 있으면 바꿈
	void Put(int64_t id, const std::vector<uint8_t>& data)
	{
		std::lock_guard<std::mutex> lock(m_mutex);
		sqlite3_bind_int64(m_insert, 1, id);
		sqlite3_bind_blob(m_insert, 2, data.data(), static_cast<int>(data.size()), SQLITE_STATIC);
		int result = sqlite3_step(m_insert);
		sqlite3_reset(m_insert);
		if (result != SQLITE_DONE) throw std::runtime_error(std::string("타일 저장 실패: ") + sqlite3_errmsg(m_db));
		if (++m_pending >= 20000 && !m_isUpdate) { Run("COMMIT; BEGIN"); m_pending = 0; }
	}
	// 저장된 타일 읽기. 없으면 false
	bool Get(int64_t id, std::vector<uint8_t>& data)
	{
		std::lock_guard<std::mutex> lock(m_mutex);
		sqlite3_bind_int64(m_select, 1, id);
		bool isFound = sqlite3_step(m_select) == SQLITE_ROW;
		if (isFound) {
			const uint8_t* blob = static_cast<const uint8_t*>(sqlite3_column_blob(m_select, 0));
			data.assign(blob, blob + sqlite3_column_bytes(m_select, 0));
		}
		sqlite3_reset(m_select);
		return isFound;
	}
	void Delete(int64_t id) { Run("DELETE FROM tiles WHERE id=" + std::to_string(id)); }
	// 결과가 없는 SQL 실행. 실패하면 예외
	void Run(const std::string& sql)
	{
		char* message = nullptr;
		if (sqlite3_exec(m_db, sql.c_str(), nullptr, nullptr, &message) != SQLITE_OK) {
			std::string text = message ? message : "";
			sqlite3_free(message);
			throw std::runtime_error("SQL 오류: " + text);
		}
	}
	void SetMeta(const std::string& name, const std::string& value) { Bind("INSERT OR REPLACE INTO meta VALUES(?,?)", { name, value }); }
	// 타일을 만든 원본 파일의 정보 기록
	void SetSource(int32_t id, const std::string& kind, const std::string& path, int64_t size, int64_t modified, int64_t records)
	{
		Bind("INSERT OR REPLACE INTO source VALUES(CAST(? AS INTEGER),?,?,CAST(? AS INTEGER),CAST(? AS INTEGER),CAST(? AS INTEGER))",
			{ std::to_string(id), kind, path, std::to_string(size), std::to_string(modified), std::to_string(records) });
	}
	// 지난 변환 때의 원본 파일
	struct Source
	{
		int32_t     id;      // 타일의 건물이 가리키는 원본 번호
		std::string path;    // 원본 폴더 기준 경로 (UTF-8)
		int64_t     records; // 레코드 수
	};
	// 지난 변환 때의 원본 목록 (번호순)
	std::vector<Source> GetSources(const std::string& kind)
	{
		std::lock_guard<std::mutex> lock(m_mutex);
		std::vector<Source> sources;
		sqlite3_stmt* statement = nullptr;
		if (sqlite3_prepare_v2(m_db, "SELECT id,path,records FROM source WHERE kind=? ORDER BY id", -1, &statement, nullptr) == SQLITE_OK) {
			sqlite3_bind_text(statement, 1, kind.c_str(), -1, SQLITE_TRANSIENT);
			while (sqlite3_step(statement) == SQLITE_ROW)
				sources.push_back({ sqlite3_column_int(statement, 0), reinterpret_cast<const char*>(sqlite3_column_text(statement, 1)), sqlite3_column_int64(statement, 2) });
		}
		sqlite3_finalize(statement);
		return sources;
	}

private:
	// 값을 순서대로 채워 SQL 하나를 실행
	void Bind(const char* sql, const std::vector<std::string>& values)
	{
		std::lock_guard<std::mutex> lock(m_mutex);
		sqlite3_stmt* statement = nullptr;
		sqlite3_prepare_v2(m_db, sql, -1, &statement, nullptr);
		for (size_t i = 0; i < values.size(); i++) sqlite3_bind_text(statement, static_cast<int>(i) + 1, values[i].c_str(), -1, SQLITE_TRANSIENT);
		int result = sqlite3_step(statement);
		sqlite3_finalize(statement);
		if (result != SQLITE_DONE) throw std::runtime_error(std::string("SQL 오류: ") + sqlite3_errmsg(m_db));
	}
	const bool m_isUpdate;            // 이미 있는 파일을 고치는 중인지
	sqlite3* m_db          = nullptr; // 타일 파일
	sqlite3_stmt* m_insert = nullptr; // 타일 저장 명령
	sqlite3_stmt* m_select = nullptr; // 타일 읽기 명령
	std::mutex m_mutex;     // 명령을 한 번에 한 스레드만 쓰게 함
	int32_t  m_pending = 0; // 마지막 저장 뒤에 쌓인 타일 수
};
