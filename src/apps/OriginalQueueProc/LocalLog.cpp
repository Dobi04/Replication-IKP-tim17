#include "LocalLog.h"

#include "Common/ByteOrder.h"
#include "Common/LogFormat.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>

/** @brief Size of the read buffer used by Recover (allocated for the call, then freed). */
#define RECOVER_READ_BUFFER_SIZE 65536
/** @brief Largest record in the log. */
#define LOG_MAX_RECORD_SIZE LOG_DATA_RECORD_SIZE

static_assert(LOG_DATA_RECORD_SIZE >= LOG_ACKED_RECORD_SIZE, "DATA is the largest record");

/** @brief Sequential buffered reader over a file handle; reads from the current file position. */
struct LogReader
{
    HANDLE file;
    uint8_t* buffer;     // RECOVER_READ_BUFFER_SIZE bytes, owned by Recover
    DWORD filled;
    DWORD position;
    bool error;          // a ReadFile call failed

    /** @brief Copy up to length bytes into out; returns how many were copied (less only at EOF or error). */
    uint32_t Read(uint8_t* out, uint32_t length)
    {
        uint32_t copied = 0;
        while (copied < length)
        {
            if (position == filled)
            {
                DWORD read = 0;
                if (!ReadFile(file, buffer, RECOVER_READ_BUFFER_SIZE, &read, NULL))
                {
                    error = true;
                    return copied;
                }
                if (read == 0)
                {
                    return copied;   // end of file
                }
                filled = read;
                position = 0;
            }
            uint32_t chunk = filled - position;
            if (chunk > length - copied)
            {
                chunk = length - copied;
            }
            memcpy(out + copied, buffer + position, chunk);
            position += chunk;
            copied += chunk;
        }
        return copied;
    }
};

/**
 * @brief Pending messages while the log is replayed: IDs ascending, removed entries become holes
 * (messageId 0, never a real ID). Lives in the caller's array, so memory stays bounded.
 */
struct PendingTracker
{
    DataBody* entries;
    uint32_t capacity;
    uint32_t used;     // entries[0..used) hold live entries and holes
    uint32_t first;    // index of the first live entry (holes before it are skipped)
    uint32_t live;

    /** @brief Move the live entries to the front, dropping holes. */
    void Compact()
    {
        uint32_t target = 0;
        for (uint32_t i = first; i < used; ++i)
        {
            if (entries[i].messageId != 0)
            {
                entries[target++] = entries[i];
            }
        }
        used = target;
        first = 0;
    }

    /** @brief Add a DATA record; false if more than capacity messages are pending. */
    bool Add(const DataBody& body)
    {
        if (used == capacity)
        {
            Compact();
            if (used == capacity)
            {
                return false;
            }
        }
        entries[used++] = body;
        ++live;
        return true;
    }

    /**
     * @brief Mark messageId as acknowledged; false if it is not pending.
     * Linear scan from the first live entry, stopping at a larger ID: ACKs follow the send order
     * closely, so the match is almost always near the front.
     */
    bool Remove(uint64_t messageId)
    {
        for (uint32_t i = first; i < used; ++i)
        {
            uint64_t id = entries[i].messageId;
            if (id == messageId)
            {
                entries[i].messageId = 0;
                --live;
                while (first < used && entries[first].messageId == 0)
                {
                    ++first;
                }
                return true;
            }
            if (id > messageId)
            {
                return false;   // IDs are ascending: it is not pending
            }
        }
        return false;
    }
};

LocalLog::LocalLog()
    : file_(INVALID_HANDLE_VALUE),
      end_(0),
      recovered_(false),
      failed_(false)
{
}

LocalLog::~LocalLog()
{
    Close();
}

bool LocalLog::BuildPath(const char* queueName, wchar_t* path, uint32_t capacity)
{
    return BuildDataFilePath(queueName, L".log", path, capacity);
}

bool LocalLog::BuildDataFilePath(const char* queueName, const wchar_t* extension, wchar_t* path,
    uint32_t capacity)
{
    if (queueName == NULL || queueName[0] == '\0' || extension == NULL || path == NULL || capacity == 0)
    {
        return false;
    }

    // Folder: the environment variable if set and not empty...
    DWORD length = GetEnvironmentVariableW(ORIGINAL_DATA_DIR_ENV, path, capacity);
    if (length >= capacity)
    {
        return false;   // does not fit
    }
    if (length == 0)
    {
        // ...otherwise "original-data" next to the executable.
        length = GetModuleFileNameW(NULL, path, capacity);
        if (length == 0 || length >= capacity)
        {
            return false;
        }
        wchar_t* lastSlash = wcsrchr(path, L'\\');
        if (lastSlash == NULL)
        {
            return false;
        }
        lastSlash[1] = L'\0';
        if (wcscat_s(path, capacity, DEFAULT_ORIGINAL_DATA_DIR) != 0)
        {
            return false;
        }
    }

    // Remove one trailing separator, so "dir\" and "dir" give the same path.
    size_t folderLength = wcslen(path);
    if (folderLength > 1 && (path[folderLength - 1] == L'\\' || path[folderLength - 1] == L'/'))
    {
        path[folderLength - 1] = L'\0';
    }

    if (!CreateDirectoryW(path, NULL) && GetLastError() != ERROR_ALREADY_EXISTS)
    {
        return false;
    }

    // "<folder>\<queue><extension>"; queue names are ASCII [a-z0-9_-] (contract 13.1).
    if (wcscat_s(path, capacity, L"\\") != 0)
    {
        return false;
    }
    size_t position = wcslen(path);
    for (const char* c = queueName; *c != '\0'; ++c)
    {
        if (position + 1 >= capacity)
        {
            return false;
        }
        path[position++] = (wchar_t)(unsigned char)*c;
    }
    path[position] = L'\0';
    return wcscat_s(path, capacity, extension) == 0;
}

bool LocalLog::Open(const wchar_t* path)
{
    ScopedLock<CriticalSection> guard(lock_);
    if (path == NULL || file_ != INVALID_HANDLE_VALUE)
    {
        return false;
    }
    // FILE_SHARE_READ: tests and tools may read the log; a second writer (another process for the
    // same queue and folder) is refused.
    file_ = CreateFileW(path, GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ, NULL, OPEN_ALWAYS,
        FILE_ATTRIBUTE_NORMAL, NULL);
    if (file_ == INVALID_HANDLE_VALUE)
    {
        return false;
    }
    end_ = 0;
    recovered_ = false;
    failed_ = false;
    return true;
}

/** @brief Move the file pointer to an absolute offset; false on error. */
static bool SeekTo(HANDLE file, uint64_t offset)
{
    LARGE_INTEGER distance;
    distance.QuadPart = (LONGLONG)offset;
    return SetFilePointerEx(file, distance, NULL, FILE_BEGIN) != FALSE;
}

bool LocalLog::Recover(DataBody* pending, uint32_t capacity, uint32_t* pendingCount, uint64_t* maxId,
    uint64_t* discardedBytes)
{
    ScopedLock<CriticalSection> guard(lock_);
    if (file_ == INVALID_HANDLE_VALUE || recovered_ || pending == NULL || capacity == 0 ||
        pendingCount == NULL || maxId == NULL)
    {
        return false;
    }

    LARGE_INTEGER size;
    if (!GetFileSizeEx(file_, &size) || !SeekTo(file_, 0))
    {
        return false;
    }

    LogReader reader;
    reader.file = file_;
    reader.buffer = (uint8_t*)malloc(RECOVER_READ_BUFFER_SIZE);   // freed below on every path
    reader.filled = 0;
    reader.position = 0;
    reader.error = false;
    if (reader.buffer == NULL)
    {
        return false;
    }

    PendingTracker tracker;
    tracker.entries = pending;
    tracker.capacity = capacity;
    tracker.used = 0;
    tracker.first = 0;
    tracker.live = 0;

    uint64_t validEnd = 0;
    uint64_t lastDataId = 0;   // DATA IDs increase, so this is also the highest ID in the log
    bool ok = true;
    for (;;)
    {
        uint8_t record[LOG_MAX_RECORD_SIZE];
        if (reader.Read(record, 1) != 1)
        {
            break;   // clean end of file (or a read error, checked below)
        }

        uint32_t recordSize = 0;
        if (record[0] == LOG_RECORD_DATA)
        {
            recordSize = LOG_DATA_RECORD_SIZE;
        }
        else if (record[0] == LOG_RECORD_ACKED)
        {
            recordSize = LOG_ACKED_RECORD_SIZE;
        }
        else
        {
            break;   // unknown type: invalid tail
        }

        if (reader.Read(record + 1, recordSize - 1) != recordSize - 1)
        {
            break;   // incomplete record: invalid tail
        }
        uint32_t payloadEnd = recordSize - LOG_CRC_SIZE;
        if (Crc32(record, payloadEnd) != ReadUint32Be(record + payloadEnd))
        {
            break;   // wrong CRC: invalid tail
        }

        if (record[0] == LOG_RECORD_DATA)
        {
            DataBody body;
            if (!DeserializeDataBody(record + 1, &body) || body.messageId <= lastDataId)
            {
                printf("[LocalLog] DATA record with messageId %llu after %llu: the log is out of order\n",
                    (unsigned long long)body.messageId, (unsigned long long)lastDataId);
                ok = false;
                break;
            }
            lastDataId = body.messageId;
            if (!tracker.Add(body))
            {
                printf("[LocalLog] more than %u pending messages in the log\n", (unsigned int)capacity);
                ok = false;
                break;
            }
        }
        else
        {
            AckBody ack;
            if (!DeserializeAckBody(record + 1, &ack))
            {
                ok = false;
                break;
            }
            (void)tracker.Remove(ack.messageId);   // unknown or repeated ACKED: nothing to do
        }

        validEnd += recordSize;
    }
    free(reader.buffer);

    if (!ok || reader.error)
    {
        return false;
    }

    // Cut the invalid tail, so new records follow the last valid one.
    uint64_t fileSize = (uint64_t)size.QuadPart;
    if (validEnd < fileSize)
    {
        if (!SeekTo(file_, validEnd) || !SetEndOfFile(file_) || !FlushFileBuffers(file_))
        {
            return false;
        }
    }
    if (!SeekTo(file_, validEnd))
    {
        return false;
    }

    tracker.Compact();
    *pendingCount = tracker.used;
    *maxId = lastDataId;
    if (discardedBytes != NULL)
    {
        *discardedBytes = fileSize - validEnd;
    }
    end_ = validEnd;
    recovered_ = true;
    return true;
}

bool LocalLog::AppendRecordLocked(const uint8_t* record, uint32_t size, bool flush)
{
    if (file_ == INVALID_HANDLE_VALUE || !recovered_ || failed_)
    {
        return false;
    }

    DWORD written = 0;
    bool ok = WriteFile(file_, record, size, &written, NULL) != FALSE && written == size;
    if (ok && flush)
    {
        ok = FlushFileBuffers(file_) != FALSE;
    }
    if (ok)
    {
        end_ += size;
        return true;
    }

    // Roll back a partly written record, so later reads do not stop in front of it. Even if the
    // roll back fails, Recover cuts the broken record. Latch the failure either way (class comment).
    DWORD error = GetLastError();
    failed_ = true;
    bool rolledBack = SeekTo(file_, end_) && SetEndOfFile(file_);
    printf("[LocalLog] append failed (error %lu)%s; no more messages are accepted\n",
        error, rolledBack ? "" : ", roll back failed");
    return false;
}

bool LocalLog::AppendData(const DataBody& body)
{
    uint8_t record[LOG_DATA_RECORD_SIZE];
    record[0] = LOG_RECORD_DATA;
    if (!SerializeDataBody(&body, record + 1))
    {
        return false;
    }
    WriteUint32Be(record + 1 + DATA_BODY_SIZE, Crc32(record, 1 + DATA_BODY_SIZE));

    ScopedLock<CriticalSection> guard(lock_);
    return AppendRecordLocked(record, sizeof(record), true);
}

bool LocalLog::AppendAcked(uint64_t messageId)
{
    AckBody ack;
    ack.messageId = messageId;
    uint8_t record[LOG_ACKED_RECORD_SIZE];
    record[0] = LOG_RECORD_ACKED;
    if (!SerializeAckBody(&ack, record + 1))
    {
        return false;
    }
    WriteUint32Be(record + 1 + ACK_BODY_SIZE, Crc32(record, 1 + ACK_BODY_SIZE));

    ScopedLock<CriticalSection> guard(lock_);
    return AppendRecordLocked(record, sizeof(record), false);
}

bool LocalLog::IsFailed() const
{
    ScopedLock<CriticalSection> guard(lock_);
    return failed_;
}

void LocalLog::Close()
{
    ScopedLock<CriticalSection> guard(lock_);
    if (file_ != INVALID_HANDLE_VALUE)
    {
        if (!CloseHandle(file_))
        {
            printf("[LocalLog] CloseHandle failed: %lu\n", GetLastError());
        }
        file_ = INVALID_HANDLE_VALUE;
    }
    recovered_ = false;
}
