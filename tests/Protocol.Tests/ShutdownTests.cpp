#include "../TestFramework.h"
#include "Common/Constants.h"
#include "Common/MessageTypes.h"
#include "Common/Protocol.h"
#include "Common/Sync.h"
#include "Net/FrameIO.h"
#include "Net/SocketInit.h"
#include "Net/TcpConnection.h"
#include "Net/TcpListener.h"
#include "../../src/apps/OriginalQueueProc/CopyLink.h"
#include "../../src/apps/OriginalQueueProc/PendingQueue.h"
#include "FakeCopy.h"
#include "ProcessTestHelpers.h"
#include "QueueProcTestHelpers.h"
#include "TestChild.h"

#include <Psapi.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "ClientLib/ClientLib.h"   // last: removes the Windows SendMessage macro

// Step 6 tests: graceful shutdown of OriginalMaster.exe and OriginalQueueProc.exe, time limits, and handle and
// memory growth. The processes are stopped the way a user does it: the real master runs in its own process
// group and gets Ctrl+Break. Its queue processes are in the same group, so each of them gets two signals, the
// console event and the stop event. Exit code 0 of a Debug build also means that the CRT leak check at the
// end of the process found nothing. Ports 5000 and 6000 must be free.

/** @brief The whole shutdown must fit in this time (about what Windows allows after closing the console). */
#define SHUTDOWN_LIMIT_MS 5000
/** @brief The queue process drains its pending queue for at most this long (main.cpp of OriginalQueueProc). */
#define EXPECTED_DRAIN_MS 2000
/** @brief A shutdown without a drain and without busy workers. */
#define QUICK_SHUTDOWN_MS 1500

/** @brief Number of Ctrl+Break events that reached the test process itself (must stay 0). */
static volatile LONG ownConsoleBreaks = 0;

/** @brief Counts Ctrl+Break in the test process; other events keep their normal effect. */
static BOOL WINAPI CountOwnBreaks(DWORD type)
{
    if (type != CTRL_BREAK_EVENT)
    {
        return FALSE;
    }
    InterlockedIncrement(&ownConsoleBreaks);
    return TRUE;
}

/** @brief One run of the real OriginalMaster.exe. The destructor kills whatever is still running. */
class MasterRun
{
public:
    MasterRun() : job_(NULL), masterId_(0), processCount_(0), signalTick_(0) {}
    ~MasterRun()
    {
        CloseProcesses();
        if (job_ != NULL)
        {
            StopJob(job_);
        }
    }
    MasterRun(const MasterRun&) = delete;
    MasterRun& operator=(const MasterRun&) = delete;

    /** @brief Start the master (NULL: next to the test executable) and wait until it listens. */
    bool Start(const char* executablePath = NULL)
    {
        static bool handlerInstalled = SetConsoleCtrlHandler(CountOwnBreaks, TRUE) != FALSE;
        job_ = StartMasterInJob(&masterId_, executablePath);
        return handlerInstalled && job_ != NULL && WaitForMaster();
    }

    HANDLE Job() const { return job_; }
    uint32_t MasterId() const { return masterId_; }

    /** @brief ID of the only running queue process; 0 if there is none or more than one. */
    uint32_t QueueProcessId() const
    {
        uint32_t ids[MAX_JOB_PROCESSES];
        uint32_t count = JobProcessIds(job_, ids, MAX_JOB_PROCESSES);
        uint32_t found = 0;
        for (uint32_t i = 0; i < count; ++i)
        {
            if (ids[i] != masterId_)
            {
                if (found != 0)
                {
                    return 0;
                }
                found = ids[i];
            }
        }
        return found;
    }

    /** @brief Open handles to all running processes, so their exit codes can be read later. */
    bool WatchProcesses()
    {
        CloseProcesses();
        processCount_ = JobProcessIds(job_, processIds_, MAX_JOB_PROCESSES);
        for (uint32_t i = 0; i < processCount_; ++i)
        {
            processes_[i] = OpenProcess(SYNCHRONIZE | PROCESS_QUERY_LIMITED_INFORMATION, FALSE, processIds_[i]);
            if (processes_[i] == NULL)
            {
                processCount_ = i;
                return false;
            }
        }
        signalTick_ = GetTickCount64();
        return processCount_ > 0;
    }

    /** @brief Watch the processes, then press Ctrl+Break in the master's process group. */
    bool Signal()
    {
        return WatchProcesses() && Break();
    }

    /** @brief Ctrl+Break only (for a second signal). */
    bool Break()
    {
        if (!GenerateConsoleCtrlEvent(CTRL_BREAK_EVENT, masterId_))
        {
            printf("  GenerateConsoleCtrlEvent failed: %lu\n", GetLastError());
            return false;
        }
        return true;
    }

    /**
     * @brief Wait until every watched process has exited within SHUTDOWN_LIMIT_MS of the signal, and check the
     * exit codes, that nothing else is left in the job, and that the test process got no Ctrl+Break.
     * @param elapsedMs Receives the time from the signal to the last exit.
     * @param queueExitCode Expected exit code of the queue processes; the master's must be 0.
     */
    bool WaitStopped(ULONGLONG* elapsedMs, DWORD queueExitCode = 0)
    {
        bool ok = true;
        for (uint32_t i = 0; i < processCount_; ++i)
        {
            ULONGLONG used = GetTickCount64() - signalTick_;
            DWORD remaining = used < SHUTDOWN_LIMIT_MS ? (DWORD)(SHUTDOWN_LIMIT_MS - used) : 0;
            DWORD exitCode = STILL_ACTIVE;
            DWORD expected = processIds_[i] == masterId_ ? 0 : queueExitCode;
            if (WaitForSingleObject(processes_[i], remaining) != WAIT_OBJECT_0 ||
                !GetExitCodeProcess(processes_[i], &exitCode) || exitCode != expected)
            {
                printf("  %s %u: exit code %lu, expected %lu within %u ms\n",
                    processIds_[i] == masterId_ ? "master" : "queue process", (unsigned int)processIds_[i],
                    exitCode, expected, (unsigned int)SHUTDOWN_LIMIT_MS);
                ok = false;
            }
        }
        *elapsedMs = GetTickCount64() - signalTick_;
        uint32_t ids[MAX_JOB_PROCESSES];
        uint32_t left = JobProcessIds(job_, ids, MAX_JOB_PROCESSES);
        LONG ownBreaks = InterlockedCompareExchange(&ownConsoleBreaks, 0, 0);
        printf("  %u process(es) stopped in %llu ms\n", (unsigned int)processCount_, (unsigned long long)*elapsedMs);
        if (left != 0 || ownBreaks != 0)
        {
            printf("  %u process(es) left, %ld Ctrl+Break in the test process\n", (unsigned int)left, ownBreaks);
            ok = false;
        }
        return ok;
    }

    /** @brief Signal and WaitStopped. */
    bool Stop(ULONGLONG* elapsedMs)
    {
        return Signal() && WaitStopped(elapsedMs);
    }

private:
    void CloseProcesses()
    {
        for (uint32_t i = 0; i < processCount_; ++i)
        {
            CloseHandle(processes_[i]);
        }
        processCount_ = 0;
    }

    HANDLE job_;
    uint32_t masterId_;
    uint32_t processIds_[MAX_JOB_PROCESSES];
    HANDLE processes_[MAX_JOB_PROCESSES];
    uint32_t processCount_;
    ULONGLONG signalTick_;
};

/** @brief Return true if the queue process closed this device connection (nothing more can be read). */
static bool DeviceWasClosed(TcpConnection* device)
{
    uint8_t byte = 0;
    return device->SetTimeout(2000) && !device->RecvAll(&byte, 1);
}

/** @brief Wait until the message with this ID is stored by the fake Copy. */
static bool WaitForStored(FakeCopy* copy, uint64_t messageId, DataBody* body)
{
    ULONGLONG deadline = GetTickCount64() + DELIVERY_TIMEOUT_MS;
    while (!copy->Stored(messageId, body))
    {
        if (GetTickCount64() >= deadline)
        {
            return false;
        }
        Sleep(10);
    }
    return true;
}

/**
 * @brief After a graceful stop: start a new master and queue process on the same data folder and Copy, and check
 * that every message of the LocalLog reaches the Copy and that the next messageId follows the last one.
 * @param dataRecords Receives the number of messages in the log before the restart.
 */
static bool RestartDeliversTheLog(const char* queue, const char* logPath, FakeCopy* copy, uint32_t* dataRecords)
{
    LogFileSummary log;
    if (!ReadLogFile(logPath, &log) || log.validBytes != log.fileBytes || log.dataRecords != log.maxDataId)
    {
        printf("  damaged log: %llu of %llu bytes valid, %u DATA records, last ID %llu\n",
            (unsigned long long)log.validBytes, (unsigned long long)log.fileBytes, (unsigned int)log.dataRecords,
            (unsigned long long)log.maxDataId);
        return false;
    }
    *dataRecords = log.dataRecords;

    MasterRun master;
    uint16_t port = 0;
    TcpConnection device;
    DataBody stored;
    ULONGLONG elapsed = 0;
    if (!master.Start() || !RequestPort(queue, &port) || !ConnectDevice(&device, queue, port) ||
        !copy->WaitForUnique(log.dataRecords, DELIVERY_TIMEOUT_MS) || !SendDeviceData(&device, 77, 5) ||
        !WaitForStored(copy, log.maxDataId + 1, &stored) || !SameMeasurement(stored, MakeMeasurement(77, 5)) ||
        !WaitForLogRecords(logPath, log.dataRecords + 1, log.dataRecords + 1, DELIVERY_TIMEOUT_MS))
    {
        printf("  after the restart: %u of %u messages stored\n", (unsigned int)copy->UniqueCount(),
            (unsigned int)log.dataRecords);
        return false;
    }
    for (uint64_t id = 1; id <= log.maxDataId; ++id)
    {
        if (!copy->Stored(id, NULL))
        {
            printf("  message %llu is missing on the Copy\n", (unsigned long long)id);
            return false;
        }
    }
    return copy->UniqueCount() == log.dataRecords + 1 && copy->InvalidCount() == 0 && master.Stop(&elapsed);
}

// ---------------------------------------------------------------------------------------------
// OriginalMaster
// ---------------------------------------------------------------------------------------------

TEST(ShutdownIdleMaster)
{
    SocketInit sockets;
    MasterRun master;
    ASSERT_TRUE(master.Start());
    ULONGLONG elapsed = 0;
    ASSERT_TRUE(master.Stop(&elapsed));
    ASSERT_TRUE(elapsed < QUICK_SHUTDOWN_MS);

    // The port is free again at once.
    MasterRun second;
    ASSERT_TRUE(second.Start());
    ASSERT_TRUE(second.Stop(&elapsed));
    return true;
}

TEST(ShutdownMasterWithSeveralQueuesAndDevices)
{
    TestDataDir data;
    ASSERT_TRUE(data.IsReady());
    SocketInit sockets;
    FakeCopy copy;   // serves one queue at a time: the other queues stay in their integrity update
    ASSERT_TRUE(copy.Start());
    MasterRun master;
    ASSERT_TRUE(master.Start());

    const char* queues[] = { "step6-multi-a", "step6-multi-b", "step6-multi-c", "step6-multi-d" };
    uint16_t ports[4] = {};
    TcpConnection devices[5];
    ASSERT_TRUE(RequestPort(queues[0], &ports[0]));
    for (int i = 0; i < 5; ++i)
    {
        ASSERT_TRUE(ConnectDevice(&devices[i], queues[0], ports[0]));
        ASSERT_TRUE(SendDeviceData(&devices[i], 1, (uint32_t)i));
    }
    for (int i = 1; i < 4; ++i)
    {
        ASSERT_TRUE(RequestPort(queues[i], &ports[i]));
    }
    ASSERT_TRUE(copy.WaitForUnique(5, DELIVERY_TIMEOUT_MS));
    TcpConnection silentClient;   // connected to the master, sends nothing: its thread must end too
    ASSERT_TRUE(silentClient.Connect("127.0.0.1", ORIGINAL_MASTER_PORT));

    ULONGLONG elapsed = 0;
    ASSERT_EQ(JobProcessCount(master.Job()), 5u);
    ASSERT_TRUE(master.Stop(&elapsed));
    ASSERT_TRUE(elapsed < QUICK_SHUTDOWN_MS);
    for (int i = 0; i < 5; ++i)
    {
        ASSERT_TRUE(DeviceWasClosed(&devices[i]));
    }
    ASSERT_TRUE(DeviceWasClosed(&silentClient));
    return true;
}

TEST(OriginalMasterDropsSilentClientButNotIdleDevice)
{
    const char* queue = "step6-silent";
    TestDataDir data;
    ASSERT_TRUE(data.IsReady());
    SocketInit sockets;
    FakeCopy copy;
    ASSERT_TRUE(copy.Start());
    MasterRun master;
    ASSERT_TRUE(master.Start());
    uint16_t port = 0;
    TcpConnection device;
    ASSERT_TRUE(RequestPort(queue, &port));
    ASSERT_TRUE(ConnectDevice(&device, queue, port));

    TcpConnection silent;
    ULONGLONG start = GetTickCount64();
    ASSERT_TRUE(silent.Connect("127.0.0.1", ORIGINAL_MASTER_PORT));
    uint8_t byte = 0;
    ASSERT_TRUE(silent.SendAll(&byte, 1));   // an incomplete request is no reason to wait longer
    ASSERT_TRUE(silent.SetTimeout(15000));
    ASSERT_TRUE(!silent.RecvAll(&byte, 1));
    ULONGLONG elapsed = GetTickCount64() - start;
    printf("  the master dropped the silent client after %llu ms\n", (unsigned long long)elapsed);
    ASSERT_TRUE(elapsed >= 4500 && elapsed < 7000);

    // The device and the Copy link were idle for longer than every request timeout and still work.
    Sleep(PAIR_REPLY_TIMEOUT_MS - 5000 + 1000);
    ASSERT_TRUE(SendDeviceData(&device, 3, 1));
    ASSERT_TRUE(copy.WaitForUnique(1, DELIVERY_TIMEOUT_MS));
    ASSERT_EQ(copy.SessionCount(), 1u);
    ASSERT_TRUE(master.Stop(&elapsed));
    return true;
}

/**
 * @brief Copy OriginalMaster.exe into the folder, and Protocol.Tests.exe as its OriginalQueueProc.exe.
 * The master then starts TestChild instead of a real queue process.
 */
static bool InstallTestChild(const TestDataDir& folder, char* masterPath)
{
    char source[MAX_PATH];
    char target[MAX_PATH];
    return BuildSiblingPath("OriginalMaster.exe", source, MAX_PATH) &&
           sprintf_s(masterPath, MAX_PATH, "%s\\OriginalMaster.exe", folder.Path()) > 0 &&
           CopyFileA(source, masterPath, TRUE) && BuildSiblingPath("Protocol.Tests.exe", source, MAX_PATH) &&
           sprintf_s(target, MAX_PATH, "%s\\OriginalQueueProc.exe", folder.Path()) > 0 &&
           CopyFileA(source, target, TRUE);
}

/** @brief One RequestPort call on its own thread. */
struct PortRequest
{
    const char* queueName;
    uint16_t port;
    bool ok;
};

static DWORD WINAPI PortRequestThread(LPVOID parameter)
{
    PortRequest* request = static_cast<PortRequest*>(parameter);
    request->ok = RequestPort(request->queueName, &request->port);
    return 0;
}

TEST(ShutdownMasterDuringLaunch)
{
    TestDataDir data;
    ASSERT_TRUE(data.IsReady());
    char masterPath[MAX_PATH];
    ASSERT_TRUE(InstallTestChild(data, masterPath));
    SocketInit sockets;
    MasterRun master;
    ASSERT_TRUE(master.Start(masterPath));

    // One launch is waiting for a child that never reports; two more clients wait for the launch lock.
    PortRequest requests[3] = { { TEST_CHILD_NEVER_READY, 0, false }, { "other-a", 0, false }, { "other-b", 0, false } };
    Thread threads[3];
    bool started = threads[0].Start(PortRequestThread, &requests[0]);
    for (int i = 0; i < 100 && JobProcessCount(master.Job()) < 2; ++i)
    {
        Sleep(20);
    }
    started = threads[1].Start(PortRequestThread, &requests[1]) && threads[2].Start(PortRequestThread, &requests[2]) && started;
    Sleep(200);
    uint32_t processes = JobProcessCount(master.Job());

    // The child ignores every stop signal, so the master has to terminate it (exit code 1).
    ULONGLONG elapsed = 0;
    bool stopped = master.Signal() && master.WaitStopped(&elapsed, 1);
    for (int i = 0; i < 3; ++i)
    {
        (void)threads[i].Join();   // before any ASSERT can leave this function: the threads use requests
    }
    ASSERT_TRUE(started);
    ASSERT_EQ(processes, 2u);
    ASSERT_TRUE(stopped);
    ASSERT_TRUE(elapsed < LAUNCH_ABORT_WAIT_MS + 1000);   // far below the 5 s ready timeout
    ASSERT_TRUE(!requests[0].ok && !requests[1].ok && !requests[2].ok);
    return true;
}

TEST(ShutdownMasterTerminatesOnlyAStuckQueueProc)
{
    TestDataDir data;
    ASSERT_TRUE(data.IsReady());
    char masterPath[MAX_PATH];
    ASSERT_TRUE(InstallTestChild(data, masterPath));
    SocketInit sockets;
    MasterRun master;
    ASSERT_TRUE(master.Start(masterPath));
    uint16_t port = 0;
    ASSERT_TRUE(RequestPort(TEST_CHILD_IGNORES_STOP, &port));
    ASSERT_EQ(port, 1);

    ULONGLONG elapsed = 0;
    ASSERT_TRUE(master.Signal());
    ASSERT_TRUE(master.WaitStopped(&elapsed, 1));   // terminated with exit code 1, still within the limit
    ASSERT_TRUE(elapsed >= 3500);                   // it got its full time first
    return true;
}

// ---------------------------------------------------------------------------------------------
// OriginalQueueProc: devices
// ---------------------------------------------------------------------------------------------

TEST(ShutdownQueueProcWithoutDevices)
{
    TestDataDir data;
    ASSERT_TRUE(data.IsReady());
    SocketInit sockets;
    FakeCopy copy;
    ASSERT_TRUE(copy.Start());
    MasterRun master;
    ASSERT_TRUE(master.Start());
    uint16_t port = 0;
    ASSERT_TRUE(RequestPort("step6-no-device", &port));
    ASSERT_TRUE(copy.WaitForGetMessages(1, DELIVERY_TIMEOUT_MS));
    Sleep(300);   // the integrity update is finished; every thread is waiting
    ULONGLONG elapsed = 0;
    ASSERT_TRUE(master.Stop(&elapsed));
    ASSERT_TRUE(elapsed < QUICK_SHUTDOWN_MS);
    return true;
}

/** @brief Stop a queue process with this many connected devices that send nothing. */
static bool StopWithIdleDevices(const char* queue, uint32_t deviceCount)
{
    TestDataDir data;
    ASSERT_TRUE(data.IsReady());
    SocketInit sockets;
    FakeCopy copy;
    ASSERT_TRUE(copy.Start());
    TcpConnection* devices = new TcpConnection[deviceCount];
    struct DevicesGuard
    {
        TcpConnection* devices;
        ~DevicesGuard() { delete[] devices; }
    } devicesGuard = { devices };
    MasterRun master;
    ASSERT_TRUE(master.Start());
    uint16_t port = 0;
    ASSERT_TRUE(RequestPort(queue, &port));
    for (uint32_t i = 0; i < deviceCount; ++i)
    {
        ASSERT_TRUE(ConnectDevice(&devices[i], queue, port));
    }
    // Waiting for the stop signals and joining the workers needs no extra thread.
    ASSERT_EQ(WaitForOwnThreadCount(master.QueueProcessId(), deviceCount + 3, 5000), deviceCount + 3);

    ULONGLONG elapsed = 0;
    ASSERT_TRUE(master.Stop(&elapsed));
    ASSERT_TRUE(elapsed < QUICK_SHUTDOWN_MS);
    for (uint32_t i = 0; i < deviceCount; ++i)
    {
        ASSERT_TRUE(DeviceWasClosed(&devices[i]));
    }
    return true;
}

TEST(ShutdownQueueProcWithTenIdleDevices)
{
    return StopWithIdleDevices("step6-idle-10", 10);
}

TEST(ShutdownQueueProcWithHundredIdleDevices)
{
    return StopWithIdleDevices("step6-idle-100", 100);   // more than one WaitForMultipleObjects call can take
}

/** @brief A device that sends until the queue process closes the connection, or maxMessages. */
struct SendingDevice
{
    TcpConnection connection;
    uint32_t number;
    uint32_t maxMessages;
    uint32_t sent;
};

static DWORD WINAPI SendingDeviceThread(LPVOID parameter)
{
    SendingDevice* device = static_cast<SendingDevice*>(parameter);
    while (device->sent < device->maxMessages && SendDeviceData(&device->connection, device->number, device->sent))
    {
        ++device->sent;
    }
    return 0;
}

TEST(ShutdownDuringTrafficThenRestartLosesNoLoggedMessage)
{
    const char* queue = "step6-traffic";
    const uint32_t deviceCount = 10;
    TestDataDir data;
    ASSERT_TRUE(data.IsReady());
    char logPath[MAX_PATH];
    ASSERT_TRUE(data.LogPath(queue, logPath, MAX_PATH));
    SocketInit sockets;
    FakeCopy copy;
    ASSERT_TRUE(copy.Start());
    SendingDevice devices[deviceCount];
    Thread threads[deviceCount];
    bool ok = true;
    {
        MasterRun master;
        uint16_t port = 0;
        ASSERT_TRUE(master.Start());
        ASSERT_TRUE(RequestPort(queue, &port));
        for (uint32_t i = 0; i < deviceCount; ++i)
        {
            devices[i].number = i + 1;
            devices[i].maxMessages = 1200;   // all together stay below FAKE_COPY_MAX_ID
            devices[i].sent = 0;
            ASSERT_TRUE(ConnectDevice(&devices[i].connection, queue, port));
        }
        for (uint32_t i = 0; i < deviceCount; ++i)
        {
            ok = threads[i].Start(SendingDeviceThread, &devices[i]) && ok;
        }
        ok = copy.WaitForUnique(200, DELIVERY_TIMEOUT_MS) && ok;
        ULONGLONG elapsed = 0;
        ok = master.Stop(&elapsed) && ok;
    }   // also ends the processes if something failed, so the device threads end
    uint32_t sent = 0;
    for (uint32_t i = 0; i < deviceCount; ++i)
    {
        (void)threads[i].Join();
        sent += devices[i].sent;
    }
    ASSERT_TRUE(ok);

    uint32_t logged = 0;
    uint32_t stored = copy.UniqueCount();
    ASSERT_TRUE(RestartDeliversTheLog(queue, logPath, &copy, &logged));
    printf("  devices sent %u, logged %u, on the Copy before the restart %u\n", (unsigned int)sent,
        (unsigned int)logged, (unsigned int)stored);
    ASSERT_TRUE(logged >= stored && logged <= sent);
    return true;
}

TEST(ShutdownWithFullPendingQueue)
{
    const char* queue = "step6-full";
    TestDataDir data;
    ASSERT_TRUE(data.IsReady());
    char logPath[MAX_PATH];
    ASSERT_TRUE(data.LogPath(queue, logPath, MAX_PATH));
    SocketInit sockets;
    FakeCopy copy;
    ASSERT_TRUE(copy.Start());
    copy.HoldAcks();
    {
        MasterRun master;
        uint16_t port = 0;
        ASSERT_TRUE(master.Start());
        ASSERT_TRUE(RequestPort(queue, &port));
        TcpConnection devices[3];
        for (int i = 0; i < 3; ++i)
        {
            ASSERT_TRUE(ConnectDevice(&devices[i], queue, port));
        }
        for (uint32_t i = 0; i < PENDING_QUEUE_CAPACITY; ++i)
        {
            ASSERT_TRUE(SendDeviceData(&devices[0], 1, i));
        }
        ASSERT_TRUE(WaitForLogRecords(logPath, PENDING_QUEUE_CAPACITY, 0, 60000));
        // Three workers now wait for a free slot, two of them behind the producer lock.
        for (uint32_t i = 0; i < 3; ++i)
        {
            ASSERT_TRUE(SendDeviceData(&devices[i], i + 1, 5000));
        }
        Sleep(300);
        ULONGLONG elapsed = 0;
        ASSERT_TRUE(master.Stop(&elapsed));
        ASSERT_TRUE(elapsed >= EXPECTED_DRAIN_MS - 100);   // the Copy was connected, so the drain used its time
    }
    LogFileSummary log;
    ASSERT_TRUE(ReadLogFile(logPath, &log));
    ASSERT_EQ(log.dataRecords, (uint32_t)PENDING_QUEUE_CAPACITY);   // never more than a restart can take back
    ASSERT_EQ(log.ackedRecords, 0u);

    ASSERT_TRUE(copy.WaitForSessionEnd(DELIVERY_TIMEOUT_MS));
    (void)copy.ReleaseAcks(false);
    uint32_t logged = 0;
    ASSERT_TRUE(RestartDeliversTheLog(queue, logPath, &copy, &logged));
    ASSERT_EQ(copy.BadDuplicateCount(), 0u);
    return true;
}

TEST(ShutdownWithDeviceThatDoesNotReadItsAnswer)
{
    const char* queue = "step6-no-read";
    TestDataDir data;
    ASSERT_TRUE(data.IsReady());
    SocketInit sockets;
    FakeCopy copy;
    ASSERT_TRUE(copy.Preload(1, FAKE_COPY_MAX_ID - 100));
    ASSERT_TRUE(copy.Start());
    MasterRun master;
    ASSERT_TRUE(master.Start());
    uint16_t port = 0;
    ASSERT_TRUE(RequestPort(queue, &port));
    TcpConnection stuck;
    ASSERT_TRUE(ConnectDevice(&stuck, queue, port));
    const uint32_t requests = 40;
    for (uint32_t i = 0; i < requests; ++i)
    {
        ASSERT_TRUE(SendGetMessages(&stuck));
    }
    // Once no new request reaches the Copy, the worker is blocked in a send to the device.
    uint32_t seen = 0;
    while (copy.GetMessagesCount() != seen)
    {
        seen = copy.GetMessagesCount();
        Sleep(1500);
    }
    ASSERT_TRUE(seen > 1 && seen < 1 + requests);

    ULONGLONG elapsed = 0;
    ASSERT_TRUE(master.Stop(&elapsed));
    ASSERT_TRUE(elapsed < QUICK_SHUTDOWN_MS);
    return true;
}

TEST(ShutdownWhileDevicesWaitForTheCopysAnswer)
{
    const char* queue = "step6-relay";
    TestDataDir data;
    ASSERT_TRUE(data.IsReady());
    SocketInit sockets;
    FakeCopy copy;
    ASSERT_TRUE(copy.Preload(1, 100));
    ASSERT_TRUE(copy.Start());
    MasterRun master;
    ASSERT_TRUE(master.Start());
    uint16_t port = 0;
    ASSERT_TRUE(RequestPort(queue, &port));
    TcpConnection active;
    TcpConnection waiting;
    ASSERT_TRUE(ConnectDevice(&active, queue, port));
    ASSERT_TRUE(ConnectDevice(&waiting, queue, port));
    copy.HoldResponses();
    ASSERT_TRUE(SendGetMessages(&active));
    ASSERT_TRUE(copy.WaitForGetMessages(2, DELIVERY_TIMEOUT_MS));
    ASSERT_TRUE(SendGetMessages(&waiting));   // waits for its turn
    Sleep(200);
    ULONGLONG elapsed = 0;
    ASSERT_TRUE(master.Stop(&elapsed));
    ASSERT_TRUE(elapsed < QUICK_SHUTDOWN_MS);
    return true;
}

// ---------------------------------------------------------------------------------------------
// OriginalQueueProc: Copy side
// ---------------------------------------------------------------------------------------------

/** @brief Sets an environment variable for the processes started meanwhile; the destructor removes it. */
struct EnvironmentGuard
{
    const char* name;

    EnvironmentGuard(const char* variable, const char* value) : name(variable)
    {
        (void)SetEnvironmentVariableA(name, value);
    }
    ~EnvironmentGuard() { (void)SetEnvironmentVariableA(name, NULL); }
    EnvironmentGuard(const EnvironmentGuard&) = delete;
    EnvironmentGuard& operator=(const EnvironmentGuard&) = delete;
};

TEST(ShutdownWhenCopyWasNeverAvailable)
{
    TestDataDir data;
    ASSERT_TRUE(data.IsReady());
    SocketInit sockets;
    // Nothing listens on port 6000; a host that never answers; a host name that does not exist.
    const char* hosts[] = { "127.0.0.1", "192.0.2.1", "no-such-host.invalid" };
    const char* queues[] = { "step6-no-copy-a", "step6-no-copy-b", "step6-no-copy-c" };
    for (int i = 0; i < 3; ++i)
    {
        EnvironmentGuard host(COPY_HOST_ENV, hosts[i]);
        MasterRun master;
        ASSERT_TRUE(master.Start());
        uint16_t port = 0;
        ASSERT_TRUE(RequestPort(queues[i], &port));
        TcpConnection device;
        ASSERT_EQ(TryConnectDevice(&device, queues[i], port), DEVICE_BUSY);
        Sleep(700);
        ULONGLONG elapsed = 0;
        printf("  Copy host %s:\n", hosts[i]);
        ASSERT_TRUE(master.Stop(&elapsed));
        ASSERT_TRUE(elapsed < QUICK_SHUTDOWN_MS);
    }
    return true;
}

TEST(CopyMasterThatNeverAnswersIsAskedAgain)
{
    TestDataDir data;
    ASSERT_TRUE(data.IsReady());
    SocketInit sockets;
    TcpListener copyMaster;   // accepts PAIR_HELLO and never replies
    ASSERT_TRUE(copyMaster.Listen(COPY_MASTER_PORT));
    HANDLE accepted = copyMaster.AcceptEvent();
    ASSERT_TRUE(accepted != NULL);
    MasterRun master;
    ASSERT_TRUE(master.Start());
    uint16_t port = 0;
    ASSERT_TRUE(RequestPort("step6-silent-copymaster", &port));

    TcpConnection first;
    TcpConnection second;
    ASSERT_EQ(WaitForSingleObject(accepted, 5000), (DWORD)WAIT_OBJECT_0);
    ULONGLONG start = GetTickCount64();
    ASSERT_EQ(copyMaster.TryAccept(&first), ACCEPT_OK);
    ASSERT_EQ(WaitForSingleObject(accepted, PAIR_REPLY_TIMEOUT_MS + 3000), (DWORD)WAIT_OBJECT_0);
    ULONGLONG waited = GetTickCount64() - start;
    ASSERT_EQ(copyMaster.TryAccept(&second), ACCEPT_OK);
    printf("  PAIR_HELLO was repeated after %llu ms\n", (unsigned long long)waited);
    ASSERT_TRUE(waited >= PAIR_REPLY_TIMEOUT_MS - 500);

    // Stop while the sender waits for the second reply.
    ULONGLONG elapsed = 0;
    ASSERT_TRUE(master.Stop(&elapsed));
    ASSERT_TRUE(elapsed < QUICK_SHUTDOWN_MS);
    return true;
}

TEST(ShutdownDuringIntegrityUpdateWithSilentCopy)
{
    const char* queue = "step6-silent-update";
    TestDataDir data;
    ASSERT_TRUE(data.IsReady());
    SocketInit sockets;
    FakeCopy copy;
    ASSERT_TRUE(copy.Preload(1, 700));
    ASSERT_TRUE(copy.Start());
    copy.HoldResponses();
    MasterRun master;
    ASSERT_TRUE(master.Start());
    uint16_t port = 0;
    ASSERT_TRUE(RequestPort(queue, &port));
    ASSERT_TRUE(copy.WaitForGetMessages(1, DELIVERY_TIMEOUT_MS));
    Sleep(200);
    ULONGLONG elapsed = 0;
    ASSERT_TRUE(master.Stop(&elapsed));
    ASSERT_TRUE(elapsed < QUICK_SHUTDOWN_MS);
    return true;
}

TEST(ShutdownDeliversPendingMessagesWhenCopyAnswersInTime)
{
    const char* queue = "step6-drain";
    TestDataDir data;
    ASSERT_TRUE(data.IsReady());
    char logPath[MAX_PATH];
    ASSERT_TRUE(data.LogPath(queue, logPath, MAX_PATH));
    SocketInit sockets;
    FakeCopy copy;
    ASSERT_TRUE(copy.Start());
    copy.HoldAcks();
    MasterRun master;
    ASSERT_TRUE(master.Start());
    uint16_t port = 0;
    TcpConnection device;
    ASSERT_TRUE(RequestPort(queue, &port));
    ASSERT_TRUE(ConnectDevice(&device, queue, port));
    for (uint32_t i = 0; i < 200; ++i)   // more than the send window: the sender must keep sending as well
    {
        ASSERT_TRUE(SendDeviceData(&device, 1, i));
    }
    ASSERT_TRUE(WaitForLogRecords(logPath, 200, 0, DELIVERY_TIMEOUT_MS));
    ASSERT_TRUE(copy.WaitForUnique(SEND_WINDOW_SIZE, DELIVERY_TIMEOUT_MS));

    ASSERT_TRUE(master.Signal());
    Sleep(500);
    ASSERT_TRUE(copy.ReleaseAcks(false));
    ULONGLONG elapsed = 0;
    ASSERT_TRUE(master.WaitStopped(&elapsed));
    ASSERT_TRUE(elapsed < EXPECTED_DRAIN_MS);   // the drain ends as soon as the queue is empty
    LogFileSummary log;
    ASSERT_TRUE(ReadLogFile(logPath, &log));
    ASSERT_EQ(log.dataRecords, 200u);
    ASSERT_EQ(log.ackedRecords, 200u);
    ASSERT_EQ(copy.UniqueCount(), 200u);
    return true;
}

TEST(ShutdownWhileWaitingForAcksSignalledTwice)
{
    const char* queue = "step6-acks";
    TestDataDir data;
    ASSERT_TRUE(data.IsReady());
    char logPath[MAX_PATH];
    ASSERT_TRUE(data.LogPath(queue, logPath, MAX_PATH));
    SocketInit sockets;
    FakeCopy copy;
    ASSERT_TRUE(copy.Start());
    copy.HoldAcks();
    {
        MasterRun master;
        ASSERT_TRUE(master.Start());
        uint16_t port = 0;
        TcpConnection device;
        ASSERT_TRUE(RequestPort(queue, &port));
        ASSERT_TRUE(ConnectDevice(&device, queue, port));
        for (uint32_t i = 0; i < 10; ++i)
        {
            ASSERT_TRUE(SendDeviceData(&device, 1, i));
        }
        ASSERT_TRUE(copy.WaitForUnique(10, DELIVERY_TIMEOUT_MS));

        // The ACKs never come: the drain takes its 2 s. More signals meanwhile change nothing.
        ASSERT_TRUE(master.Signal());
        Sleep(50);
        ASSERT_TRUE(master.Break());
        Sleep(1000);
        ASSERT_TRUE(master.Break());
        ULONGLONG elapsed = 0;
        ASSERT_TRUE(master.WaitStopped(&elapsed));
        ASSERT_TRUE(elapsed >= EXPECTED_DRAIN_MS - 100);
    }
    ASSERT_TRUE(copy.WaitForSessionEnd(DELIVERY_TIMEOUT_MS));
    (void)copy.ReleaseAcks(false);
    uint32_t logged = 0;
    ASSERT_TRUE(RestartDeliversTheLog(queue, logPath, &copy, &logged));
    ASSERT_EQ(logged, 10u);
    ASSERT_EQ(copy.DuplicateCount(), 10u);      // all ten were resent with their old IDs
    ASSERT_EQ(copy.BadDuplicateCount(), 0u);
    return true;
}

TEST(KilledMasterQueueProcStopsAndNewMasterServesTheQueue)
{
    const char* queue = "step6-killed";
    TestDataDir data;
    ASSERT_TRUE(data.IsReady());
    char logPath[MAX_PATH];
    ASSERT_TRUE(data.LogPath(queue, logPath, MAX_PATH));
    SocketInit sockets;
    FakeCopy copy;
    ASSERT_TRUE(copy.Start());
    copy.HoldAcks();
    MasterRun killed;
    ASSERT_TRUE(killed.Start());
    uint16_t port = 0;
    TcpConnection device;
    ASSERT_TRUE(RequestPort(queue, &port));
    ASSERT_TRUE(ConnectDevice(&device, queue, port));
    for (uint32_t i = 0; i < 10; ++i)
    {
        ASSERT_TRUE(SendDeviceData(&device, 1, i));
    }
    ASSERT_TRUE(copy.WaitForUnique(10, DELIVERY_TIMEOUT_MS));

    ASSERT_TRUE(killed.WatchProcesses());
    TerminateById(killed.MasterId());

    // The old queue process is still draining (no ACKs) and has the log open. A new master can start the queue
    // anyway: the new process waits for the log.
    MasterRun fresh;
    ASSERT_TRUE(fresh.Start());
    uint16_t newPort = 0;
    ULONGLONG start = GetTickCount64();
    ASSERT_TRUE(killed.QueueProcessId() != 0);
    ASSERT_TRUE(RequestPort(queue, &newPort));
    printf("  the new queue process was ready after %llu ms\n", (unsigned long long)(GetTickCount64() - start));
    ULONGLONG elapsed = 0;
    ASSERT_TRUE(killed.WaitStopped(&elapsed));   // the old one ended by itself, with exit code 0

    (void)copy.ReleaseAcks(false);
    TcpConnection second;
    ASSERT_TRUE(ConnectDevice(&second, queue, newPort));
    ASSERT_TRUE(SendDeviceData(&second, 2, 0));
    ASSERT_TRUE(copy.WaitForUnique(11, DELIVERY_TIMEOUT_MS));
    ASSERT_TRUE(copy.Stored(11, NULL));
    ASSERT_TRUE(WaitForLogRecords(logPath, 11, 11, DELIVERY_TIMEOUT_MS));
    ASSERT_TRUE(fresh.Stop(&elapsed));
    return true;
}

// ---------------------------------------------------------------------------------------------
// ClientLib time limits
// ---------------------------------------------------------------------------------------------

TEST(ClientLibConnectGivesUpOnSilentMasterAndSilentQueueProc)
{
    SocketInit sockets;
    TcpListener master;   // accepts and never replies (the backlog is enough: nobody calls Accept)
    ASSERT_TRUE(master.Listen(ORIGINAL_MASTER_PORT));
    ULONGLONG start = GetTickCount64();
    ASSERT_TRUE(!Connect("step6-silent-master"));
    ULONGLONG elapsed = GetTickCount64() - start;
    printf("  silent master: Connect gave up after %llu ms\n", (unsigned long long)elapsed);
    ASSERT_TRUE(elapsed >= MASTER_REPLY_TIMEOUT_MS - 500 && elapsed < MASTER_REPLY_TIMEOUT_MS + 2000);
    master.Close();

    // A master that replies at once with the port of a queue process that never answers.
    TcpListener queueProc;
    ASSERT_TRUE(queueProc.Listen(0));
    ASSERT_TRUE(master.Listen(ORIGINAL_MASTER_PORT));
    struct Replier
    {
        TcpListener* listener;
        uint16_t port;
        static DWORD WINAPI Main(LPVOID parameter)
        {
            Replier* replier = static_cast<Replier*>(parameter);
            TcpConnection client;
            FrameHeader header;
            uint8_t body[CONNECT_BODY_SIZE];
            PortBody reply = { replier->port };
            uint8_t bytes[CONNECT_REPLY_BODY_SIZE];
            return replier->listener->Accept(&client) && ReadFrame(&client, &header, body, sizeof(body)) &&
                   SerializePortBody(&reply, bytes) &&
                   WriteFrame(&client, (uint8_t)MessageType::CONNECT_REPLY, bytes, sizeof(bytes)) ? 0 : 1;
        }
    } replier = { &master, queueProc.GetPort() };
    Thread thread;
    ASSERT_TRUE(thread.Start(Replier::Main, &replier));
    start = GetTickCount64();
    bool connected = Connect("step6-silent-queue");
    elapsed = GetTickCount64() - start;
    master.Close();
    ASSERT_EQ(thread.Join(), 0u);
    ASSERT_TRUE(!connected);
    printf("  silent queue process: Connect gave up after %llu ms\n", (unsigned long long)elapsed);
    ASSERT_TRUE(elapsed >= HANDSHAKE_REPLY_TIMEOUT_MS - 500 && elapsed < HANDSHAKE_REPLY_TIMEOUT_MS + 2000);
    return true;
}

// ---------------------------------------------------------------------------------------------
// Handle and memory growth
// ---------------------------------------------------------------------------------------------

/** @brief Most handles a process may have more after the cycles than after the warm-up. */
#define MAX_HANDLE_GROWTH 4
/** @brief Most private bytes a process may have more after the cycles than after the warm-up. */
#define MAX_PRIVATE_BYTES_GROWTH (256 * 1024)

/** @brief Open handles and private memory of one process. */
struct ProcessUsage
{
    DWORD handles;
    size_t privateBytes;
};

static bool ReadUsage(uint32_t processId, ProcessUsage* usage)
{
    ScopedHandle process(OpenProcess(PROCESS_QUERY_INFORMATION, FALSE, processId));
    PROCESS_MEMORY_COUNTERS_EX memory;
    if (process.Get() == NULL || !GetProcessHandleCount(process.Get(), &usage->handles) ||
        !GetProcessMemoryInfo(process.Get(), (PROCESS_MEMORY_COUNTERS*)&memory, sizeof(memory)))
    {
        return false;
    }
    usage->privateBytes = memory.PrivateUsage;
    return true;
}

/** @brief Compare the usage after the warm-up with the usage after the cycles. */
static bool UsageDidNotGrow(const char* what, const ProcessUsage& before, const ProcessUsage& after, uint32_t cycles)
{
    printf("  %s, %u cycles: handles %lu -> %lu, private bytes %llu KB -> %llu KB\n", what, (unsigned int)cycles,
        before.handles, after.handles, (unsigned long long)(before.privateBytes / 1024),
        (unsigned long long)(after.privateBytes / 1024));
    return after.handles <= before.handles + MAX_HANDLE_GROWTH &&
           after.privateBytes <= before.privateBytes + MAX_PRIVATE_BYTES_GROWTH;
}

/**
 * @brief Device cycles: ask the master for the port, connect, send one message, read all stored messages, leave.
 * Every path that allocates per device or per request runs once per cycle.
 */
static bool RunDeviceCycles(const char* queue, uint32_t cycles)
{
    uint8_t* body = (uint8_t*)malloc(RESPONSE_HEADER_SIZE + INTEGRITY_PACKET_MAX_RECORDS * DATA_BODY_SIZE);
    bool ok = body != NULL;
    for (uint32_t i = 0; ok && i < cycles; ++i)
    {
        uint16_t port = 0;
        TcpConnection device;
        ok = RequestPort(queue, &port) && ConnectDevice(&device, queue, port) && SendDeviceData(&device, 1, i) &&
             SendGetMessages(&device);
        bool last = false;
        while (ok && !last)
        {
            FrameHeader header;
            ok = ReadFrame(&device, &header, body, RESPONSE_HEADER_SIZE + INTEGRITY_PACKET_MAX_RECORDS * DATA_BODY_SIZE) &&
                 header.type == (uint8_t)MessageType::RESPONSE;
            last = ok && body[2] == 1;
        }
    }
    free(body);
    return ok;
}

TEST(NoGrowthOverDeviceConnections)
{
    const char* queue = "step6-growth";
    TestDataDir data;
    ASSERT_TRUE(data.IsReady());
    SocketInit sockets;
    FakeCopy copy;
    ASSERT_TRUE(copy.Start());
    MasterRun master;
    ASSERT_TRUE(master.Start());
    ASSERT_TRUE(RunDeviceCycles(queue, 100));   // warm-up
    uint32_t queueProcId = master.QueueProcessId();
    ASSERT_TRUE(queueProcId != 0);
    ASSERT_EQ(WaitForOwnThreadCount(queueProcId, 3, 5000), 3u);   // finished workers are released at once
    Sleep(200);
    ProcessUsage queueBefore;
    ProcessUsage masterBefore;
    ASSERT_TRUE(ReadUsage(queueProcId, &queueBefore) && ReadUsage(master.MasterId(), &masterBefore));

    ASSERT_TRUE(RunDeviceCycles(queue, 400));
    ASSERT_EQ(WaitForOwnThreadCount(queueProcId, 3, 5000), 3u);
    Sleep(200);
    ProcessUsage queueAfter;
    ProcessUsage masterAfter;
    ASSERT_TRUE(ReadUsage(queueProcId, &queueAfter) && ReadUsage(master.MasterId(), &masterAfter));
    bool queueOk = UsageDidNotGrow("queue process", queueBefore, queueAfter, 400);
    bool masterOk = UsageDidNotGrow("master", masterBefore, masterAfter, 400);
    ASSERT_TRUE(queueOk);
    ASSERT_TRUE(masterOk);
    ULONGLONG elapsed = 0;
    ASSERT_TRUE(master.Stop(&elapsed));
    return true;
}

/** @brief Break the Copy link count times (ERROR_MSG for one message) and wait for each new session. */
static bool RunReconnects(FakeCopy* copy, TcpConnection* device, uint32_t count)
{
    for (uint32_t i = 0; i < count; ++i)
    {
        uint32_t sessions = copy->SessionCount();
        uint32_t stored = copy->UniqueCount();
        copy->FailAtData(copy->FrameCount() + 1, FAKE_COPY_ERROR);
        if (!SendDeviceData(device, 1, i) || !copy->WaitForSessions(sessions + 1, DELIVERY_TIMEOUT_MS))
        {
            return false;
        }
        ULONGLONG deadline = GetTickCount64() + DELIVERY_TIMEOUT_MS;
        while (copy->AckedCount() < stored + 1)   // resent and acknowledged on the new connection
        {
            if (GetTickCount64() >= deadline)
            {
                return false;
            }
            Sleep(5);
        }
    }
    return true;
}

TEST(NoGrowthOverCopyReconnects)
{
    const char* queue = "step6-reconnect";
    TestDataDir data;
    ASSERT_TRUE(data.IsReady());
    SocketInit sockets;
    FakeCopy copy;
    ASSERT_TRUE(copy.Start());
    MasterRun master;
    ASSERT_TRUE(master.Start());
    uint16_t port = 0;
    TcpConnection device;
    ASSERT_TRUE(RequestPort(queue, &port));
    ASSERT_TRUE(ConnectDevice(&device, queue, port));
    ASSERT_TRUE(RunReconnects(&copy, &device, 5));   // warm-up
    uint32_t queueProcId = master.QueueProcessId();
    ProcessUsage before;
    ProcessUsage after;
    ASSERT_TRUE(ReadUsage(queueProcId, &before));
    ASSERT_TRUE(RunReconnects(&copy, &device, 20));
    ASSERT_TRUE(ReadUsage(queueProcId, &after));
    ASSERT_TRUE(UsageDidNotGrow("queue process", before, after, 20));
    ASSERT_EQ(WaitForOwnThreadCount(queueProcId, 4, 2000), 4u);
    ULONGLONG elapsed = 0;
    ASSERT_TRUE(master.Stop(&elapsed));
    return true;
}

// ---------------------------------------------------------------------------------------------
// Workload for docs/leak-checks/run-umdh.ps1 (not a test)
// ---------------------------------------------------------------------------------------------

/** @brief Device cycles before the first snapshot. */
#define LEAK_WARMUP_CYCLES 200
/** @brief Device cycles between the two snapshots. */
#define LEAK_LOAD_CYCLES 2000
/** @brief Copy reconnects before the first snapshot, and again between the two. */
#define LEAK_RECONNECTS 10
/** @brief How long the workload waits for the next signal file. */
#define LEAK_SIGNAL_TIMEOUT_MS 600000

/** @brief Create "<folder>\\<name>" with this text in one step: written under another name, then renamed. */
static bool WriteSignal(const char* folder, const char* name, const char* text)
{
    char temporary[MAX_PATH];
    char path[MAX_PATH];
    return sprintf_s(temporary, MAX_PATH, "%s\\%s.tmp", folder, name) > 0 &&
           sprintf_s(path, MAX_PATH, "%s\\%s", folder, name) > 0 &&
           WriteWholeFile(temporary, (const uint8_t*)text, (uint32_t)strlen(text)) && MoveFileA(temporary, path);
}

/** @brief Wait until "<folder>\\<name>" exists. */
static bool WaitForSignal(const char* folder, const char* name)
{
    char path[MAX_PATH];
    if (sprintf_s(path, MAX_PATH, "%s\\%s", folder, name) < 0)
    {
        return false;
    }
    ULONGLONG deadline = GetTickCount64() + LEAK_SIGNAL_TIMEOUT_MS;
    while (GetFileAttributesA(path) == INVALID_FILE_ATTRIBUTES)
    {
        if (GetTickCount64() >= deadline)
        {
            return false;
        }
        Sleep(100);
    }
    return true;
}

/** @brief Device cycles and Copy reconnects, then wait until every device thread has ended. */
static bool RunLeakPhase(const char* queue, FakeCopy* copy, uint32_t queueProcId, uint16_t port, uint32_t cycles)
{
    TcpConnection device;
    bool ok = RunDeviceCycles(queue, cycles) && ConnectDevice(&device, queue, port) &&
              RunReconnects(copy, &device, LEAK_RECONNECTS);
    device.Close();
    return WaitForOwnThreadCount(queueProcId, 3, 10000) == 3 && ok;
}

int RunLeakWorkload(const char* folder)
{
    const char* queue = "leak-check";
    TestDataDir data;
    SocketInit sockets;
    FakeCopy copy;
    MasterRun master;
    uint16_t port = 0;
    char ids[64];
    if (!data.IsReady() || !copy.Start() || !master.Start() || !RequestPort(queue, &port) ||
        sprintf_s(ids, sizeof(ids), "%u %u", (unsigned int)master.MasterId(), (unsigned int)master.QueueProcessId()) < 0)
    {
        printf("cannot start the workload\n");
        return 1;
    }
    uint32_t queueProcId = master.QueueProcessId();
    ULONGLONG elapsed = 0;
    bool ok = RunLeakPhase(queue, &copy, queueProcId, port, LEAK_WARMUP_CYCLES) &&
              WriteSignal(folder, "warm", ids) && WaitForSignal(folder, "go") &&
              RunLeakPhase(queue, &copy, queueProcId, port, LEAK_LOAD_CYCLES) &&
              WriteSignal(folder, "done", "") && WaitForSignal(folder, "stop") && master.Stop(&elapsed);
    printf("leak workload: %u + %u device cycles, 2 x %u Copy reconnects: %s\n", (unsigned int)LEAK_WARMUP_CYCLES,
        (unsigned int)LEAK_LOAD_CYCLES, (unsigned int)LEAK_RECONNECTS, ok ? "done" : "FAILED");
    return ok ? 0 : 1;
}
