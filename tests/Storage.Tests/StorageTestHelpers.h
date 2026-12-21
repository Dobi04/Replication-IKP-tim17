#pragma once

#include "Common/LogFormat.h"
#include "Common/Protocol.h"
#include "Storage/AppendOnlyLog.h"

#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <stdio.h>

/** @brief Build a log path in the temp folder and delete any file left there by an earlier run. */
inline void MakeLogPath(const char* name, char* path, size_t size)
{
    char directory[MAX_PATH] = {};
    GetTempPathA(MAX_PATH, directory);
    snprintf(path, size, "%sikp17-storage-%s.log", directory, name);
    DeleteFileA(path);
}

/** @brief A message with every field derived from its ID, so a read-back can be checked field by field. */
inline DataBody MakeMessage(uint64_t messageId)
{
    DataBody body;
    body.messageId = messageId;
    body.deviceNumber = static_cast<uint32_t>(messageId % 100);
    body.current = 0.5f * static_cast<float>(messageId);
    body.voltage = 230.0f;
    body.power = 1.25f * static_cast<float>(messageId);
    return body;
}

/** @brief True when every field of two messages is equal. */
inline bool SameMessage(const DataBody& a, const DataBody& b)
{
    return a.messageId == b.messageId && a.deviceNumber == b.deviceNumber
        && a.current == b.current && a.voltage == b.voltage && a.power == b.power;
}

/** @brief Append messages with IDs first .. first + count - 1, flush and close the log. */
inline bool WriteSequentialLog(const char* path, uint64_t first, uint32_t count)
{
    AppendOnlyLog log;
    if (!log.Open(path))
    {
        return false;
    }
    DataBody batch[WRITE_BATCH_MAX];
    uint32_t written = 0;
    while (written < count)
    {
        uint32_t chunk = count - written < WRITE_BATCH_MAX ? count - written : WRITE_BATCH_MAX;
        for (uint32_t i = 0; i < chunk; ++i)
        {
            batch[i] = MakeMessage(first + written + i);
        }
        if (!log.AppendBatch(batch, chunk))
        {
            return false;
        }
        written += chunk;
    }
    return log.Flush();
}

/** @brief Return the file size in bytes, or -1 if the file cannot be read. */
inline long long FileSize(const char* path)
{
    WIN32_FILE_ATTRIBUTE_DATA data;
    if (!GetFileAttributesExA(path, GetFileExInfoStandard, &data))
    {
        return -1;
    }
    return (static_cast<long long>(data.nFileSizeHigh) << 32) | data.nFileSizeLow;
}

/** @brief Write raw bytes at an offset (-1 = end of file), to simulate damage. */
inline bool WriteRawBytes(const char* path, long long offset, const void* bytes, DWORD size)
{
    HANDLE file = CreateFileA(path, GENERIC_WRITE, 0, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file == INVALID_HANDLE_VALUE)
    {
        return false;
    }
    LARGE_INTEGER position;
    position.QuadPart = offset < 0 ? 0 : offset;
    DWORD written = 0;
    bool ok = SetFilePointerEx(file, position, nullptr, offset < 0 ? FILE_END : FILE_BEGIN)
        && WriteFile(file, bytes, size, &written, nullptr) && written == size;
    CloseHandle(file);
    return ok;
}

/** @brief Cut the file to a size, to simulate a write that stopped in the middle of a record. */
inline bool CutFile(const char* path, long long size)
{
    HANDLE file = CreateFileA(path, GENERIC_WRITE, 0, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file == INVALID_HANDLE_VALUE)
    {
        return false;
    }
    LARGE_INTEGER position;
    position.QuadPart = size;
    bool ok = SetFilePointerEx(file, position, nullptr, FILE_BEGIN) && SetEndOfFile(file);
    CloseHandle(file);
    return ok;
}
