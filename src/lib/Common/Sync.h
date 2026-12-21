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

    /** @brief Return the handle for WaitForMultipleObjects; the Event keeps ownership. NULL if creation failed. */
    HANDLE Handle() const
    {
        return handle_;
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
        if (handle_ != NULL)
        {
            CloseHandle(handle_);   // an earlier thread that has ended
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

/** @brief Owns one kernel handle and closes it. NULL means "no handle"; INVALID_HANDLE_VALUE is not supported. */
class ScopedHandle
{
public:
    explicit ScopedHandle(HANDLE handle = NULL)
        : handle_(handle)
    {
    }

    ~ScopedHandle()
    {
        Reset(NULL);
    }

    HANDLE Get() const
    {
        return handle_;
    }

    /** @brief Close the current handle and take ownership of another one (may be NULL). */
    void Reset(HANDLE handle)
    {
        if (handle_ != NULL && CloseHandle(handle_) == FALSE)
        {
            OutputDebugStringA("CloseHandle failed in ScopedHandle.\n");
        }
        handle_ = handle;
    }

    /** @brief Give up ownership without closing. */
    HANDLE Release()
    {
        HANDLE handle = handle_;
        handle_ = NULL;
        return handle;
    }

    ScopedHandle(const ScopedHandle&) = delete;
    ScopedHandle& operator=(const ScopedHandle&) = delete;

private:
    HANDLE handle_;
};

/**
 * @brief One object with its own thread that a WorkerList owns, joins and deletes.
 * Derive from it and implement Run. Run must return by itself once its owner signals the stop.
 */
class JoinableWorker
{
public:
    JoinableWorker()
        : finishedSignal_(NULL),
          finished_(0),
          next_(NULL)
    {
    }

    virtual ~JoinableWorker()
    {
    }

    JoinableWorker(const JoinableWorker&) = delete;
    JoinableWorker& operator=(const JoinableWorker&) = delete;

protected:
    virtual void Run() = 0;

private:
    friend class WorkerList;

    static DWORD WINAPI ThreadMain(LPVOID parameter)
    {
        JoinableWorker* worker = static_cast<JoinableWorker*>(parameter);
        Event* signal = worker->finishedSignal_;
        worker->Run();
        InterlockedExchange(&worker->finished_, 1);   // the owner may join and delete the worker from here on
        (void)signal->Set();
        return 0;
    }

    Thread thread_;
    Event* finishedSignal_;
    volatile LONG finished_;   // 1 once Run has returned
    JoinableWorker* next_;
};

/**
 * @brief Linked list of running workers. It owns every worker it has started: a worker is deleted only after
 * its thread was joined, so no thread ever outlives its object or the data shared by the workers.
 * Used by one thread only (the accept loop); no limit on the number of workers.
 */
class WorkerList
{
public:
    WorkerList()
        : head_(NULL),
          finishedSignal_(false, false)
    {
    }

    ~WorkerList()
    {
        JoinAll();
    }

    /**
     * @brief Start the worker's thread and take ownership of the worker.
     * @return false if the thread cannot be created; the caller then still owns the worker.
     */
    bool Start(JoinableWorker* worker)
    {
        worker->finishedSignal_ = &finishedSignal_;
        if (!worker->thread_.Start(JoinableWorker::ThreadMain, worker))
        {
            return false;
        }
        worker->next_ = head_;
        head_ = worker;
        return true;
    }

    /** @brief Auto-reset event, set whenever a worker finishes: call ReleaseFinished then. Owned by the list. */
    HANDLE FinishedEvent() const
    {
        return finishedSignal_.Handle();
    }

    /** @brief Join and delete every worker whose Run has returned. Does not wait for the others. */
    void ReleaseFinished()
    {
        JoinableWorker** link = &head_;
        while (*link != NULL)
        {
            JoinableWorker* worker = *link;
            if (InterlockedCompareExchange(&worker->finished_, 0, 0) == 0)
            {
                link = &worker->next_;
                continue;
            }
            *link = worker->next_;
            (void)worker->thread_.Join();   // only its last few instructions are left
            delete worker;
        }
    }

    /** @brief Wait for every worker, one after the other, and delete it. Signal the workers to stop first. */
    void JoinAll()
    {
        while (head_ != NULL)
        {
            JoinableWorker* worker = head_;
            head_ = worker->next_;
            (void)worker->thread_.Join();
            delete worker;
        }
    }

    /** @brief Return the number of workers that were not released yet. */
    unsigned int Count() const
    {
        unsigned int count = 0;
        for (const JoinableWorker* worker = head_; worker != NULL; worker = worker->next_)
        {
            ++count;
        }
        return count;
    }

    WorkerList(const WorkerList&) = delete;
    WorkerList& operator=(const WorkerList&) = delete;

private:
    JoinableWorker* head_;
    Event finishedSignal_;
};

/**
 * @brief Turns Ctrl+C, Ctrl+Break and closing the console window into one stop event for the whole process.
 *
 * Windows calls the handler on a thread of its own. It only sets the event, so a second signal changes nothing.
 * For CTRL_CLOSE_EVENT it then also waits for the main thread, because Windows ends the process as soon as
 * the handler returns (and after about 5 s in any case).
 * The handler stays installed until the process ends: without it, a late Ctrl+C would kill the process while it
 * is still cleaning up. The event therefore lives as long as the process and is closed by Windows.
 */
class ConsoleStop
{
public:
    /** @brief Install the handler; call once, on the main thread. @return the manual-reset event, NULL on error. */
    static HANDLE Install()
    {
        mainThreadId_ = GetCurrentThreadId();
        stopEvent_ = CreateEventW(NULL, TRUE, FALSE, NULL);
        if (stopEvent_ != NULL && SetConsoleCtrlHandler(Handler, TRUE) == FALSE)
        {
            CloseHandle(stopEvent_);
            stopEvent_ = NULL;
        }
        return stopEvent_;
    }

private:
    static BOOL WINAPI Handler(DWORD type)
    {
        if (type != CTRL_C_EVENT && type != CTRL_BREAK_EVENT && type != CTRL_CLOSE_EVENT)
        {
            return FALSE;
        }
        (void)SetEvent(stopEvent_);
        if (type == CTRL_CLOSE_EVENT)
        {
            // main returning ends the process and this thread with it, so this wait is never left early.
            HANDLE mainThread = OpenThread(SYNCHRONIZE, FALSE, mainThreadId_);
            if (mainThread != NULL)
            {
                (void)WaitForSingleObject(mainThread, INFINITE);
                CloseHandle(mainThread);
            }
        }
        return TRUE;
    }

    inline static HANDLE stopEvent_ = NULL;
    inline static DWORD mainThreadId_ = 0;
};
