/**
 * @file       RocksDBEngine.hpp
 * @brief      Concrete RocksDB-backed storage engine implementing IStorageEngine
 * @date       2026-05-29
 * @author     Kenneth L. Hurley
 */
#ifndef ROCKSDBENGINE_HPP
#define ROCKSDBENGINE_HPP

#include <condition_variable>
#include <cstddef>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

#include <rocksdb/options.h>

#include "storage/IStorageEngine.hpp"
#include "outcome/outcome.hpp"

namespace rocksdb
{
class DB;
} // namespace rocksdb

///
/// Concrete storage engine backed by RocksDB.
/// Created via the static factory method Create(). Provides CRUD operations,
/// prefix scans with a custom '/'-delimited prefix extractor, and atomic batch writes.
///
class RocksDBEngine : public IStorageEngine
{
public:
    ~RocksDBEngine() override;

    ///
    /// Factory method to open or create a RocksDB database at the given path.
    /// @param  dbPath  Filesystem path for the database directory
    /// @return A unique_ptr to the engine on success, or StorageError on failure
    ///
    static outcome::result<std::unique_ptr<RocksDBEngine>> Create(
        const std::string& dbPath) noexcept;

    ///
    /// Store a key-value pair. Overwrites any existing value for the key.
    /// @param  key     The storage key (format: {domain}/{entity}/{hex_id})
    /// @param  value   The value to store (typically a JSON string)
    /// @return true on success, false on failure
    ///
    bool Put(const std::string& key, const std::string& value) noexcept override;

    ///
    /// Retrieve the value for a given key.
    /// @param  key         The storage key to look up
    /// @param  value_out   Output parameter — receives the stored value
    /// @return true if found, false if not found or on error
    ///
    bool Get(const std::string& key, std::string& value_out) noexcept override;

    ///
    /// Retrieve the value for a given key, distinguishing absence from a read
    /// failure (B-C): RocksDB's IsNotFound maps to NotFound instead of the
    /// boolean Get's collapsed false, so fail-closed readers can skip on
    /// absence but abort on a genuine read error.
    /// @param  key         The storage key to look up
    /// @param  value_out   Output parameter — receives the stored value on Found
    /// @return Found, NotFound or Error
    ///
    ReadResult TryGet(const std::string& key, std::string& value_out) noexcept override;

    ///
    /// Delete the value for a given key.
    /// @param  key     The storage key to delete
    /// @return true on success, false on failure
    ///
    bool Delete(const std::string& key) noexcept override;

    ///
    /// Scan all keys matching a given prefix. Returns key-value pairs in lexicographic order.
    /// @param  prefix  The key prefix to scan (e.g. "hrm/employees/")
    /// @return Vector of (key, value) pairs matching the prefix
    ///
    std::vector<std::pair<std::string, std::string>>
        Scan(const std::string& prefix) noexcept override;

    ///
    /// Scan all keys matching a prefix, reporting whether the scan completed:
    /// the iterator status is checked after the loop, so a scan that stops
    /// early on an error reads as Error (results_out empty), never as an
    /// exhaustive result.
    /// @param  prefix       The key prefix to scan
    /// @param  results_out  Receives (key, value) pairs on Complete; empty on Error
    /// @return Complete or Error
    ///
    ScanResult TryScan(
        const std::string& prefix,
        std::vector<std::pair<std::string, std::string>>& results_out) noexcept override;

    ///
    /// Execute multiple put and delete operations as an atomic batch.
    /// All operations succeed or all fail.
    /// @param  puts      Vector of (key, value) pairs to write
    /// @param  deletes   Vector of keys to delete
    /// @return true on success, false on failure
    ///
    bool WriteBatch(
        const std::vector<std::pair<std::string, std::string>>& puts,
        const std::vector<std::string>& deletes) noexcept override;

    ///
    /// Register a callback to be invoked after every successful Put, Delete,
    /// or WriteBatch operation. Multiple callbacks can be registered. What is
    /// registered while ClearChangeCallbacks runs is dropped and never fires.
    /// @param  callback  The callback function to register
    ///
    void RegisterChangeCallback(ChangeCallback callback) noexcept override;

    ///
    /// Remove every registered change callback and return only when no
    /// callback is running any more, so the caller may then unload the code
    /// behind them. What is registered while it runs is dropped and never
    /// fires. Never call it from inside a change callback: it would wait for
    /// its own end. Only one thread may clear at a time, and code that is
    /// about to be unloaded must not register any more once the clear has
    /// returned.
    ///
    void ClearChangeCallbacks() noexcept;

private:
    ///
    /// Private constructor — use Create() factory method.
    /// @param  db  Pointer to the opened RocksDB instance (takes ownership)
    ///
    explicit RocksDBEngine(rocksdb::DB* db) noexcept;

    ///
    /// Fire all registered change callbacks for a storage operation.
    /// Each callback is wrapped in a try/catch to prevent one bad callback
    /// from crashing the engine or blocking other callbacks.
    /// @param  key       The storage key that was modified
    /// @param  value     The new value (empty string for deletes)
    /// @param  isDelete  true if the operation was a delete
    ///
    void FireChangeCallbacks(
        const std::string& key,
        const std::string& value,
        bool isDelete) noexcept;

    ///
    /// Shared iteration path for Scan and TryScan: collects every (key,
    /// value) pair under the prefix and reports the post-loop iterator
    /// status, so an early stop reads as Error instead of an exhaustive
    /// result.
    /// @param  prefix        The key prefix to scan
    /// @param  results_out   Receives every (key, value) pair visited
    /// @return Complete or Error
    ///
    ScanResult IteratePrefix(
        const std::string& prefix,
        std::vector<std::pair<std::string, std::string>>& results_out) noexcept;

    std::unique_ptr<rocksdb::DB> m_db;          ///< Owned RocksDB instance
    rocksdb::ReadOptions m_readOptions;          ///< Default read options
    rocksdb::WriteOptions m_writeOptions;        ///< Default write options (sync=true)
    /// Registered change callbacks; one shared object per callback, so a run
    /// that changes its own state is seen by every later list.
    using ChangeCallbackList = std::vector<std::shared_ptr<ChangeCallback>>;

    std::mutex m_changeCallbackMutex;            ///< Guards the four members below
    /// The list of registered change callbacks, null when there are none.
    /// Replaced whole under the lock, never mutated, so a snapshot stays
    /// valid while its callbacks run unlocked.
    std::shared_ptr<const ChangeCallbackList> m_changeCallbacks;
    /// Set while ClearChangeCallbacks runs: what is registered then is dropped,
    /// so a run that registers cannot keep the clear waiting.
    bool m_clearingChangeCallbacks = false;
    std::size_t m_runningChangeCallbacks = 0;    ///< Callback runs in progress on all threads
    std::condition_variable m_changeCallbacksCv; ///< Notified when a callback run ends
};

#endif // ROCKSDBENGINE_HPP
