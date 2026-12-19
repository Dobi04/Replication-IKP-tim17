#include "ProcessLauncher.h"

#include "Common/ByteOrder.h"
#include "Common/Constants.h"
#include "Common/QueueName.h"
#include "Common/ReadyPipe.h"

#include <stdio.h>
#include <string.h>

/** @brief Poll interval while waiting for the queue process to report its port. */
#define READY_POLL_INTERVAL_MS 10

/**
 * @brief Wait until READY_PORT_SIZE bytes arrive on the pipe or the timeout expires.
 * The parent no longer holds the write end, so a child that exits without reporting
 * shows up as a failed PeekNamedPipe (broken pipe) instead of a full timeout.
 */
static bool WaitForReadyPort(HANDLE readEnd, uint32_t timeoutMs, uint16_t* port)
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
        Sleep(READY_POLL_INTERVAL_MS);   // anonymous pipes have no overlapped I/O, so poll instead of a timed read
    }
}

/** @brief Start the process so that it inherits only writeEnd (PROC_THREAD_ATTRIBUTE_HANDLE_LIST). */
static bool StartWithInheritedPipe(char* commandLine, HANDLE writeEnd, PROCESS_INFORMATION* processInfo)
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
            &writeEnd, sizeof(writeEnd), NULL, NULL))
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

bool ProcessLauncher::Launch(const char* executablePath, const char* queueName, uint32_t timeoutMs,
    uint32_t* processId, uint16_t* port) const
{
    if (executablePath == NULL || processId == NULL || port == NULL || !IsValidQueueName(queueName))
    {
        return false;
    }

    SECURITY_ATTRIBUTES security;
    security.nLength = sizeof(security);
    security.lpSecurityDescriptor = NULL;
    security.bInheritHandle = TRUE;   // both ends inheritable at first; the read end is fixed below

    HANDLE readEnd = NULL;
    HANDLE writeEnd = NULL;
    if (!CreatePipe(&readEnd, &writeEnd, &security, 0))
    {
        return false;
    }
    if (!SetHandleInformation(readEnd, HANDLE_FLAG_INHERIT, 0))   // only the write end goes to the child
    {
        CloseHandle(readEnd);
        CloseHandle(writeEnd);
        return false;
    }

    // The handle value is valid in the child because an inherited handle keeps its value.
    // CreateProcessA may modify the command line, so it must be a writable buffer.
    char commandLine[MAX_PATH + QUEUE_NAME_MAX + 64];
    int length = snprintf(commandLine, sizeof(commandLine), "\"%s\" %s %s %s %llu",
        executablePath, QUEUE_PROC_ARG_QUEUE, queueName, QUEUE_PROC_ARG_READY_PIPE,
        (unsigned long long)(uintptr_t)writeEnd);

    PROCESS_INFORMATION processInfo;
    memset(&processInfo, 0, sizeof(processInfo));
    // A truncated command line (very long path) is rejected instead of started.
    bool started = length > 0 && (size_t)length < sizeof(commandLine) &&
        StartWithInheritedPipe(commandLine, writeEnd, &processInfo);

    CloseHandle(writeEnd);   // the child has its own copy now
    if (!started)
    {
        CloseHandle(readEnd);
        return false;
    }

    uint16_t reportedPort = 0;
    bool ready = WaitForReadyPort(readEnd, timeoutMs, &reportedPort);
    CloseHandle(readEnd);

    if (ready)
    {
        *processId = processInfo.dwProcessId;
        *port = reportedPort;
    }
    else if (!TerminateProcess(processInfo.hProcess, 1))   // never leave a half-started process behind
    {
        printf("[ProcessLauncher] TerminateProcess failed: %lu\n", GetLastError());
    }

    // The handles are not needed: the master later checks the process by its ID (OpenProcess).
    CloseHandle(processInfo.hThread);
    CloseHandle(processInfo.hProcess);
    return ready;
}
