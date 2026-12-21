#pragma once

#include <stdint.h>

/**
 * @brief In-memory set of message IDs stored in the log, rebuilt from the log on start.
 *
 * The log is the source of truth: the index is never written to disk.
 * Owns: its internal hash map, freed by the destructor.
 * Not thread-safe; the caller synchronizes access.
 */
class LogIndex
{
public:
    /** @brief Construct an empty index. */
    LogIndex();
    /** @brief Free the index. */
    ~LogIndex();
    LogIndex(const LogIndex&) = delete;
    LogIndex& operator=(const LogIndex&) = delete;
    /**
     * @brief Replace the index with the message IDs read from the log file (created if missing).
     * Call it before the writer opens the same log. Returns false if the log cannot be read or
     * an allocation fails; the previous content is then kept.
     */
    bool Rebuild(const char* logPath);
    /** @brief Add a message ID after it was appended and flushed. Returns false if the allocation fails. */
    bool Add(uint64_t messageId);
    /** @brief Return true if a message ID is already in the index. */
    bool Contains(uint64_t messageId) const;
    /** @brief Return the greatest indexed message ID, or 0 when the index is empty. */
    uint64_t GetMaxId() const;
private:
    void* implementation;
};
