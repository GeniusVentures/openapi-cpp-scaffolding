/**
 * @file       IStorageEngine.hpp
 * @brief      Abstract interface for the key-value storage engine
 * @date       2026-05-29
 * @author     Kenneth L. Hurley
 */
#ifndef ISTORAGEENGINE_HPP
#define ISTORAGEENGINE_HPP

#include <functional>
#include <string>
#include <utility>
#include <vector>

///
/// Read triage for TryGet — distinguishes absence from a read failure, which
/// the boolean Get contract collapses (B-C). Bootstrap completion gates and
/// other fail-closed readers must skip on NotFound but abort on Error.
///
enum class ReadResult
{
    Found,    ///< Key present; value_out holds the stored value
    NotFound, ///< Key absent — no error
    Error     ///< Read failed — the state is unreadable, not empty
};

///
/// Scan-completion triage for TryScan — a scan that stops early on an
/// iterator error must not read as an exhaustive result. Fail-closed
/// consumers (money totals, existence decisions) must abort on Error.
///
enum class ScanResult
{
    Complete, ///< The scan visited every key under the prefix
    Error     ///< The scan stopped early — the result set is partial
};

///
/// Abstract storage engine interface.
/// Concrete implementations (e.g. RocksDBEngine) provide the persistence layer.
/// All methods are noexcept — errors are reported via return values.
///
class IStorageEngine
{
public:
    ///
    /// Callback signature for storage change notifications.
    /// Invoked after a successful Put, Delete, or WriteBatch operation.
    /// @param  key       The storage key that was modified
    /// @param  value     The new value (empty string for deletes)
    /// @param  isDelete  true if the operation was a delete, false for puts
    ///
    using ChangeCallback = std::function<void(
        const std::string& key,
        const std::string& value,
        bool isDelete)>;

    virtual ~IStorageEngine() = default;

    ///
    /// Store a key-value pair. Overwrites any existing value for the key.
    /// @param  key     The storage key (format: {domain}/{entity}/{hex_id})
    /// @param  value   The value to store (typically a JSON string)
    /// @return true on success, false on failure
    ///
    virtual bool Put(const std::string& key, const std::string& value) noexcept = 0;

    ///
    /// Retrieve the value for a given key.
    /// @param  key         The storage key to look up
    /// @param  value_out   Output parameter — receives the stored value
    /// @return true if found, false if not found or on error
    ///
    virtual bool Get(const std::string& key, std::string& value_out) noexcept = 0;

    ///
    /// Retrieve the value for a given key, distinguishing absence from a read
    /// failure (B-C). DEFAULTED, not pure: engines that only implement Get
    /// inherit this delegation (Get true -> Found, false -> Error); engines
    /// with an explicit absent-status (RocksDBEngine) override to map
    /// NotFound. Fail-closed readers must skip on NotFound but abort on Error.
    /// @param  key         The storage key to look up
    /// @param  value_out   Output parameter — receives the stored value on Found
    /// @return Found, NotFound or Error
    ///
    virtual ReadResult TryGet(const std::string& key, std::string& value_out) noexcept
    {
        return Get(key, value_out) ? ReadResult::Found : ReadResult::Error;
    }

    ///
    /// Delete the value for a given key.
    /// @param  key     The storage key to delete
    /// @return true on success, false on failure
    ///
    virtual bool Delete(const std::string& key) noexcept = 0;

    ///
    /// Scan all keys matching a given prefix. Returns key-value pairs in lexicographic order.
    /// @param  prefix  The key prefix to scan (e.g. "hrm/employees/")
    /// @return Vector of (key, value) pairs matching the prefix
    ///
    virtual std::vector<std::pair<std::string, std::string>>
        Scan(const std::string& prefix) noexcept = 0;

    ///
    /// Scan all keys matching a prefix, reporting whether the scan completed.
    /// DEFAULTED, not pure: an engine that cannot report completion inherits
    /// the fail-closed Error, so an unoverridden engine is never mistaken for
    /// a complete one. On Error, results_out is empty — a partial row set is
    /// never handed to the caller.
    /// @param  prefix       The key prefix to scan (e.g. "hrm/employees/")
    /// @param  results_out  Output parameter — receives (key, value) pairs in
    ///                      lexicographic order on Complete; empty on Error
    /// @return Complete or Error
    ///
    virtual ScanResult TryScan(
        const std::string& prefix,
        std::vector<std::pair<std::string, std::string>>& results_out) noexcept
    {
        results_out.clear();
        return ScanResult::Error;
    }

    ///
    /// Execute multiple put and delete operations as an atomic batch.
    /// All operations succeed or all fail.
    /// @param  puts      Vector of (key, value) pairs to write
    /// @param  deletes   Vector of keys to delete
    /// @return true on success, false on failure
    ///
    virtual bool WriteBatch(
        const std::vector<std::pair<std::string, std::string>>& puts,
        const std::vector<std::string>& deletes) noexcept = 0;

    ///
    /// Register a callback to be invoked after every successful Put, Delete,
    /// or WriteBatch operation. Multiple callbacks can be registered.
    /// @param  callback  The callback function to register
    ///
    virtual void RegisterChangeCallback(ChangeCallback callback) noexcept = 0;
};

#endif // ISTORAGEENGINE_HPP
