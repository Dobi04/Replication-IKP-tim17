#include "ProcessLauncher.h"

#include "Common/ByteOrder.h"
#include "Common/Constants.h"
#include "Common/QueueName.h"
#include "Common/ReadyPipe.h"
#include "Common/Sync.h"

#include <stdio.h>
#include <string.h>

/** @brief Handles a queue process inherits: ready pipe, stop event, master process. */
#define INHERITED_HANDLE_COUNT 3
/** @brief Poll interval while waiting for the queue process to report its port. */
#define READY_POLL_INTERVAL_MS 10

/**
 * @brief Wait until READY_PORT_SIZE bytes arrive on the pipe, the timeout expires or cancelEvent is set.
 * The parent no longer holds the write end, so a child that exits without reporting
 * shows up as a failed PeekNamedPipe (broken pipe) instead of a full timeout.
 */
static bool WaitForReadyPort(HANDLE readEnd, uint32_t timeoutMs, HANDLE cancelEvent, uint16_t* port)
{
    ULONGLONG deadline = GetTickCount64() + timeoutMs;
    for (;;)
    {
        DWORD available = 0;
        if (!PeekNamedPipe(readEnd, NULL, 0, NULL, &available, NULL))
        {
            return false;
        }

        if (available >= READY_PORT_SIZE)   // the whole report is there, so ReadFile will not block
        {
            uint8_t bytes[READY_PORT_SIZE];
            DWORD read = 0;
            if (!ReadFile(readEnd, bytes, READY_PORT_SIZE, &read, NULL) || read != READY_PORT_SIZE)
            {
                return false;
            }
            *port = ReadUint16Be(bytes);
            return *port != 0;   // port 0 is never a valid report
        }

        if (GetTickCount64() >= deadline)
        {
            return false;
        }
        // Anonymous pipes have no overlapped I/O, so poll instead of a timed read.
        if (cancelEvent == NULL)
        {
            Sleep(READY_POLL_INTERVAL_MS);
        }
        else if (WaitForSingleObject(cancelEvent, READY_POLL_INTERVAL_MS) != WAIT_TIMEOUT)
        {
            return false;
        }
    }
}

/** @brief Start the process so that it inherits only the given handles (PROC_THREAD_ATTRIBUTE_HANDLE_LIST). */
static bool StartWithInheritedHandles(char* commandLine, HANDLE* handles, PROCESS_INFORMATION* processInfo)
{
    SIZE_T attributeSize = 0;
    InitializeProcThreadAttributeList(NULL, 1, 0, &attributeSize);   // fails by design, returns the size

    LPPROC_THREAD_ATTRIBUTE_LIST attributes =
        (LPPROC_THREAD_ATTRIBUTE_LIST)HeapAlloc(GetProcessHeap(), 0, attributeSize);
    if (attributes == NULL)
    {
        return false;
    }

    bool started = false;
    if (InitializeProcThreadAttributeList(attributes, 1, 0, &attributeSize))
    {
        if (UpdateProcThreadAttribute(attributes, 0, PROC_THREAD_ATTRIBUTE_HANDLE_LIST,
            handles, INHERITED_HANDLE_COUNT * sizeof(handles[0]), NULL, NULL))
        {
            STARTUPINFOEXA startup;
            memset(&startup, 0, sizeof(startup));
            startup.StartupInfo.cb = sizeof(startup);
            startup.lpAttributeList = attributes;

            started = CreateProcessA(NULL, commandLine, NULL, NULL, TRUE, EXTENDED_STARTUPINFO_PRESENT,
                NULL, NULL, &startup.StartupInfo, processInfo) != FALSE;
        }
        DeleteProcThreadAttributeList(attributes);
    }
    HeapFree(GetProcessHeap(), 0, attributes);
    return started;
}

/** @brief Create an inheritable duplicate of source that allows only waiting. NULL on error. */
static HANDLE DuplicateForChild(HANDLE source)
{
    HANDLE duplicate = NULL;
    if (!DuplicateHandle(GetCurrentProcess(), source, GetCurrentProcess(), &duplicate, SYNCHRONIZE, TRUE, 0))
    {
        return NULL;
    }
    return duplicate;
}

/** @brief End a child whose launch failed; never leave a half-started process behind. */
static void EndFailedChild(HANDLE process, HANDLE stopEvent, HANDLE cancelEvent)
{
    if (cancelEvent != NULL && WaitForSingleObject(cancelEvent, 0) == WAIT_OBJECT_0 && SetEvent(stopEvent) &&
        WaitForSingleObject(process, LAUNCH_ABORT_WAIT_MS) == WAIT_OBJECT_0)
    {
        return;   // the master is stopping and the child has followed
    }
    if (WaitForSingleObject(process, 0) == WAIT_OBJECT_0)
    {
        return;   // it has already exited
    }
    if (!TerminateProcess(process, 1))
    {
        printf("[ProcessLauncher] TerminateProcess failed: %lu\n", GetLastError());
        return;
    }
    printf("[ProcessLauncher] terminated a queue process that did not become ready\n");
    (void)WaitForSingleObject(process, LAUNCH_ABORT_WAIT_MS);   // its files and sockets are free after this
}

bool ProcessLauncher::Launch(const char* executablePath, const char* queueName, uint32_t timeoutMs,
    HANDLE cancelEvent, LaunchedProcess* launched) const
{
    if (executablePath == NULL || launched == NULL || !IsValidQueueName(queueName))
    {
        return false;
    }

    // Everything is created non-inheritable; only the three handles for the child are inheritable.
    HANDLE rawReadEnd = NULL;
    HANDLE rawWriteEnd = NULL;
    if (!CreatePipe(&rawReadEnd, &rawWriteEnd, NULL, 0))
    {
        return false;
    }
    ScopedHandle readEnd(rawReadEnd);
    ScopedHandle writeEnd(rawWriteEnd);
    ScopedHandle stopEvent(CreateEventW(NULL, TRUE, FALSE, NULL));
    if (stopEvent.Get() == NULL || !SetHandleInformation(writeEnd.Get(), HANDLE_FLAG_INHERIT, HANDLE_FLAG_INHERIT))
    {
        return false;
    }
    ScopedHandle childStopEvent(DuplicateForChild(stopEvent.Get()));
    ScopedHandle childParentProcess(DuplicateForChild(GetCurrentProcess()));
    if (childStopEvent.Get() == NULL || childParentProcess.Get() == NULL)
    {
        return false;
    }

    // The handle values are valid in the child because an inherited handle keeps its value.
    // CreateProcessA may modify the command line, so it must be a writable buffer.
    char commandLine[MAX_PATH + QUEUE_NAME_MAX + 160];
    int length = snprintf(commandLine, sizeof(commandLine), "\"%s\" %s %s %s %llu %s %llu %s %llu",
        executablePath, QUEUE_PROC_ARG_QUEUE, queueName,
        QUEUE_PROC_ARG_READY_PIPE, (unsigned long long)(uintptr_t)writeEnd.Get(),
        QUEUE_PROC_ARG_STOP_EVENT, (unsigned long long)(uintptr_t)childStopEvent.Get(),
        QUEUE_PROC_ARG_PARENT_PROCESS, (unsigned long long)(uintptr_t)childParentProcess.Get());

    PROCESS_INFORMATION processInfo;
    memset(&processInfo, 0, sizeof(processInfo));
    HANDLE inherited[INHERITED_HANDLE_COUNT] = { writeEnd.Get(), childStopEvent.Get(), childParentProcess.Get() };
    // A truncated command line (very long path) is rejected instead of started.
    bool started = length > 0 && (size_t)length < sizeof(commandLine) &&
        StartWithInheritedHandles(commandLine, inherited, &processInfo);

    writeEnd.Reset(NULL);   // the child has its own copy now; its exit then shows up as a broken pipe
    if (!started)
    {
        return false;
    }
    ScopedHandle process(processInfo.hProcess);
    ScopedHandle thread(processInfo.hThread);

    uint16_t port = 0;
    if (!WaitForReadyPort(readEnd.Get(), timeoutMs, cancelEvent, &port))
    {
        EndFailedChild(process.Get(), stopEvent.Get(), cancelEvent);
        return false;
    }
    launched->processId = processInfo.dwProcessId;
    launched->port = port;
    launched->process = process.Release();
    launched->stopEvent = stopEvent.Release();
    return true;
}
