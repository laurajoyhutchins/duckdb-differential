// Historical M2c acceptance fixture from the retired DuckDB fork.
// Reference only: old native factory/store dependencies are deliberately not migrated.
// RED contract tests for native writable integration (M2c). The shared
// working_copy.hpp declares the real entry points; no fake implementations.
#include "checkpoint_archive.hpp"
#include "working_copy.hpp"
#include "duckdb.hpp"
#include "duckdb/common/virtual_file_system.hpp"

#include <atomic>
#include <condition_variable>
#include <cstdlib>
#include <mutex>
#include <thread>
#include <filesystem>
#include <functional>
#include <iostream>
#include <stdexcept>
#include <sys/wait.h>
#include <unistd.h>



namespace {
namespace fs = std::filesystem;
using duckdb::Connection;
using duckdb::DuckDB;
using duckdb_vcs::CheckpointArchive;
using duckdb_vcs::Hash;
using duckdb_vcs::Store;
using duckdb_vcs::StoreAccess;
using duckdb_vcs::WorkingCopyPhase;

void Check(bool condition, const char *message) {
	if (!condition) throw std::runtime_error(message);
}
template <class F>
void Reject(F action, const char *description) {
	try { action(); } catch (const std::exception &) { return; }
	throw std::runtime_error(std::string("expected rejection: ") + description);
}
void SQL(Connection &con, const std::string &sql) {
	auto result = con.Query(sql);
	result->Complete();
	if (result->HasError()) throw std::runtime_error(result->GetError());
}
int64_t Scalar(Connection &con, const std::string &sql) {
	auto result = con.Query(sql);
	result->Complete();
	if (result->HasError()) throw std::runtime_error(result->GetError());
	auto chunk = result->Fetch();
	Check(chunk && chunk->size() == 1 && chunk->ColumnCount() == 1, "scalar result expected");
	return chunk->GetValue(0, 0).GetValue<int64_t>();
}
struct Fixture {
	fs::path directory, archive;
	Hash base;
	explicit Fixture(uint64_t block_size = 16384) {
		char pattern[] = "/tmp/duckdb-vcs-working-XXXXXX";
		auto temp = mkdtemp(pattern);
		Check(temp != nullptr, "mkdtemp");
		directory = temp;
		archive = directory / "repo.dvcs";
		const auto source = directory / "base.duckdb";
		try {
			{
				duckdb::DBConfig config;
				config.SetOptionByName("default_block_size", duckdb::Value::UBIGINT(block_size));
				DuckDB db(source.string(), &config);
				Connection con(db);
				SQL(con, "CREATE TABLE items(id BIGINT PRIMARY KEY, n BIGINT CHECK(n>=0))");
				SQL(con, "INSERT INTO items VALUES (1, 10), (2, 20)");
				SQL(con, "CHECKPOINT");
			}
			{
				Store store(archive.string());
				CheckpointArchive capture(store);
				base = store.PutCommit({capture.Capture(source.string()), {}, 1, "test", "base"});
				store.Advance("main", std::nullopt, base);
			}
			fs::remove(source);
		} catch (...) { fs::remove_all(directory); throw; }
	}
	~Fixture() { std::error_code error; fs::remove_all(directory, error); }
	Hash Head() const {
		Store store(archive.string(), StoreAccess::READ_ONLY);
		return store.Head("main").value();
	}
	void Mount(DuckDB &db, Connection &con, duckdb_vcs::WorkingCopyFaultHook hook = {}) const {
		auto fs = duckdb_vcs::MakeWritableVersionedFileSystem(archive.string(), "main", std::move(hook));
		duckdb::VirtualFileSystem::Get(*db.instance).RegisterSubSystem(std::move(fs));
		SQL(con, "ATTACH 'vcs://archive/working.duckdb' AS work (READ_WRITE)");
	}
	int64_t HistoricalSum(const Hash &id) const {
		DuckDB db(nullptr);
		Connection con(db);
		duckdb::VirtualFileSystem::Get(*db.instance).RegisterSubSystem(duckdb_vcs::MakeVersionedFileSystem(archive.string()));
		SQL(con, "ATTACH 'vcs://archive/" + id + ".duckdb' AS history (READ_ONLY)");
		return Scalar(con, "SELECT sum(n) FROM history.items");
	}
};

void Transactions(uint64_t block_size) {
	Fixture fixture(block_size);
	Hash revision;
	{
		DuckDB db(nullptr);
		Connection con(db);
		fixture.Mount(db, con);
		Check(Scalar(con, "SELECT sum(n) FROM work.items") == 30, "working copy did not start at base");
		SQL(con, "BEGIN");
		SQL(con, "UPDATE work.items SET n=999 WHERE id=1");
		Reject([&] { duckdb_vcs::PublishWorkingCopy(con, "work", fixture.base, 2, "test", "active SQL transaction"); }, "publish during transaction");
		SQL(con, "ROLLBACK");
		Check(Scalar(con, "SELECT sum(n) FROM work.items") == 30, "rollback leaked into working copy");
		SQL(con, "BEGIN");
		SQL(con, "UPDATE work.items SET n=11 WHERE id=1");
		SQL(con, "INSERT INTO work.items VALUES (3, 30)");
		SQL(con, "COMMIT");
		Reject([&] { SQL(con, "INSERT INTO work.items VALUES (3, 999)"); }, "primary key violation");
		SQL(con, "CHECKPOINT work");
		Check(Scalar(con, "SELECT sum(n) FROM work.items") == 61, "transaction result");
		Reject([&] { Store second_writer(fixture.archive.string()); }, "exclusive native writer");
	}
	Check(fixture.Head() == fixture.base, "SQL commit/checkpoint moved VCS ref");
	{
		DuckDB db(nullptr);
		Connection con(db);
		fixture.Mount(db, con);
		Check(Scalar(con, "SELECT sum(n) FROM work.items") == 61, "clean reopen lost acknowledged data");
		Reject([&] { duckdb_vcs::PublishWorkingCopy(con, "work", Hash(64, '0'), 2, "test", "stale ref"); }, "stale branch CAS");
		revision = duckdb_vcs::PublishWorkingCopy(con, "work", fixture.base, 3, "test", "explicit commit");
		Check(revision != fixture.base, "explicit revision unchanged");
	}
	Check(fixture.Head() == revision, "explicit publication did not advance the ref");
	{
		Store store(fixture.archive.string(), StoreAccess::READ_ONLY);
		Check(store.GetCommit(revision).parents == std::vector<Hash>{fixture.base}, "wrong parent");
	}
	Check(fixture.HistoricalSum(fixture.base) == 30 && fixture.HistoricalSum(revision) == 61,
	      "history mutated or published incomplete working image");
}

void CrashWithoutCheckpoint() {
	Fixture fixture;
	const auto child = fork();
	Check(child >= 0, "fork");
	if (child == 0) {
		try {
			DuckDB db(nullptr); Connection con(db); fixture.Mount(db, con);
			SQL(con, "INSERT INTO work.items VALUES (3, 30)"); // acknowledged auto-commit
			SQL(con, "BEGIN"); SQL(con, "INSERT INTO work.items VALUES (4, 40)"); // uncommitted
			_exit(0); // deliberately bypass destructors/checkpoint on close
		} catch (...) { _exit(91); }
	}
	int status = 0;
	Check(waitpid(child, &status, 0) == child && WIFEXITED(status) && WEXITSTATUS(status) == 0, "child setup failed");
	Check(fixture.Head() == fixture.base, "crashed SQL transaction moved VCS ref");
	{
		DuckDB db(nullptr); Connection con(db); fixture.Mount(db, con);
		Check(Scalar(con, "SELECT sum(n) FROM work.items") == 60, "WAL replay lost acknowledged or leaked uncommitted data");
		Check(Scalar(con, "SELECT count(*) FROM work.items") == 3, "duplicate/missing replay rows");
	}
	Check(fixture.HistoricalSum(fixture.base) == 30, "base mutated by recovery");
}

void CrashAt(WorkingCopyPhase phase) {
	Fixture fixture;
	const auto child = fork();
	Check(child >= 0, "fork");
	if (child == 0) {
		try {
			bool armed = false;
			DuckDB db(nullptr); Connection con(db);
			fixture.Mount(db, con, [&](WorkingCopyPhase reached) { if (armed && reached == phase) _exit(86); });
			SQL(con, "INSERT INTO work.items VALUES (3, 30)"); // acknowledged before any injection
			armed = true;
			duckdb_vcs::PublishWorkingCopy(con, "work", fixture.base, 2, "test", "crash probe");
			_exit(92); // hook was not reached: FAIL, not an artificial pass
		} catch (...) { _exit(91); }
	}
	int status = 0;
	Check(waitpid(child, &status, 0) == child && WIFEXITED(status) && WEXITSTATUS(status) == 86, "real durability hook did not fire");
	const auto head = fixture.Head();
	if (phase == WorkingCopyPhase::REF_SYNCED) {
		Check(head != fixture.base, "durable ref lost");
		Check(fixture.HistoricalSum(head) == 60, "published ref points to incomplete checkpoint");
	} else {
		Check(head == fixture.base, "unpublished revision became visible");
	}
	{
		DuckDB db(nullptr); Connection con(db); fixture.Mount(db, con);
		Check(Scalar(con, "SELECT sum(n) FROM work.items") == 60, "crash lost acknowledged data");
		Check(Scalar(con, "SELECT count(*) FROM work.items") == 3, "replay duplicated or lost row");
	}
	Check(fixture.HistoricalSum(fixture.base) == 30, "immutable parent changed after crash");
}
// Checkpoint from one connection while another commits to the actual secondary
// WAL. The hook must be after WALStartCheckpoint returns and the commit lock
// is released; publication checkpoints may hold the lock and cannot be used.
void SecondaryWal(WorkingCopyPhase crash_phase, uint64_t block_size, bool crash) {
	Fixture fixture(block_size);
	const auto child = fork();
	Check(child >= 0, "fork secondary WAL");
	if (child == 0) {
		alarm(45); // bound lock-order failures without relying on timing for synchronization
		try {
			DuckDB db(nullptr);
			Connection writer(db);
			std::mutex mutex;
			std::condition_variable changed;
			bool rotated = false, release = false;
			std::atomic<bool> armed {false}, acknowledged {false};
			fixture.Mount(db, writer, [&](WorkingCopyPhase phase) {
				if (!armed.load()) {
					return;
				}
				if (phase == WorkingCopyPhase::WAL_ROTATED_UNLOCKED) {
					std::unique_lock<std::mutex> lock(mutex);
					rotated = true;
					changed.notify_all();
					changed.wait(lock, [&] { return release; });
				}
				if (crash && phase == crash_phase && acknowledged.load()) {
					_exit(86);
				}
			});
			SQL(writer, "SET checkpoint_threshold='1GB'");
			SQL(writer, "INSERT INTO work.items VALUES (3, 30)"); // main WAL
			armed = true;
			std::thread checkpointer([&] {
				try {
					Connection checkpoint(db);
					SQL(checkpoint, "CHECKPOINT work");
				} catch (...) {
					_exit(93);
				}
			});
			{
				std::unique_lock<std::mutex> lock(mutex);
				changed.wait(lock, [&] { return rotated; });
			}
			// This transaction is outside the checkpoint's visibility bound.
			SQL(writer, "BEGIN");
			SQL(writer, "UPDATE work.items SET n=21 WHERE id=2");
			SQL(writer, "INSERT INTO work.items VALUES (4, 40)");
			SQL(writer, "COMMIT");
			SQL(writer, "BEGIN");
			SQL(writer, "INSERT INTO work.items VALUES (5, 500)");
			SQL(writer, "ROLLBACK");
			acknowledged = true;
			{
				std::lock_guard<std::mutex> lock(mutex);
				release = true;
			}
			changed.notify_all();
			checkpointer.join();
			_exit(crash ? 92 : 0);
		} catch (...) {
			_exit(91);
		}
	}
	int status = 0;
	Check(waitpid(child, &status, 0) == child && WIFEXITED(status) &&
	      WEXITSTATUS(status) == (crash ? 86 : 0), "secondary WAL checkpoint hook/commit failed");
	Check(fixture.Head() == fixture.base, "secondary WAL checkpoint published a ref");
	// Reopen twice: recovery must be idempotent even when the secondary WAL
	// was already renamed to the main WAL before the process died.
	for (int attempt = 0; attempt < 2; ++attempt) {
		DuckDB db(nullptr);
		Connection con(db);
		fixture.Mount(db, con);
		Check(Scalar(con, "SELECT count(*) FROM work.items") == 4, "secondary WAL row count");
		Check(Scalar(con, "SELECT sum(n) FROM work.items") == 101, "secondary WAL lost or duplicated data");
		Check(Scalar(con, "SELECT n FROM work.items WHERE id=2") == 21, "secondary WAL lost update");
		Check(Scalar(con, "SELECT count(*) FROM work.items WHERE id=5") == 0, "rollback leaked");
	}
	Check(fixture.HistoricalSum(fixture.base) == 30, "secondary WAL modified parent");
}

} // namespace

int main(int argc, char **argv) {
	try {
		const std::string which = argc == 2 ? argv[1] : "all";
		if (which == "transactions" || which == "all") { Transactions(16384); Transactions(262144); }
		if (which == "wal" || which == "all") CrashWithoutCheckpoint();
		if (which == "crash" || which == "all") {
			for (auto phase : {WorkingCopyPhase::WAL_START, WorkingCopyPhase::BLOCKS_SYNCED,
			                   WorkingCopyPhase::HEADER_SYNCED, WorkingCopyPhase::WORKING_GENERATION_SYNCED,
			                   WorkingCopyPhase::WAL_FINISHED, WorkingCopyPhase::COMMIT_SYNCED,
			                   WorkingCopyPhase::REF_SYNCED}) CrashAt(phase);
		}
		if (which == "secondary-wal" || which == "all") {
			for (auto size : {16384ULL, 262144ULL}) {
				SecondaryWal(WorkingCopyPhase::HEADER_SYNCED, size, false);
				for (auto phase : {WorkingCopyPhase::BLOCKS_SYNCED, WorkingCopyPhase::HEADER_SYNCED,
				                   WorkingCopyPhase::SECONDARY_WAL_RENAMED, WorkingCopyPhase::WAL_FINISHED}) {
					SecondaryWal(phase, size, true);
				}
			}
		}
		Check(which == "all" || which == "transactions" || which == "wal" || which == "crash" ||
		      which == "secondary-wal", "unknown suite");
		std::cout << "PASS: native writable working copy " << which << '\n';
		return 0;
	} catch (const std::exception &error) { std::cerr << error.what() << '\n'; return 1; }
}
