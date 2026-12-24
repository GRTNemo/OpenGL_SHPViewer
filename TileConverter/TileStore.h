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
	explicit TileStore(const std::string& utf8Path)
	{
		if (sqlite3_open(utf8Path.c_str(), &m_db) != SQLITE_OK) throw std::runtime_error("타일 파일을 만들 수 없음: " + utf8Path);
		Run("PRAGMA page_size=8192; PRAGMA journal_mode=MEMORY; PRAGMA synchronous=OFF; PRAGMA cache_size=-200000;");
		Run("CREATE TABLE IF NOT EXISTS tiles(id INTEGER PRIMARY KEY, data BLOB NOT NULL);"
			"CREATE TABLE IF NOT EXISTS source(id INTEGER PRIMARY KEY, kind TEXT, path TEXT, size INTEGER, modified INTEGER, records INTEGER);"
			"CREATE TABLE IF NOT EXISTS meta(name TEXT PRIMARY KEY, value TEXT);");
		sqlite3_prepare_v2(m_db, "INSERT OR REPLACE INTO tiles(id,data) VALUES(?,?)", -1, &m_insert, nullptr);
		sqlite3_prepare_v2(m_db, "SELECT data FROM tiles WHERE id=?", -1, &m_select, nullptr);
		Run("BEGIN");
	}
	~TileStore() { sqlite3_finalize(m_insert); sqlite3_finalize(m_select); sqlite3_exec(m_db, "COMMIT", nullptr, nullptr, nullptr); sqlite3_close(m_db); }

	void Put(int64_t id, const std::vector<uint8_t>& data)
	{
		std::lock_guard<std::mutex> lock(m_mutex);
		sqlite3_bind_int64(m_insert, 1, id);
		sqlite3_bind_blob(m_insert, 2, data.data(), static_cast<int>(data.size()), SQLITE_STATIC);
		int result = sqlite3_step(m_insert);
		sqlite3_reset(m_insert);
		if (result != SQLITE_DONE) throw std::runtime_error(std::string("타일 저장 실패: ") + sqlite3_errmsg(m_db));
		m_bytes += data.size();
		if (++m_pending >= 20000) { Run("COMMIT; BEGIN"); m_pending = 0; }
	}
	bool Get(int64_t id, std::vector<uint8_t>& data)
	{
		std::lock_guard<std::mutex> lock(m_mutex);
		sqlite3_bind_int64(m_select, 1, id);
		bool isFound = sqlite3_step(m_select) == SQLITE_ROW;
		if (isFound) { const uint8_t* p = static_cast<const uint8_t*>(sqlite3_column_blob(m_select, 0)); data.assign(p, p + sqlite3_column_bytes(m_select, 0)); }
		sqlite3_reset(m_select);
		return isFound;
	}
	void Run(const std::string& sql)
	{
		char* message = nullptr;
		if (sqlite3_exec(m_db, sql.c_str(), nullptr, nullptr, &message) != SQLITE_OK) { std::string text = message ? message : ""; sqlite3_free(message); throw std::runtime_error("SQL 오류: " + text); }
	}
	void SetMeta(const std::string& name, const std::string& value) { Bind("INSERT OR REPLACE INTO meta VALUES(?,?)", { name, value }); }
	void SetSource(int32_t id, const std::string& kind, const std::string& path, int64_t size, int64_t modified, int64_t records)
	{
		Bind("INSERT OR REPLACE INTO source VALUES(CAST(? AS INTEGER),?,?,CAST(? AS INTEGER),CAST(? AS INTEGER),CAST(? AS INTEGER))", { std::to_string(id), kind, path, std::to_string(size), std::to_string(modified), std::to_string(records) });
	}
	uint64_t Bytes() const { return m_bytes; }

private:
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
	sqlite3* m_db = nullptr;
	sqlite3_stmt *m_insert = nullptr, *m_select = nullptr;
	std::mutex m_mutex;
	int32_t  m_pending = 0;
	uint64_t m_bytes = 0;
};
