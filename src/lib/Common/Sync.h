#pragma once

// Namena: zajednicki Win32 omotac za kriticne sekcije, mutex handle-e, event-e i niti.
// Pravilo: svi deljeni resursi moraju da se zakljuvavaju preko Lock/ScopedLock.
// Ne koristi STL niti standardne C++ niti/sinhronizaciju.

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <Windows.h>

class CriticalSection
{
public:
    CriticalSection()
    {
        InitializeCriticalSection(&section_);
    }

    ~CriticalSection()
    {
        DeleteCriticalSection(&section_);
    }

    void Lock()
    {
        EnterCriticalSection(&section_);
    }

    void Unlock()
    {
        LeaveCriticalSection(&section_);
    }

    CriticalSection(const CriticalSection&) = delete;
    CriticalSection& operator=(const CriticalSection&) = delete;

private:
    CRITICAL_SECTION section_;
};

class Mutex
{
public:
    explicit Mutex(const wchar_t* name = NULL)
        : handle_(CreateMutexW(NULL, FALSE, name))
    {
    }

    ~Mutex()
    {
        if (handle_ != NULL)
        {
            CloseHandle(handle_);
            handle_ = NULL;
        }
    }

    bool Lock(DWORD timeoutMs = INFINITE)
    {
        return handle_ != NULL &&
            WaitForSingleObject(handle_, timeoutMs) == WAIT_OBJECT_0;
    }

    bool Unlock()
    {
        return handle_ != NULL && ReleaseMutex(handle_) != FALSE;
    }

    Mutex(const Mutex&) = delete;
    Mutex& operator=(const Mutex&) = delete;

private:
    HANDLE handle_;
};

template<typename Lockable>
class ScopedLock
{
public:
    explicit ScopedLock(Lockable& lockable)
        : lockable_(lockable)
    {
        lockable_.Lock();
    }

    ~ScopedLock()
    {
        lockable_.Unlock();
    }

    ScopedLock(const ScopedLock&) = delete;
    ScopedLock& operator=(const ScopedLock&) = delete;

private:
    Lockable& lockable_;
};

class Event
{
public:
    Event(bool manualReset, bool initialState)
        : handle_(CreateEventW(NULL, manualReset ? TRUE : FALSE, initialState ? TRUE : FALSE, NULL))
    {
    }

    ~Event()
    {
        if (handle_ != NULL)
        {
            CloseHandle(handle_);
            handle_ = NULL;
        }
    }

    bool Set()
    {
        return handle_ != NULL && SetEvent(handle_) != FALSE;
    }

    bool Reset()
    {
        return handle_ != NULL && ResetEvent(handle_) != FALSE;
    }

    DWORD Wait(DWORD timeoutMs)
    {
        if (handle_ == NULL)
        {
            return WAIT_FAILED;
        }
        return WaitForSingleObject(handle_, timeoutMs);
    }

    Event(const Event&) = delete;
    Event& operator=(const Event&) = delete;

private:
    HANDLE handle_;
};

class Thread
{
public:
    Thread()
        : handle_(NULL),
          threadId_(0)
    {
    }

    ~Thread()
    {
        if (handle_ != NULL)
        {
            CloseHandle(handle_);
            handle_ = NULL;
        }
    }

    bool Start(LPTHREAD_START_ROUTINE function, void* parameter)
    {
        if (IsRunning() || function == NULL)
        {
            return false;
        }

        handle_ = CreateThread(NULL, 0, function, parameter, 0, &threadId_);
        return handle_ != NULL;
    }

    DWORD Join()
    {
        if (handle_ == NULL)
        {
            return (DWORD)-1;
        }

        if (WaitForSingleObject(handle_, INFINITE) != WAIT_OBJECT_0)
        {
            return (DWORD)-1;
        }

        DWORD exitCode = (DWORD)-1;
        if (GetExitCodeThread(handle_, &exitCode) == FALSE)
        {
            return (DWORD)-1;
        }
        return exitCode;
    }

    bool IsRunning() const
    {
        if (handle_ == NULL)
        {
            return false;
        }

        DWORD exitCode = 0;
        return GetExitCodeThread(handle_, &exitCode) != FALSE &&
            exitCode == STILL_ACTIVE;
    }

    Thread(const Thread&) = delete;
    Thread& operator=(const Thread&) = delete;

private:
    HANDLE handle_;
    DWORD threadId_;
};
