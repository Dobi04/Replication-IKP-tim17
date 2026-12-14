#pragma once

#include <stdint.h>
#include "Common/Protocol.h"

/**
 * @brief Called once per valid record by AppendOnlyLog::ReadAll.
 * The record pointer is valid only during the call. Return false to stop reading.
 */
typedef bool (*LogRecordCallback)(const DataBody* record, void* context);

/**
 * @brief Copy-side append-only message log in the shared format from Common/LogFormat.h.
 *
 * Every message is one LOG_RECORD_DATA record: type (1 B) + serialized DataBody (24 B) + CRC32 (4 B).
 * The log is the source of truth; LogIndex is rebuilt from it.
 * Owns: the file handle, closed by Close and the destructor.
 * Not thread-safe; one thread writes the log.
 */
class AppendOnlyLog
{
public:
    /** @brief Construct a closed log. */
    AppendOnlyLog();
    /** @brief Close the log if it is open. */
    ~AppendOnlyLog();
    AppendOnlyLog(const AppendOnlyLog&) = delete;
    AppendOnlyLog& operator=(const AppendOnlyLog&) = delete;
    /**
     * @brief Open or create the log file for appending.
     * Reads the file from the start; the first incomplete record or record with a wrong CRC
     * marks the end of valid data, and everything after it is cut off so new records follow
     * the last valid one. Returns false if the log is already open or a file operation fails.
     */
    bool Open(const char* path);
    /**
     * @brief Append count records with as few writes as possible. Does not flush: call Flush before
     * acknowledging. Returns false if the log is not open, records is null with count > 0, or a write
     * fails. After a failed write, Close and Open the log again so a partial record is cut off.
     */
    bool AppendBatch(const DataBody* records, uint32_t count);
    /** @brief Make appended records durable (FlushFileBuffers). Returns false if not open or on failure. */
    bool Flush();
    /**
     * @brief Call callback for every valid record, oldest first, then return to appending.
     * Returns false if the log is not open, callback is null, a read fails or callback returned false.
     */
    bool ReadAll(LogRecordCallback callback, void* context);
    /** @brief Close the log file. Does nothing if the log is closed. */
    void Close();
private:
    void* implementation;
};
