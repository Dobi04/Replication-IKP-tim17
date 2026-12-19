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
#include "FakeCopy.h"
#include "ProcessTestHelpers.h"
#include "QueueProcTestHelpers.h"
#include "TestChild.h"

#include <stdio.h>
#include <string.h>

#include "ClientLib/ClientLib.h"   // last: removes the Windows SendMessage macro

// Step 2 tests: queue names, QueueRegistry, ready pipe, ProcessLauncher and the real OriginalMaster.exe.
// The end-to-end tests start OriginalMaster.exe and need ports 5000 and 6000 (FakeCopy): do not run another master meanwhile.

/**
 * @brief A LaunchedProcess for registry tests: real handles, but events instead of a process. The "process"
 * counts as running until its event is set. The registry owns both handles after Register.
 */
static LaunchedProcess FakeProcess(uint16_t port, uint32_t processId)
{
    LaunchedProcess fake;
    fake.processId = processId;
    fake.port = port;
    fake.process = CreateEventW(NULL, TRUE, FALSE, NULL);
    fake.stopEvent = CreateEventW(NULL, TRUE, FALSE, NULL);
    return fake;
}

/** @brief Close the handles of a process the registry did not take. */
static void CloseFake(const LaunchedProcess& fake)
{
    CloseHandle(fake.process);
    CloseHandle(fake.stopEvent);
}

/** @brief Number of handles this process has open. */
static DWORD OwnHandleCount()
{
    DWORD count = 0;
    return GetProcessHandleCount(GetCurrentProcess(), &count) ? count : 0;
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
    LaunchedProcess process = FakeProcess(50001, 1);
    ASSERT_TRUE(!registry.Register("nul", process));
    ASSERT_TRUE(!registry.Register("Red1", process));
    ASSERT_EQ(registry.Size(), 0u);
    CloseFake(process);
    return true;
}

TEST(QueueRegistryRegisterFindUpdate)
{
    QueueRegistry registry;
    ASSERT_EQ(registry.Size(), 0u);
    ASSERT_TRUE(registry.Find("red1") == NULL);
    ASSERT_TRUE(registry.At(0) == NULL);

    ASSERT_TRUE(registry.Register("red1", FakeProcess(50001, 100)));
    ASSERT_TRUE(registry.Register("red2", FakeProcess(50002, 200)));
    ASSERT_EQ(registry.Size(), 2u);

    const QueueRegistryEntry* entry = registry.Find("red1");
    ASSERT_TRUE(entry != NULL);
    ASSERT_EQ(entry->process.port, 50001);
    ASSERT_EQ(entry->process.processId, 100u);
    ASSERT_EQ(strcmp(entry->name, "red1"), 0);
    ASSERT_TRUE(registry.At(0) == entry);

    // Liveness follows the handle, not the process ID.
    ASSERT_TRUE(QueueRegistry::IsAlive(entry));
    ASSERT_TRUE(SetEvent(entry->process.process) != FALSE);
    ASSERT_TRUE(!QueueRegistry::IsAlive(entry));
    ASSERT_TRUE(!QueueRegistry::IsAlive(NULL));

    // Re-registering a name replaces the process instead of adding a second entry.
    ASSERT_TRUE(registry.Register("red1", FakeProcess(50003, 300)));
    ASSERT_EQ(registry.Size(), 2u);
    entry = registry.Find("red1");
    ASSERT_TRUE(entry != NULL);
    ASSERT_EQ(entry->process.port, 50003);
    ASSERT_EQ(entry->process.processId, 300u);
    ASSERT_TRUE(QueueRegistry::IsAlive(entry));

    registry.Clear();
    ASSERT_EQ(registry.Size(), 0u);
    ASSERT_TRUE(registry.Find("red2") == NULL);
    return true;
}

TEST(QueueRegistryRejectsInvalidInputAndOverflow)
{
    QueueRegistry registry;
    LaunchedProcess process = FakeProcess(50001, 1);
    ASSERT_TRUE(!registry.Register(NULL, process));
    ASSERT_TRUE(!registry.Register("", process));
    ASSERT_TRUE(!registry.Register("bad name", process));
    LaunchedProcess incomplete = process;
    incomplete.port = 0;
    ASSERT_TRUE(!registry.Register("red1", incomplete));
    incomplete = process;
    incomplete.process = NULL;
    ASSERT_TRUE(!registry.Register("red1", incomplete));
    ASSERT_TRUE(registry.Find(NULL) == NULL);
    ASSERT_EQ(registry.Size(), 0u);

    char name[16];
    for (uint32_t i = 0; i < MAX_REGISTERED_QUEUES; ++i)
    {
        snprintf(name, sizeof(name), "q%u", (unsigned int)i);
        ASSERT_TRUE(registry.Register(name, FakeProcess((uint16_t)(40000 + i), i + 1)));
    }
    ASSERT_EQ(registry.Size(), (uint32_t)MAX_REGISTERED_QUEUES);
    ASSERT_TRUE(!registry.Register("one-too-many", process));
    ASSERT_TRUE(registry.Find("one-too-many") == NULL);
    ASSERT_TRUE(registry.Register("q0", FakeProcess(50002, 1000)));   // replacing still works when full
    ASSERT_TRUE(registry.Find("q0") != NULL);
    ASSERT_EQ(registry.Find("q0")->process.port, 50002);
    ASSERT_EQ(registry.Size(), (uint32_t)MAX_REGISTERED_QUEUES);
    CloseFake(process);
    return true;
}

TEST(QueueRegistryOwnsTheProcessHandles)
{
    DWORD before = OwnHandleCount();
    ASSERT_TRUE(before > 0);
    {
        QueueRegistry registry;
        ASSERT_TRUE(registry.Register("red1", FakeProcess(50001, 1)));
        ASSERT_EQ(OwnHandleCount(), before + 2);

        ASSERT_TRUE(registry.Register("red1", FakeProcess(50002, 2)));   // replacing closes the old pair
        ASSERT_EQ(OwnHandleCount(), before + 2);

        LaunchedProcess refused = FakeProcess(50003, 3);                 // a failed Register takes nothing
        ASSERT_TRUE(!registry.Register("Bad", refused));
        ASSERT_EQ(OwnHandleCount(), before + 4);
        CloseFake(refused);

        ASSERT_TRUE(registry.Register("red2", FakeProcess(50004, 4)));
        registry.Clear();
        ASSERT_EQ(OwnHandleCount(), before);
        ASSERT_TRUE(registry.Register("red3", FakeProcess(50005, 5)));
    }   // the destructor closes the last pair
    ASSERT_EQ(OwnHandleCount(), before);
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

TEST(QueueProcArgsOptionalStopHandles)
{
    char queueName[QUEUE_NAME_MAX];
    HANDLE pipe = NULL;
    HANDLE stop = (HANDLE)(uintptr_t)1;
    HANDLE parent = (HANDLE)(uintptr_t)1;

    char exe[] = "OriginalQueueProc.exe";
    char queueOption[] = QUEUE_PROC_ARG_QUEUE;
    char pipeOption[] = QUEUE_PROC_ARG_READY_PIPE;
    char stopOption[] = QUEUE_PROC_ARG_STOP_EVENT;
    char parentOption[] = QUEUE_PROC_ARG_PARENT_PROCESS;
    char red1[] = "red1";
    char pipeText[] = "1234";
    char stopText[] = "88";
    char parentText[] = "92";
    char badText[] = "8x";

    // Both options present, in any order.
    char* all[] = { exe, parentOption, parentText, queueOption, red1, stopOption, stopText, pipeOption, pipeText };
    ASSERT_TRUE(ParseQueueProcArgs(9, all, queueName, sizeof(queueName), &pipe, &stop, &parent));
    ASSERT_TRUE(pipe == (HANDLE)(uintptr_t)1234);
    ASSERT_TRUE(stop == (HANDLE)(uintptr_t)88);
    ASSERT_TRUE(parent == (HANDLE)(uintptr_t)92);

    // The form without them is still valid, for a caller that asks for them and for one that does not.
    char* shortForm[] = { exe, queueOption, red1, pipeOption, pipeText };
    ASSERT_TRUE(ParseQueueProcArgs(5, shortForm, queueName, sizeof(queueName), &pipe, &stop, &parent));
    ASSERT_TRUE(stop == NULL);
    ASSERT_TRUE(parent == NULL);
    ASSERT_TRUE(ParseQueueProcArgs(5, shortForm, queueName, sizeof(queueName), &pipe));

    // A caller that cannot take the handles refuses them instead of losing them.
    stop = (HANDLE)(uintptr_t)7;
    ASSERT_TRUE(!ParseQueueProcArgs(9, all, queueName, sizeof(queueName), &pipe));
    ASSERT_TRUE(!ParseQueueProcArgs(9, all, queueName, sizeof(queueName), &pipe, &stop, NULL));
    char* badStop[] = { exe, queueOption, red1, pipeOption, pipeText, stopOption, badText };
    ASSERT_TRUE(!ParseQueueProcArgs(7, badStop, queueName, sizeof(queueName), &pipe, &stop, &parent));
    char* twice[] = { exe, stopOption, stopText, queueOption, red1, stopOption, stopText, pipeOption, pipeText };
    ASSERT_TRUE(!ParseQueueProcArgs(9, twice, queueName, sizeof(queueName), &pipe, &stop, &parent));
    ASSERT_TRUE(stop == (HANDLE)(uintptr_t)7);   // outputs unchanged on failure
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
    LaunchedProcess launched = {};
    ASSERT_TRUE(launcher.Launch(path, "launcher-test", QUEUE_PROC_READY_TIMEOUT_MS, NULL, &launched));
    ScopedHandle process(launched.process);
    ScopedHandle stopEvent(launched.stopEvent);
    ASSERT_TRUE(launched.processId != 0);
    ASSERT_TRUE(launched.port != 0);
    ASSERT_EQ(GetProcessId(launched.process), (DWORD)launched.processId);

    // The port is reported only after the process listens, so a connect must succeed right away.
    TcpConnection connection;
    bool connected = connection.Connect("127.0.0.1", launched.port);

    // The stop event reaches the child, which then exits by itself.
    bool signaled = SetEvent(launched.stopEvent) != FALSE;
    DWORD waited = WaitForSingleObject(launched.process, 5000);
    DWORD exitCode = 99;
    BOOL haveCode = GetExitCodeProcess(launched.process, &exitCode);
    TerminateById(launched.processId);   // before the asserts, so a failure does not leave the process running
    ASSERT_TRUE(connected);
    ASSERT_TRUE(signaled);
    ASSERT_EQ(waited, (DWORD)WAIT_OBJECT_0);
    ASSERT_TRUE(haveCode != FALSE);
    ASSERT_EQ(exitCode, 0u);
    return true;
}

TEST(ProcessLauncherRejectsBadInput)
{
    char path[MAX_PATH];
    ASSERT_TRUE(BuildSiblingPath("OriginalQueueProc.exe", path, MAX_PATH));

    ProcessLauncher launcher;
    LaunchedProcess launched = {};
    DWORD handles = OwnHandleCount();
    ASSERT_TRUE(!launcher.Launch("C:\\does-not-exist\\OriginalQueueProc.exe", "red1", 1000, NULL, &launched));
    ASSERT_TRUE(!launcher.Launch(path, "bad name", 1000, NULL, &launched));
    ASSERT_TRUE(!launcher.Launch(NULL, "red1", 1000, NULL, &launched));
    ASSERT_TRUE(!launcher.Launch(path, NULL, 1000, NULL, &launched));
    ASSERT_TRUE(!launcher.Launch(path, "red1", 1000, NULL, NULL));
    ASSERT_EQ(launched.processId, 0u);   // outputs are written only on success
    ASSERT_EQ(launched.port, 0);
    ASSERT_TRUE(launched.process == NULL && launched.stopEvent == NULL);
    ASSERT_EQ(OwnHandleCount(), handles);   // failed launches close everything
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
    FakeCopy copy;   // since Step 5 Connect succeeds only after the integrity update
    ASSERT_TRUE(copy.Start());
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
    FakeCopy copy;   // since Step 5 Connect succeeds only after the integrity update
    ASSERT_TRUE(copy.Start());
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

TEST(ProcessLauncherFailsWhenChildNeverReports)
{
    // The child is this test executable in TEST_CHILD_NEVER_READY mode (TestChild.h): it keeps its end of the
    // pipe open and stays alive, so only the timeout can end the launch, not a broken pipe.
    char path[MAX_PATH];
    ASSERT_TRUE(BuildSiblingPath("Protocol.Tests.exe", path, MAX_PATH));

    ProcessLauncher launcher;
    LaunchedProcess launched = {};
    DWORD handles = OwnHandleCount();
    ULONGLONG start = GetTickCount64();
    ASSERT_TRUE(!launcher.Launch(path, TEST_CHILD_NEVER_READY, 1000, NULL, &launched));
    ULONGLONG elapsed = GetTickCount64() - start;
    printf("  Launch gave up after %llu ms\n", (unsigned long long)elapsed);
    ASSERT_TRUE(elapsed >= 950);    // a broken pipe would end it at once
    ASSERT_TRUE(elapsed < 3000);
    ASSERT_EQ(launched.processId, 0u);
    ASSERT_TRUE(launched.process == NULL);
    ASSERT_EQ(OwnHandleCount(), handles);
    return true;
}

/** @brief Thread entry: set the event after 300 ms. */
static DWORD WINAPI SetEventLater(LPVOID parameter)
{
    Sleep(300);
    return static_cast<Event*>(parameter)->Set() ? 0 : 1;
}

TEST(ProcessLauncherCancelEndsTheWait)
{
    char path[MAX_PATH];
    ASSERT_TRUE(BuildSiblingPath("Protocol.Tests.exe", path, MAX_PATH));
    Event cancel(true, false);
    Thread thread;
    ASSERT_TRUE(thread.Start(SetEventLater, &cancel));

    ProcessLauncher launcher;
    LaunchedProcess launched = {};
    ULONGLONG start = GetTickCount64();
    bool ok = launcher.Launch(path, TEST_CHILD_NEVER_READY, 20000, cancel.Handle(), &launched);
    ULONGLONG elapsed = GetTickCount64() - start;
    ASSERT_EQ(thread.Join(), 0u);
    printf("  Launch was cancelled after %llu ms\n", (unsigned long long)elapsed);
    ASSERT_TRUE(!ok);
    ASSERT_TRUE(elapsed < 300 + LAUNCH_ABORT_WAIT_MS + 1000);   // this child ignores the stop event
    return true;
}
