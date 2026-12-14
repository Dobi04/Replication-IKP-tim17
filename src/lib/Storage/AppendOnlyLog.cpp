#include "AppendOnlyLog.h"
#include "Common/ByteOrder.h"
#include "Common/LogFormat.h"

#define WIN32_LEAN_AND_MEAN
#include <windows.h>

struct AppendOnlyLogImpl
{
    HANDLE file;
};

// Reads records from the start of the file. Stops at the end of the file or at the first
// incomplete record, record of another type or record with a wrong CRC. validEnd receives the
// offset just past the last valid record. Returns false on a read error or when callback
// returned false; callback may be null (Open only needs validEnd).
static bool ReadRecords(HANDLE file, LogRecordCallback callback, void* context, LONGLONG* validEnd)
{
    LARGE_INTEGER start = {};
    *validEnd = 0;

    if (!SetFilePointerEx(file, start, nullptr, FILE_BEGIN))
        return false;

    uint8_t record[LOG_DATA_RECORD_SIZE];

    while (true)
    {
        DWORD bytesRead = 0;

        if (!ReadFile(file, record, LOG_DATA_RECORD_SIZE, &bytesRead, nullptr))
            return false;

        if (bytesRead < LOG_DATA_RECORD_SIZE)
            return true;

        if (record[0] != LOG_RECORD_DATA)
            return true;

        if (Crc32(record, 1 + DATA_BODY_SIZE) != ReadUint32Be(record + 1 + DATA_BODY_SIZE))
            return true;

        *validEnd += LOG_DATA_RECORD_SIZE;

        if (callback != nullptr)
        {
            DataBody body;
            DeserializeDataBody(record + 1, &body);

            if (!callback(&body, context))
                return false;
        }
    }
}

AppendOnlyLog::AppendOnlyLog()
{
    AppendOnlyLogImpl* impl = new AppendOnlyLogImpl;

    impl->file = INVALID_HANDLE_VALUE;

    implementation = impl;
}

AppendOnlyLog::~AppendOnlyLog()
{
    Close();

    delete static_cast<AppendOnlyLogImpl*>(implementation);
}

bool AppendOnlyLog::Open(const char* path)
{
    AppendOnlyLogImpl* impl = static_cast<AppendOnlyLogImpl*>(implementation);

    if (path == nullptr || impl->file != INVALID_HANDLE_VALUE)
        return false;

    HANDLE file = CreateFileA(
        path,
        GENERIC_READ | GENERIC_WRITE,
        FILE_SHARE_READ,
        nullptr,
        OPEN_ALWAYS,
        FILE_ATTRIBUTE_NORMAL,
        nullptr);

    if (file == INVALID_HANDLE_VALUE)
        return false;

    // Cut off a damaged tail so the next append follows the last valid record.
    LARGE_INTEGER validEnd = {};

    if (!ReadRecords(file, nullptr, nullptr, &validEnd.QuadPart)
        || !SetFilePointerEx(file, validEnd, nullptr, FILE_BEGIN)
        || !SetEndOfFile(file))
    {
        CloseHandle(file);
        return false;
    }

    impl->file = file;

    return true;
}

bool AppendOnlyLog::AppendBatch(const DataBody* records, uint32_t count)
{
    AppendOnlyLogImpl* impl = static_cast<AppendOnlyLogImpl*>(implementation);

    if (impl->file == INVALID_HANDLE_VALUE || (records == nullptr && count > 0))
        return false;

    // One WriteFile per WRITE_BATCH_MAX records.
    uint8_t buffer[WRITE_BATCH_MAX * LOG_DATA_RECORD_SIZE];
    uint32_t done = 0;

    while (done < count)
    {
        uint32_t chunk = count - done;

        if (chunk > WRITE_BATCH_MAX)
            chunk = WRITE_BATCH_MAX;

        for (uint32_t i = 0; i < chunk; i++)
        {
            uint8_t* record = buffer + i * LOG_DATA_RECORD_SIZE;

            record[0] = LOG_RECORD_DATA;
            SerializeDataBody(&records[done + i], record + 1);
            WriteUint32Be(record + 1 + DATA_BODY_SIZE, Crc32(record, 1 + DATA_BODY_SIZE));
        }

        DWORD size = chunk * LOG_DATA_RECORD_SIZE;
        DWORD written = 0;

        if (!WriteFile(impl->file, buffer, size, &written, nullptr) || written != size)
            return false;

        done += chunk;
    }

    return true;
}

bool AppendOnlyLog::Flush()
{
    AppendOnlyLogImpl* impl = static_cast<AppendOnlyLogImpl*>(implementation);

    if (impl->file == INVALID_HANDLE_VALUE)
        return false;

    return FlushFileBuffers(impl->file) != 0;
}

bool AppendOnlyLog::ReadAll(LogRecordCallback callback, void* context)
{
    AppendOnlyLogImpl* impl = static_cast<AppendOnlyLogImpl*>(implementation);

    if (impl->file == INVALID_HANDLE_VALUE || callback == nullptr)
        return false;

    LONGLONG validEnd = 0;
    bool completed = ReadRecords(impl->file, callback, context, &validEnd);

    // Move back to the end so the next AppendBatch appends.
    LARGE_INTEGER zero = {};

    if (!SetFilePointerEx(impl->file, zero, nullptr, FILE_END))
        return false;

    return completed;
}

void AppendOnlyLog::Close()
{
    AppendOnlyLogImpl* impl = static_cast<AppendOnlyLogImpl*>(implementation);

    if (impl->file != INVALID_HANDLE_VALUE)
    {
        CloseHandle(impl->file);
        impl->file = INVALID_HANDLE_VALUE;
    }
}
