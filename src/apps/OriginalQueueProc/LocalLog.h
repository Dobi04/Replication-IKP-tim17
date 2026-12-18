#pragma once

#include <stdint.h>

#include "Common/Protocol.h"
#include "Common/Sync.h"

/** @brief Environment variable with the folder for the Original queue logs. */
#define ORIGINAL_DATA_DIR_ENV L"REPLICATION_ORIGINAL_DATA_DIR"
/** @brief Folder next to OriginalQueueProc.exe used when ORIGINAL_DATA_DIR_ENV is not set. */
#define DEFAULT_ORIGINAL_DATA_DIR L"original-data"
/** @brief Capacity (in wide characters) of a log path buffer. */
#define LOCAL_LOG_PATH_CAPACITY 1024

/**
 * @brief Durable log of one Original queue: "<data folder>\<queue>.log" (contract section 8, LogFormat.h).
 *
 * Records: DATA (29 B) when a device message is accepted, ACKED (13 B) after the Copy acknowledged it.
 * A message is pending after a restart if its DATA record has no ACKED record. The log is the
 * source of truth for the Original side; it is independent of Member B's AppendOnlyLog and only
 * shares the record format (LogFormat.h) and Crc32.
 *
 * Use: Open, then Recover exactly once (reads the whole file, cuts an invalid tail), then appends.
 * All methods are thread-safe (one internal lock); every record is written as one unit.
 *
 * Failure policy: the first failed append (write, flush or roll back) latches the log as failed.
 * After that every append returns false, so no new message is accepted without a durable record.
 * The latch also keeps the number of DATA records without ACKED at most PENDING_QUEUE_CAPACITY
 * (see Recover), so a restart can always put all pending messages back into the queue.
 */
class LocalLog
{
public:
    /** @brief Construct a closed log. */
    LocalLog();
    /** @brief Close the file if it is open. */
    ~LocalLog();
    LocalLog(const LocalLog&) = delete;
    LocalLog& operator=(const LocalLog&) = delete;

    /**
     * @brief Build the log path for queueName and create the data folder if it is missing.
     * Folder: ORIGINAL_DATA_DIR_ENV if set and not empty, otherwise DEFAULT_ORIGINAL_DATA_DIR next to
     * the running .exe. Only the last folder level is created; its parent must exist.
     * @param queueName Valid queue name (contract 13.1: [a-z0-9_-], so it is a safe file name).
     * @param path Caller-owned buffer that receives "<folder>\<queueName>.log".
     * @return false if an argument is invalid, the path does not fit or the folder cannot be created.
     */
    static bool BuildPath(const char* queueName, wchar_t* path, uint32_t capacity);

    /**
     * @brief Like BuildPath, for another file of the same queue: "<folder>\<queueName><extension>".
     * @param extension File extension with its dot, e.g. L".integrity".
     */
    static bool BuildDataFilePath(const char* queueName, const wchar_t* extension, wchar_t* path,
        uint32_t capacity);

    /**
     * @brief Open (or create) the log file. Other processes may read it but not write it.
     * @return false if the log is already open or the file cannot be opened.
     */
    bool Open(const wchar_t* path);

    /**
     * @brief Read the log from the start and rebuild the pending messages (call once, before any append).
     *
     * At the first incomplete record, unknown record type or wrong CRC the file is truncated there
     * (SetEndOfFile) and reading stops. DATA records must have strictly increasing messageIds;
     * an ACKED record for an unknown or already acknowledged ID is ignored.
     * @param pending Caller-owned array; receives the pending messages (DATA without ACKED) in ID order.
     *        It is also the work area while reading, so it must hold `capacity` entries.
     * @param pendingCount Receives the number of pending messages.
     * @param maxId Receives the highest messageId in the log (0 if the log has no records).
     * @param discardedBytes Receives the number of bytes cut off the end (may be NULL).
     * @return false on an I/O error, decreasing DATA IDs, or more than `capacity` pending messages;
     *         appends stay disabled then.
     */
    bool Recover(DataBody* pending, uint32_t capacity, uint32_t* pendingCount, uint64_t* maxId,
        uint64_t* discardedBytes);

    /**
     * @brief Append a DATA record and FlushFileBuffers. Returns only after the record is durable.
     * @return false if the log is not recovered, already failed, or the write or flush fails;
     *         the record is then rolled back (best effort) and the log is latched as failed.
     */
    bool AppendData(const DataBody& body);

    /**
     * @brief Append an ACKED record without a flush.
     * No flush is needed: if the record is lost in a crash, the message only counts as pending after
     * the restart and is sent again; the Copy recognizes the duplicate by messageId (contract 10).
     * @return false as for AppendData.
     */
    bool AppendAcked(uint64_t messageId);

    /** @brief Return true after an append failed (the latch described in the class comment). */
    bool IsFailed() const;

    /** @brief Close the file; appends fail afterwards. */
    void Close();

private:
    /** @brief Write one complete record at the end of the file, optionally flush. Caller holds lock_. */
    bool AppendRecordLocked(const uint8_t* record, uint32_t size, bool flush);

    HANDLE file_;
    uint64_t end_;          // offset of the end of the last complete record
    bool recovered_;        // Recover succeeded: appends are allowed
    bool failed_;           // latched after the first failed append
    mutable CriticalSection lock_;
};
