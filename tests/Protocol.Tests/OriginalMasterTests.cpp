#include "../TestFramework.h"
#include "Common/ByteOrder.h"
#include "Common/MessageTypes.h"
#include "Common/Protocol.h"
#include "Common/QueueName.h"
#include "Common/ReadyPipe.h"
#include "Common/Sync.h"
#include "Net/FrameIO.h"
#include "Net/SocketInit.h"
#include "Net/TcpConnection.h"
#include "../../src/apps/OriginalMaster/ProcessLauncher.h"
#include "../../src/apps/OriginalMaster/QueueRegistry.h"

#include <stdio.h>
#include <string.h>

#include "ClientLib/ClientLib.h"   // last: removes the Windows SendMessage macro

// Step 2 tests: queue names, QueueRegistry, ready pipe, ProcessLauncher and the real OriginalMaster.exe.
// The end-to-end tests start OriginalMaster.exe and need port 5000: do not run another master meanwhile.

/** @brief Upper bound on processes in one test job (master + queue processes). */
#define MAX_JOB_PROCESSES 32

/** @brief Build the path of a file next to the test executable (all projects build to bin\<Platform>\<Configuration>). */
static bool BuildSiblingPath(const char* fileName, char* path, DWORD capacity)
{
    DWORD length = GetModuleFileNameA(NULL, path, capacity);
    if (length == 0 || length >= capacity)
    {
        return false;
    }
    char* lastSlash = strrchr(path, '\\');
    if (lastSlash == NULL)
    {
        return false;
    }
    lastSlash[1] = '\0';
    return strcat_s(path, capacity, fileName) == 0;
}

/** @brief Terminate a process by ID and wait (up to 2 s) until it has really exited. */
static void TerminateById(uint32_t processId)
{
    HANDLE process = OpenProcess(PROCESS_TERMINATE | SYNCHRONIZE, FALSE, processId);
    if (process != NULL)
    {
        TerminateProcess(process, 0);
        WaitForSingleObject(process, 2000);
        CloseHandle(process);
    }
}

TEST(QueueNameValidation)
{
    char longest[QUEUE_NAME_MAX];   // 127 characters + terminator: the longest valid name
    memset(longest, 'q', sizeof(longest) - 1);
    longest[QUEUE_NAME_MAX - 1] = '\0';
    char tooLong[QUEUE_NAME_MAX + 1];   // 128 characters: no room for the terminator in QueueNameBody
    memset(tooLong, 'q', sizeof(tooLong) - 1);
    tooLong[QUEUE_NAME_MAX] = '\0';

    ASSERT_TRUE(IsValidQueueName("red1"));
    ASSERT_TRUE(IsValidQueueName("queue_2-b"));
    ASSERT_TRUE(IsValidQueueName(longest));
    ASSERT_TRUE(!IsValidQueueName(tooLong));
    ASSERT_TRUE(!IsValidQueueName(""));
    ASSERT_TRUE(!IsValidQueueName(NULL));
    ASSERT_TRUE(!IsValidQueueName("red 1"));     // space would split the command line
    ASSERT_TRUE(!IsValidQueueName("red\"1"));    // quote would break the command line
    ASSERT_TRUE(!IsValidQueueName("..\\red1"));  // path characters are not allowed
    ASSERT_TRUE(!IsValidQueueName("red.log"));   // '.' would allow file extensions

    // Lowercase only: Windows file names are case-insensitive, so "Orders" and "orders"
    // must not become two queues that share one log file.
    ASSERT_TRUE(!IsValidQueueName("Orders"));
    ASSERT_TRUE(!IsValidQueueName("ordersA"));
    ASSERT_TRUE(IsValidQueueName("orders"));
    return true;
}

TEST(QueueNameRejectsReservedDeviceNames)
{
    const char* reserved[] = { "con", "prn", "aux", "nul", "com0", "com1", "com9", "lpt0", "lpt1", "lpt9" };
    for (size_t i = 0; i < sizeof(reserved) / sizeof(reserved[0]); ++i)
    {
        ASSERT_TRUE(!IsValidQueueName(reserved[i]));
    }

    // Only the exact device names are reserved; longer or shorter names that contain them are fine.
    const char* allowed[] = { "console", "con1", "con-", "nul_queue", "com", "com10", "comx", "lpt", "lpt12", "xcon" };
    for (size_t i = 0; i < sizeof(allowed) / sizeof(allowed[0]); ++i)
    {
        ASSERT_TRUE(IsValidQueueName(allowed[i]));
    }

    QueueRegistry registry;   // the registry relies on the same rule
    ASSERT_TRUE(!registry.Register("nul", 50001, 1));
    ASSERT_TRUE(!registry.Register("Red1", 50001, 1));
    ASSERT_EQ(registry.Size(), 0u);
    return true;
}

TEST(QueueRegistryRegisterFindUpdate)
{
    QueueRegistry registry;
    ASSERT_EQ(registry.Size(), 0u);
    ASSERT_TRUE(registry.Find("red1") == NULL);

    ASSERT_TRUE(registry.Register("red1", 50001, 100));
    ASSERT_TRUE(registry.Register("red2", 50002, 200));
    ASSERT_EQ(registry.Size(), 2u);

    const QueueRegistryEntry* entry = registry.Find("red1");
    ASSERT_TRUE(entry != NULL);
    ASSERT_EQ(entry->port, 50001);
    ASSERT_EQ(entry->processId, 100u);
    ASSERT_EQ(strcmp(entry->name, "red1"), 0);

    // Re-registering a name updates the entry instead of adding a second one.
    ASSERT_TRUE(registry.Register("red1", 50003, 300));
    ASSERT_EQ(registry.Size(), 2u);
    entry = registry.Find("red1");
    ASSERT_TRUE(entry != NULL);
    ASSERT_EQ(entry->port, 50003);
    ASSERT_EQ(entry->processId, 300u);

    registry.Clear();
    ASSERT_EQ(registry.Size(), 0u);
    ASSERT_TRUE(registry.Find("red2") == NULL);
    return true;
}

TEST(QueueRegistryRejectsInvalidInputAndOverflow)
{
    QueueRegistry registry;
    ASSERT_TRUE(!registry.Register(NULL, 50001, 1));
    ASSERT_TRUE(!registry.Register("", 50001, 1));
    ASSERT_TRUE(!registry.Register("bad name", 50001, 1));
    ASSERT_TRUE(!registry.Register("red1", 0, 1));
    ASSERT_TRUE(registry.Find(NULL) == NULL);
    ASSERT_EQ(registry.Size(), 0u);

    char name[16];
    for (uint32_t i = 0; i < MAX_REGISTERED_QUEUES; ++i)
    {
        snprintf(name, sizeof(name), "q%u", (unsigned int)i);
        ASSERT_TRUE(registry.Register(name, (uint16_t)(40000 + i), i + 1));
    }
    ASSERT_EQ(registry.Size(), (uint32_t)MAX_REGISTERED_QUEUES);
    ASSERT_TRUE(!registry.Register("one-too-many", 50001, 999));
    ASSERT_TRUE(registry.Find("one-too-many") == NULL);
    ASSERT_TRUE(registry.Register("q0", 50002, 1000));   // updating an existing entry still works when full
    ASSERT_TRUE(registry.Find("q0") != NULL);
    ASSERT_EQ(registry.Find("q0")->port, 50002);
    ASSERT_EQ(registry.Size(), (uint32_t)MAX_REGISTERED_QUEUES);
    return true;
}

TEST(QueueProcArgsParsing)
{
    char queueName[QUEUE_NAME_MAX];
    HANDLE pipe = NULL;

    // ParseQueueProcArgs takes char* argv[], so every argument lives in a writable array.
    char exe[] = "OriginalQueueProc.exe";
    char queueOption[] = QUEUE_PROC_ARG_QUEUE;
    char pipeOption[] = QUEUE_PROC_ARG_READY_PIPE;
    char red1[] = "red1";
    char other[] = "other";
    char handleText[] = "1234";
    char badHandle[] = "12x";
    char negativeHandle[] = "-5";
    char zeroHandle[] = "0";
    char badName[] = "red 1";
    char unknownOption[] = "--port";

    char* valid[] = { exe, queueOption, red1, pipeOption, handleText };
    ASSERT_TRUE(ParseQueueProcArgs(5, valid, queueName, sizeof(queueName), &pipe));
    ASSERT_EQ(strcmp(queueName, "red1"), 0);
    ASSERT_TRUE(pipe == (HANDLE)(uintptr_t)1234);

    char* reversed[] = { exe, pipeOption, handleText, queueOption, other };
    ASSERT_TRUE(ParseQueueProcArgs(5, reversed, queueName, sizeof(queueName), &pipe));
    ASSERT_EQ(strcmp(queueName, "other"), 0);

    // Every rejected call below must leave the outputs from the last successful call untouched.
    pipe = (HANDLE)(uintptr_t)99;
    char* missingPipe[] = { exe, queueOption, red1 };
    ASSERT_TRUE(!ParseQueueProcArgs(3, missingPipe, queueName, sizeof(queueName), &pipe));
    char* dangling[] = { exe, queueOption, red1, pipeOption };
    ASSERT_TRUE(!ParseQueueProcArgs(4, dangling, queueName, sizeof(queueName), &pipe));
    char* badHandleArgs[] = { exe, queueOption, red1, pipeOption, badHandle };
    ASSERT_TRUE(!ParseQueueProcArgs(5, badHandleArgs, queueName, sizeof(queueName), &pipe));
    char* negativeArgs[] = { exe, queueOption, red1, pipeOption, negativeHandle };
    ASSERT_TRUE(!ParseQueueProcArgs(5, negativeArgs, queueName, sizeof(queueName), &pipe));
    char* zeroArgs[] = { exe, queueOption, red1, pipeOption, zeroHandle };
    ASSERT_TRUE(!ParseQueueProcArgs(5, zeroArgs, queueName, sizeof(queueName), &pipe));
    char* badNameArgs[] = { exe, queueOption, badName, pipeOption, handleText };
    ASSERT_TRUE(!ParseQueueProcArgs(5, badNameArgs, queueName, sizeof(queueName), &pipe));
    char* duplicate[] = { exe, queueOption, red1, queueOption, red1 };
    ASSERT_TRUE(!ParseQueueProcArgs(5, duplicate, queueName, sizeof(queueName), &pipe));
    char* unknown[] = { exe, unknownOption, handleText, queueOption, red1 };
    ASSERT_TRUE(!ParseQueueProcArgs(5, unknown, queueName, sizeof(queueName), &pipe));
    ASSERT_TRUE(!ParseQueueProcArgs(5, valid, queueName, 4, &pipe));   // "red1" needs 5 bytes
    ASSERT_TRUE(!ParseQueueProcArgs(5, valid, NULL, sizeof(queueName), &pipe));
    ASSERT_TRUE(!ParseQueueProcArgs(5, valid, queueName, sizeof(queueName), NULL));
    ASSERT_TRUE(!ParseQueueProcArgs(5, NULL, queueName, sizeof(queueName), &pipe));

    ASSERT_EQ(strcmp(queueName, "other"), 0);
    ASSERT_TRUE(pipe == (HANDLE)(uintptr_t)99);
    return true;
}

TEST(ReadyPortTravelsThroughPipe)
{
    HANDLE readEnd = NULL;
    HANDLE writeEnd = NULL;
    ASSERT_TRUE(CreatePipe(&readEnd, &writeEnd, NULL, 0) != FALSE);
    ASSERT_TRUE(ReportReadyPort(writeEnd, 51234));   // also closes writeEnd

    // Ask for one byte more than expected: exactly READY_PORT_SIZE bytes must arrive.
    uint8_t bytes[READY_PORT_SIZE + 1];
    DWORD read = 0;
    BOOL readOk = ReadFile(readEnd, bytes, sizeof(bytes), &read, NULL);
    CloseHandle(readEnd);
    ASSERT_TRUE(readOk != FALSE);
    ASSERT_EQ(read, (DWORD)READY_PORT_SIZE);
    ASSERT_EQ(bytes[0], 51234 >> 8);     // big-endian: high byte first
    ASSERT_EQ(bytes[1], 51234 & 0xFF);

    // Port 0 is never reported, but the handle is still closed (the reader sees a broken pipe).
    ASSERT_TRUE(CreatePipe(&readEnd, &writeEnd, NULL, 0) != FALSE);
    ASSERT_TRUE(!ReportReadyPort(writeEnd, 0));
    readOk = ReadFile(readEnd, bytes, sizeof(bytes), &read, NULL);
    CloseHandle(readEnd);
    ASSERT_TRUE(readOk == FALSE);

    ASSERT_TRUE(!ReportReadyPort(NULL, 51234));
    ASSERT_TRUE(!ReportReadyPort(INVALID_HANDLE_VALUE, 51234));
    return true;
}

TEST(ProcessLauncherStartsQueueProcAndGetsPort)
{
    SocketInit sockets;
    ASSERT_TRUE(sockets.IsInitialized());
    char path[MAX_PATH];
    ASSERT_TRUE(BuildSiblingPath("OriginalQueueProc.exe", path, MAX_PATH));

    ProcessLauncher launcher;
    uint32_t processId = 0;
    uint16_t port = 0;
    ASSERT_TRUE(launcher.Launch(path, "launcher-test", QUEUE_PROC_READY_TIMEOUT_MS, &processId, &port));
    ASSERT_TRUE(processId != 0);
    ASSERT_TRUE(port != 0);

    // The port is reported only after the process listens, so a connect must succeed right away.
    TcpConnection connection;
    bool connected = connection.Connect("127.0.0.1", port);
    TerminateById(processId);   // before the asserts, so a failure does not leave the process running
    ASSERT_TRUE(connected);
    return true;
}

TEST(ProcessLauncherRejectsBadInput)
{
    char path[MAX_PATH];
    ASSERT_TRUE(BuildSiblingPath("OriginalQueueProc.exe", path, MAX_PATH));

    ProcessLauncher launcher;
    uint32_t processId = 0;
    uint16_t port = 0;
    ASSERT_TRUE(!launcher.Launch("C:\\does-not-exist\\OriginalQueueProc.exe", "red1", 1000, &processId, &port));
    ASSERT_TRUE(!launcher.Launch(path, "bad name", 1000, &processId, &port));
    ASSERT_TRUE(!launcher.Launch(NULL, "red1", 1000, &processId, &port));
    ASSERT_TRUE(!launcher.Launch(path, NULL, 1000, &processId, &port));
    ASSERT_TRUE(!launcher.Launch(path, "red1", 1000, NULL, &port));
    ASSERT_TRUE(!launcher.Launch(path, "red1", 1000, &processId, NULL));
    ASSERT_EQ(processId, 0u);   // outputs are written only on success
    ASSERT_EQ(port, 0);
    return true;
}

/** @brief Send one request frame with a QueueNameBody to OriginalMaster and read the reply frame. */
static bool RequestFromMaster(uint8_t type, const char* queueName, FrameHeader* reply,
    uint8_t* replyBody, uint32_t capacity)
{
    TcpConnection master;
    if (!master.Connect("127.0.0.1", ORIGINAL_MASTER_PORT))
    {
        return false;
    }

    QueueNameBody body;
    memset(&body, 0, sizeof(body));
    if (strcpy_s(body.queueName, sizeof(body.queueName), queueName) != 0)
    {
        return false;
    }
    uint8_t bytes[CONNECT_BODY_SIZE];
    return SerializeQueueNameBody(&body, bytes) &&
           WriteFrame(&master, type, bytes, sizeof(bytes)) &&
           ReadFrame(&master, reply, replyBody, capacity);
}

/** @brief Send CONNECT and return the port from CONNECT_REPLY. */
static bool RequestPort(const char* queueName, uint16_t* port)
{
    FrameHeader reply;
    uint8_t body[CONNECT_REPLY_BODY_SIZE];
    PortBody portBody;
    if (!RequestFromMaster((uint8_t)MessageType::CONNECT, queueName, &reply, body, sizeof(body)) ||
        reply.type != (uint8_t)MessageType::CONNECT_REPLY ||
        reply.bodyLength != CONNECT_REPLY_BODY_SIZE ||
        !DeserializePortBody(body, &portBody))
    {
        return false;
    }
    *port = portBody.port;
    return true;
}

/** @brief Input and result of one concurrent CONNECT in OriginalMasterEndToEnd. */
struct RaceRequest
{
    const char* queueName;
    bool ok;
    uint16_t port;
};

/** @brief Thread entry: send one CONNECT and store the result in the RaceRequest. */
static DWORD WINAPI RaceThread(LPVOID parameter)
{
    RaceRequest* request = static_cast<RaceRequest*>(parameter);
    request->ok = RequestPort(request->queueName, &request->port);
    return 0;
}

/** @brief Number of processes ever assigned to the job (the master and every queue process it started). */
static uint32_t JobProcessCount(HANDLE job)
{
    JOBOBJECT_BASIC_ACCOUNTING_INFORMATION info;
    if (!QueryInformationJobObject(job, JobObjectBasicAccountingInformation, &info, (DWORD)sizeof(info), NULL))
    {
        return 0;
    }
    return (uint32_t)info.TotalProcesses;
}

/**
 * @brief Copy the IDs of the processes currently running in the job into ids.
 * @return the number of IDs written, or 0 on error.
 */
static uint32_t JobProcessIds(HANDLE job, uint32_t* ids, uint32_t capacity)
{
    // JOBOBJECT_BASIC_PROCESS_ID_LIST ends with a variable-length array: two DWORD counters
    // share the first ULONG_PTR, the IDs follow.
    ULONG_PTR buffer[1 + MAX_JOB_PROCESSES];
    memset(buffer, 0, sizeof(buffer));
    JOBOBJECT_BASIC_PROCESS_ID_LIST* list = (JOBOBJECT_BASIC_PROCESS_ID_LIST*)buffer;
    if (!QueryInformationJobObject(job, JobObjectBasicProcessIdList, list, (DWORD)sizeof(buffer), NULL))
    {
        return 0;
    }
    uint32_t count = 0;
    for (DWORD i = 0; i < list->NumberOfProcessIdsInList && count < capacity; ++i)
    {
        ids[count++] = (uint32_t)list->ProcessIdList[i];
    }
    return count;
}

/**
 * @brief Start OriginalMaster.exe in a kill-on-close job; children it starts join the job automatically.
 * @param masterProcessId Receives the master's process ID (may be NULL).
 * @return the job handle (close it with StopJob), or NULL on failure.
 */
static HANDLE StartMasterInJob(uint32_t* masterProcessId)
{
    char path[MAX_PATH];
    if (!BuildSiblingPath("OriginalMaster.exe", path, MAX_PATH))
    {
        return NULL;
    }

    HANDLE job = CreateJobObjectA(NULL, NULL);
    if (job == NULL)
    {
        return NULL;
    }

    // Even if a test fails half way, the test process exit closes the last job handle and ends every process.
    JOBOBJECT_EXTENDED_LIMIT_INFORMATION limits;
    memset(&limits, 0, sizeof(limits));
    limits.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;

    STARTUPINFOA startup;
    memset(&startup, 0, sizeof(startup));
    startup.cb = sizeof(startup);
    PROCESS_INFORMATION info;
    memset(&info, 0, sizeof(info));

    // Suspended, so the master cannot start a queue process before it is in the job.
    // No CREATE_NO_WINDOW: that would make Windows start a hidden conhost.exe inside the job and
    // break the process counts. The master shares this console, so its log lines appear in the test output.
    bool ok = SetInformationJobObject(job, JobObjectExtendedLimitInformation, &limits, (DWORD)sizeof(limits)) &&
              CreateProcessA(path, NULL, NULL, NULL, FALSE, CREATE_SUSPENDED,
                  NULL, NULL, &startup, &info);
    if (!ok)
    {
        CloseHandle(job);
        return NULL;
    }

    ok = AssignProcessToJobObject(job, info.hProcess) && ResumeThread(info.hThread) != (DWORD)-1;
    if (!ok)
    {
        TerminateProcess(info.hProcess, 1);
    }
    else if (masterProcessId != NULL)
    {
        *masterProcessId = info.dwProcessId;
    }
    CloseHandle(info.hThread);
    CloseHandle(info.hProcess);
    if (!ok)
    {
        CloseHandle(job);
        return NULL;
    }
    return job;
}

/**
 * @brief End every process in the job, wait until they have exited, then close the job handle.
 * Waiting matters: the next test needs port 5000, which is free only once the old master is gone.
 */
static void StopJob(HANDLE job)
{
    uint32_t ids[MAX_JOB_PROCESSES];
    HANDLE processes[MAX_JOB_PROCESSES];
    uint32_t idCount = JobProcessIds(job, ids, MAX_JOB_PROCESSES);
    DWORD handleCount = 0;
    for (uint32_t i = 0; i < idCount; ++i)
    {
        HANDLE process = OpenProcess(SYNCHRONIZE, FALSE, ids[i]);
        if (process != NULL)
        {
            processes[handleCount++] = process;
        }
    }

    TerminateJobObject(job, 0);
    if (handleCount > 0)
    {
        WaitForMultipleObjects(handleCount, processes, TRUE, 5000);
    }
    for (DWORD i = 0; i < handleCount; ++i)
    {
        CloseHandle(processes[i]);
    }
    CloseHandle(job);
}

/** @brief Stops the job when the test returns, also when an ASSERT fails half way (port 5000 must be freed). */
struct JobGuard
{
    HANDLE job;

    explicit JobGuard(HANDLE handle) : job(handle) {}
    ~JobGuard()
    {
        if (job != NULL)
        {
            StopJob(job);
        }
    }
    JobGuard(const JobGuard&) = delete;
    JobGuard& operator=(const JobGuard&) = delete;
};

/** @brief Call ClientLib Connect until it succeeds (the master needs a moment before it listens on port 5000). */
static bool ConnectWithRetry(const char* queueName)
{
    for (int attempt = 0; attempt < 50; ++attempt)
    {
        if (Connect(queueName))
        {
            return true;
        }
        Sleep(100);
    }
    return false;
}

TEST(OriginalMasterEndToEnd)
{
    SocketInit sockets;
    HANDLE job = StartMasterInJob(NULL);
    ASSERT_TRUE(job != NULL);
    JobGuard guard(job);   // ends the master and every queue process it started

    ASSERT_TRUE(ConnectWithRetry("red-e2e"));
    ASSERT_EQ(JobProcessCount(job), 2u);   // master + one queue process

    ASSERT_TRUE(Connect("red-e2e"));       // same queue: the running process is reused
    ASSERT_EQ(JobProcessCount(job), 2u);

    ASSERT_TRUE(!Connect(""));             // rejected by ClientLib before any network traffic
    ASSERT_TRUE(!Connect("bad name"));
    ASSERT_TRUE(!Connect("Red-E2E"));      // uppercase is not allowed

    // Two concurrent CONNECTs for a new queue must start exactly one process.
    RaceRequest first = { "red-race", false, 0 };
    RaceRequest second = { "red-race", false, 0 };
    Thread firstThread;
    Thread secondThread;
    ASSERT_TRUE(firstThread.Start(RaceThread, &first));
    ASSERT_TRUE(secondThread.Start(RaceThread, &second));
    ASSERT_EQ(firstThread.Join(), 0u);
    ASSERT_EQ(secondThread.Join(), 0u);
    ASSERT_TRUE(first.ok);
    ASSERT_TRUE(second.ok);
    ASSERT_TRUE(first.port != 0);
    ASSERT_EQ(first.port, second.port);
    ASSERT_EQ(JobProcessCount(job), 3u);

    // A wrong message type and an invalid name are answered with ERROR_MSG(ERR_BAD_FRAME).
    FrameHeader reply;
    uint8_t body[ERROR_BODY_SIZE];
    ErrorBody error;
    ASSERT_TRUE(RequestFromMaster((uint8_t)MessageType::DATA, "red-e2e", &reply, body, sizeof(body)));
    ASSERT_EQ(reply.type, (uint8_t)MessageType::ERROR_MSG);
    ASSERT_TRUE(DeserializeErrorBody(body, &error));
    ASSERT_EQ(error.errorCode, (uint16_t)ERR_BAD_FRAME);

    ASSERT_TRUE(RequestFromMaster((uint8_t)MessageType::CONNECT, "bad name", &reply, body, sizeof(body)));
    ASSERT_EQ(reply.type, (uint8_t)MessageType::ERROR_MSG);
    ASSERT_TRUE(DeserializeErrorBody(body, &error));
    ASSERT_EQ(error.errorCode, (uint16_t)ERR_BAD_FRAME);

    // The master checks the name itself, so a client that skips ClientLib cannot bypass the rule.
    ASSERT_TRUE(RequestFromMaster((uint8_t)MessageType::CONNECT, "Red-E2E", &reply, body, sizeof(body)));
    ASSERT_EQ(reply.type, (uint8_t)MessageType::ERROR_MSG);
    ASSERT_TRUE(DeserializeErrorBody(body, &error));
    ASSERT_EQ(error.errorCode, (uint16_t)ERR_BAD_FRAME);

    ASSERT_TRUE(RequestFromMaster((uint8_t)MessageType::CONNECT, "nul", &reply, body, sizeof(body)));
    ASSERT_EQ(reply.type, (uint8_t)MessageType::ERROR_MSG);
    ASSERT_TRUE(DeserializeErrorBody(body, &error));
    ASSERT_EQ(error.errorCode, (uint16_t)ERR_BAD_FRAME);
    ASSERT_EQ(JobProcessCount(job), 3u);   // no process was started for bad requests

    return true;
}

TEST(OriginalMasterRelaunchesDeadQueueProc)
{
    SocketInit sockets;
    uint32_t masterId = 0;
    HANDLE job = StartMasterInJob(&masterId);
    ASSERT_TRUE(job != NULL);
    JobGuard guard(job);

    ASSERT_TRUE(ConnectWithRetry("red-relaunch"));
    ASSERT_EQ(JobProcessCount(job), 2u);   // master + one queue process

    // The only running process in the job besides the master is the registered queue process.
    uint32_t ids[MAX_JOB_PROCESSES];
    uint32_t idCount = JobProcessIds(job, ids, MAX_JOB_PROCESSES);
    uint32_t queueProcId = 0;
    for (uint32_t i = 0; i < idCount; ++i)
    {
        if (ids[i] != masterId)
        {
            queueProcId = ids[i];
        }
    }
    ASSERT_EQ(idCount, 2u);
    ASSERT_TRUE(queueProcId != 0);

    TerminateById(queueProcId);   // the registry entry now points to a dead process

    // The master must notice the dead process, start a new one and return its port.
    ASSERT_TRUE(Connect("red-relaunch"));
    ASSERT_EQ(JobProcessCount(job), 3u);

    idCount = JobProcessIds(job, ids, MAX_JOB_PROCESSES);
    ASSERT_EQ(idCount, 2u);   // master + the new queue process; the old one is gone
    bool oldStillListed = false;
    for (uint32_t i = 0; i < idCount; ++i)
    {
        if (ids[i] == queueProcId)
        {
            oldStillListed = true;
        }
    }
    ASSERT_TRUE(!oldStillListed);

    ASSERT_TRUE(Connect("red-relaunch"));   // the new process is reused, not started again
    ASSERT_EQ(JobProcessCount(job), 3u);

    return true;
}

// Kept last: the child below may briefly hold port 5000, which would disturb the end-to-end tests.
TEST(ProcessLauncherFailsWhenChildNeverReports)
{
    // OriginalMaster ignores the ready-pipe arguments and never reports a port:
    // Launch must give up (timeout or broken pipe) and terminate the child.
    char path[MAX_PATH];
    ASSERT_TRUE(BuildSiblingPath("OriginalMaster.exe", path, MAX_PATH));

    ProcessLauncher launcher;
    uint32_t processId = 0;
    uint16_t port = 0;
    ASSERT_TRUE(!launcher.Launch(path, "never-ready", 1000, &processId, &port));
    ASSERT_EQ(processId, 0u);
    ASSERT_EQ(port, 0);
    return true;
}
