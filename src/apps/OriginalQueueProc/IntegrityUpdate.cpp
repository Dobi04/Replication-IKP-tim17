#include "IntegrityUpdate.h"

#include <stdio.h>
#include <string.h>
#include <wchar.h>

bool ParseResponsePacket(const uint8_t* body, uint32_t length, ResponseHeader* header)
{
    ResponseHeader parsed;
    if (body == NULL || header == NULL || length < RESPONSE_HEADER_SIZE ||
        !DeserializeResponseHeader(body, &parsed) ||
        parsed.count > INTEGRITY_PACKET_MAX_RECORDS || parsed.isLast > 1 ||
        length != RESPONSE_HEADER_SIZE + (uint32_t)parsed.count * DATA_BODY_SIZE)
    {
        return false;
    }
    *header = parsed;
    return true;
}

IntegrityUpdate::IntegrityUpdate()
    : file_(INVALID_HANDLE_VALUE),
      state_(ATTEMPT_NONE),
      startCounter_(0),
      lastActivity_(0),
      synchronized_(0)
{
    path_[0] = L'\0';
    memset(&result_, 0, sizeof(result_));
}

IntegrityUpdate::~IntegrityUpdate()
{
    ScopedLock<CriticalSection> guard(lock_);
    (void)CloseFileLocked();
}

bool IntegrityUpdate::SetStagingPath(const wchar_t* path)
{
    ScopedLock<CriticalSection> guard(lock_);
    if (path == NULL || path[0] == L'\0' || wcslen(path) >= STAGING_PATH_CAPACITY)
    {
        return false;
    }
    return wcscpy_s(path_, STAGING_PATH_CAPACITY, path) == 0;
}

bool IntegrityUpdate::Begin()
{
    ScopedLock<CriticalSection> guard(lock_);
    if (path_[0] == L'\0' || state_ != ATTEMPT_NONE || IsSynchronized())
    {
        return false;
    }
    LARGE_INTEGER now;
    if (!QueryPerformanceCounter(&now))
    {
        return false;
    }
    // CREATE_ALWAYS truncates what an earlier start or attempt left behind.
    file_ = CreateFileW(path_, GENERIC_WRITE, FILE_SHARE_READ, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    if (file_ == INVALID_HANDLE_VALUE)
    {
        printf("[IntegrityUpdate] cannot create the staging file: %lu\n", GetLastError());
        return false;
    }
    memset(&result_, 0, sizeof(result_));
    startCounter_ = now.QuadPart;
    lastActivity_ = GetTickCount64();
    state_ = ATTEMPT_RUNNING;
    return true;
}

bool IntegrityUpdate::IsRunning() const
{
    ScopedLock<CriticalSection> guard(lock_);
    return state_ == ATTEMPT_RUNNING;
}

bool IntegrityUpdate::ProcessPacket(const uint8_t* body, uint32_t length)
{
    ScopedLock<CriticalSection> guard(lock_);
    ResponseHeader header;
    if (state_ != ATTEMPT_RUNNING || !ParseResponsePacket(body, length, &header))
    {
        return false;
    }

    const uint8_t* records = body + RESPONSE_HEADER_SIZE;
    uint64_t maxId = result_.maxIdCopy;
    for (uint32_t i = 0; i < header.count; ++i)
    {
        DataBody record;
        if (!DeserializeDataBody(records + i * DATA_BODY_SIZE, &record) ||
            record.messageId == 0 || record.messageId == UINT64_MAX)
        {
            return false;
        }
        if (record.messageId > maxId)
        {
            maxId = record.messageId;
        }
    }

    DWORD size = (DWORD)header.count * DATA_BODY_SIZE;
    DWORD written = 0;
    if (size > 0 && (!WriteFile(file_, records, size, &written, NULL) || written != size))
    {
        printf("[IntegrityUpdate] cannot write the staging file: %lu\n", GetLastError());
        return false;
    }

    result_.maxIdCopy = maxId;
    result_.records += header.count;
    ++result_.packets;
    lastActivity_ = GetTickCount64();
    if (header.isLast == 1)
    {
        LARGE_INTEGER now;
        LARGE_INTEGER frequency;
        if (!CloseFileLocked() || !QueryPerformanceCounter(&now) || !QueryPerformanceFrequency(&frequency))
        {
            return false;
        }
        result_.durationMs = (uint32_t)((now.QuadPart - startCounter_) * 1000 / frequency.QuadPart);
        state_ = ATTEMPT_COMPLETE;
    }
    return true;
}

bool IntegrityUpdate::IsComplete(IntegrityResult* result) const
{
    ScopedLock<CriticalSection> guard(lock_);
    if (state_ != ATTEMPT_COMPLETE)
    {
        return false;
    }
    if (result != NULL)
    {
        *result = result_;
    }
    return true;
}

ULONGLONG IntegrityUpdate::LastActivityTick() const
{
    ScopedLock<CriticalSection> guard(lock_);
    return lastActivity_;
}

void IntegrityUpdate::Abort()
{
    ScopedLock<CriticalSection> guard(lock_);
    if (!IsSynchronized())
    {
        (void)CloseFileLocked();
        state_ = ATTEMPT_NONE;
    }
}

void IntegrityUpdate::MarkSynchronized()
{
    InterlockedExchange(&synchronized_, 1);
}

bool IntegrityUpdate::IsSynchronized() const
{
    // InterlockedCompareExchange with equal values is an atomic read with a full barrier.
    return InterlockedCompareExchange(const_cast<volatile LONG*>(&synchronized_), 0, 0) != 0;
}

bool IntegrityUpdate::CloseFileLocked()
{
    if (file_ == INVALID_HANDLE_VALUE)
    {
        return true;
    }
    bool closed = CloseHandle(file_) != FALSE;
    if (!closed)
    {
        printf("[IntegrityUpdate] cannot close the staging file: %lu\n", GetLastError());
    }
    file_ = INVALID_HANDLE_VALUE;
    return closed;
}
