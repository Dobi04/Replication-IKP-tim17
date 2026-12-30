#include "../TestFramework.h"
#include "Common/Constants.h"
#include "Common/LogFormat.h"
#include "Common/MessageTypes.h"
#include "Common/Protocol.h"
#include "Common/Sync.h"
#include "Net/FrameIO.h"
#include "Net/SocketInit.h"
#include "Net/TcpConnection.h"
#include "ProcessTestHelpers.h"

#include <stdio.h>
#include <string.h>

// Step 2 tests for the Copy side: the real CopyMaster.exe answers PAIR_HELLO with the port of a
// Copy-QueueProc it finds or starts. They need port 6000: do not run another CopyMaster meanwhile.

/**
 * @brief Start CopyMaster.exe in a kill-on-close job; the Copy-QueueProc processes it starts join the job.
 * Same steps as StartMasterInJob (ProcessTestHelpers), which starts OriginalMaster.exe.
 * @param masterProcessId Receives the master's process ID (may be NULL).
 * @return the job handle (close it with StopJob or a JobGuard), or NULL on failure.
 */
static HANDLE StartCopyMasterInJob(uint32_t* masterProcessId)
{
    char path[MAX_PATH];
    if (!BuildSiblingPath("CopyMaster.exe", path, MAX_PATH))
    {
        return NULL;
    }

    HANDLE job = CreateJobObjectA(NULL, NULL);
    if (job == NULL)
    {
        return NULL;
    }

    JOBOBJECT_EXTENDED_LIMIT_INFORMATION limits;
    memset(&limits, 0, sizeof(limits));
    limits.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;

    STARTUPINFOA startup;
    memset(&startup, 0, sizeof(startup));
    startup.cb = sizeof(startup);
    PROCESS_INFORMATION info;
    memset(&info, 0, sizeof(info));

    // Suspended, so the master cannot start a Copy-QueueProc before it is in the job.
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

/** @brief Send one request frame with a QueueNameBody to CopyMaster and read the reply frame. */
static bool RequestFromCopyMaster(uint8_t type, const char* queueName, FrameHeader* reply,
    uint8_t* replyBody, uint32_t capacity)
{
    TcpConnection master;
    if (!master.Connect("127.0.0.1", COPY_MASTER_PORT))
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

/** @brief Send PAIR_HELLO and return the port from PAIR_HELLO_REPLY. */
static bool RequestCopyPort(const char* queueName, uint16_t* port)
{
    FrameHeader reply;
    uint8_t body[CONNECT_REPLY_BODY_SIZE];
    PortBody portBody;
    if (!RequestFromCopyMaster((uint8_t)MessageType::PAIR_HELLO, queueName, &reply, body, sizeof(body)) ||
        reply.type != (uint8_t)MessageType::PAIR_HELLO_REPLY ||
        reply.bodyLength != CONNECT_REPLY_BODY_SIZE ||
        !DeserializePortBody(body, &portBody))
    {
        return false;
    }
    *port = portBody.port;
    return true;
}

/** @brief Send PAIR_HELLO until it succeeds (the master needs a moment before it listens on port 6000). */
static bool RequestCopyPortWithRetry(const char* queueName, uint16_t* port)
{
    for (int attempt = 0; attempt < 50; ++attempt)
    {
        if (RequestCopyPort(queueName, port))
        {
            return true;
        }
        Sleep(100);
    }
    return false;
}

/** @brief Send one request and check that CopyMaster answers ERROR_MSG(ERR_BAD_FRAME). */
static bool ExpectBadFrame(uint8_t type, const char* queueName)
{
    FrameHeader reply;
    uint8_t body[ERROR_BODY_SIZE];
    ErrorBody error;
    return RequestFromCopyMaster(type, queueName, &reply, body, sizeof(body)) &&
           reply.type == (uint8_t)MessageType::ERROR_MSG &&
           DeserializeErrorBody(body, &error) &&
           error.errorCode == (uint16_t)ERR_BAD_FRAME;
}

/** @brief Input and result of one concurrent PAIR_HELLO in CopyMasterEndToEnd. */
struct CopyRaceRequest
{
    const char* queueName;
    bool ok;
    uint16_t port;
};

/** @brief Thread entry: send one PAIR_HELLO and store the result in the CopyRaceRequest. */
static DWORD WINAPI CopyRaceThread(LPVOID parameter)
{
    CopyRaceRequest* request = static_cast<CopyRaceRequest*>(parameter);
    request->ok = RequestCopyPort(request->queueName, &request->port);
    return 0;
}

TEST(CopyMasterEndToEnd)
{
    SocketInit sockets;
    HANDLE job = StartCopyMasterInJob(NULL);
    ASSERT_TRUE(job != NULL);
    JobGuard guard(job);   // ends the master and every Copy-QueueProc it started

    // Unknown queue: a Copy-QueueProc is started and its port is returned.
    uint16_t port = 0;
    ASSERT_TRUE(RequestCopyPortWithRetry("red-e2e", &port));
    ASSERT_TRUE(port != 0);
    ASSERT_EQ(JobProcessCount(job), 2u);   // master + one Copy-QueueProc

    // The returned port accepts the direct connection that Original-QueueProc opens.
    TcpConnection direct;
    ASSERT_TRUE(direct.Connect("127.0.0.1", port));
    direct.Close();

    // Known queue: the running process is reused.
    uint16_t samePort = 0;
    ASSERT_TRUE(RequestCopyPort("red-e2e", &samePort));
    ASSERT_EQ(samePort, port);
    ASSERT_EQ(JobProcessCount(job), 2u);

    // A second queue gets its own process and port.
    uint16_t otherPort = 0;
    ASSERT_TRUE(RequestCopyPort("red-other", &otherPort));
    ASSERT_TRUE(otherPort != 0);
    ASSERT_TRUE(otherPort != port);
    ASSERT_EQ(JobProcessCount(job), 3u);

    // Two concurrent PAIR_HELLOs for a new queue must start exactly one process.
    CopyRaceRequest first = { "red-race", false, 0 };
    CopyRaceRequest second = { "red-race", false, 0 };
    Thread firstThread;
    Thread secondThread;
    ASSERT_TRUE(firstThread.Start(CopyRaceThread, &first));
    ASSERT_TRUE(secondThread.Start(CopyRaceThread, &second));
    ASSERT_EQ(firstThread.Join(), 0u);
    ASSERT_EQ(secondThread.Join(), 0u);
    ASSERT_TRUE(first.ok);
    ASSERT_TRUE(second.ok);
    ASSERT_TRUE(first.port != 0);
    ASSERT_EQ(first.port, second.port);
    ASSERT_EQ(JobProcessCount(job), 4u);

    // Anything but a valid PAIR_HELLO gets ERROR_MSG(ERR_BAD_FRAME) and starts no process:
    // DATA is never routed through a master, and CONNECT belongs to OriginalMaster.
    ASSERT_TRUE(ExpectBadFrame((uint8_t)MessageType::DATA, "red-e2e"));
    ASSERT_TRUE(ExpectBadFrame((uint8_t)MessageType::CONNECT, "red-e2e"));
    ASSERT_TRUE(ExpectBadFrame((uint8_t)MessageType::PAIR_HELLO, "bad name"));
    ASSERT_TRUE(ExpectBadFrame((uint8_t)MessageType::PAIR_HELLO, "Red-E2E"));   // uppercase is not allowed
    ASSERT_TRUE(ExpectBadFrame((uint8_t)MessageType::PAIR_HELLO, "nul"));       // reserved device name
    ASSERT_EQ(JobProcessCount(job), 4u);

    return true;
}

TEST(CopyMasterRelaunchesDeadQueueProc)
{
    SocketInit sockets;
    uint32_t masterId = 0;
    HANDLE job = StartCopyMasterInJob(&masterId);
    ASSERT_TRUE(job != NULL);
    JobGuard guard(job);

    uint16_t port = 0;
    ASSERT_TRUE(RequestCopyPortWithRetry("red-relaunch", &port));
    ASSERT_EQ(JobProcessCount(job), 2u);   // master + one Copy-QueueProc

    // The only running process in the job besides the master is the registered Copy-QueueProc.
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
    ASSERT_TRUE(RequestCopyPort("red-relaunch", &port));
    ASSERT_EQ(JobProcessCount(job), 3u);

    idCount = JobProcessIds(job, ids, MAX_JOB_PROCESSES);
    ASSERT_EQ(idCount, 2u);   // master + the new Copy-QueueProc; the old one is gone
    bool oldStillListed = false;
    for (uint32_t i = 0; i < idCount; ++i)
    {
        if (ids[i] == queueProcId)
        {
            oldStillListed = true;
        }
    }
    ASSERT_TRUE(!oldStillListed);

    uint16_t samePort = 0;
    ASSERT_TRUE(RequestCopyPort("red-relaunch", &samePort));   // the new process is reused, not started again
    ASSERT_EQ(samePort, port);
    ASSERT_EQ(JobProcessCount(job), 3u);

    return true;
}

// Step 3 tests for Copy-QueueProc. The test plays Original-QueueProc: it pairs through CopyMaster, sends DATA
// one message at a time and waits for each ACK, as in Step 3 (no send window, no GET_MESSAGES).

/** @brief Longest wait for one ACK from Copy-QueueProc; a missing ACK fails the test instead of blocking it. */
#define COPY_ACK_TIMEOUT_MS 5000
/** @brief Number of messages the Step 3 test sends (milestone M2). */
#define COPY_TEST_MESSAGES 100

/** @brief Build the path of the log Copy-QueueProc keeps for queueName ("copy-data" next to the executables). */
static bool BuildCopyLogPath(const char* queueName, char* path, DWORD capacity)
{
    char fileName[QUEUE_NAME_MAX + 32];
    return sprintf_s(fileName, sizeof(fileName), "copy-data\\%s.log", queueName) > 0 &&
           BuildSiblingPath(fileName, path, capacity);
}

/**
 * @brief Read the messageIds of the DATA records in a Copy log, oldest first, into the caller's ids.
 * Copy-QueueProc may have the log open for writing, so it is opened for reading with write sharing.
 * @return the number of records, or -1 if the file cannot be read or holds a partial or unexpected record.
 */
static int ReadCopyLogIds(const char* path, uint64_t* ids, int capacity)
{
    HANDLE file = CreateFileA(path, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING,
        FILE_ATTRIBUTE_NORMAL, NULL);
    if (file == INVALID_HANDLE_VALUE)
    {
        return -1;
    }
    int count = 0;
    bool valid = true;
    uint8_t record[LOG_DATA_RECORD_SIZE];
    for (;;)
    {
        DWORD read = 0;
        if (!ReadFile(file, record, sizeof(record), &read, NULL))
        {
            valid = false;
            break;
        }
        if (read == 0)
        {
            break;   // end of the file
        }
        DataBody body;
        if (read != sizeof(record) || record[0] != LOG_RECORD_DATA || !DeserializeDataBody(record + 1, &body) ||
            count >= capacity)
        {
            valid = false;
            break;
        }
        ids[count++] = body.messageId;
    }
    CloseHandle(file);
    return valid ? count : -1;
}

/** @brief Send one DATA frame the way Original-QueueProc does; true if the reply is the ACK with the same ID. */
static bool SendDataExpectAck(TcpConnection* connection, uint64_t messageId)
{
    DataBody body = {};
    body.messageId = messageId;
    body.deviceNumber = 1;
    body.current = 1.5f;
    body.voltage = 230.0f;
    body.power = body.current * body.voltage;
    uint8_t bytes[DATA_BODY_SIZE];

    FrameHeader reply;
    uint8_t replyBody[ACK_BODY_SIZE];
    AckBody ack;
    return SerializeDataBody(&body, bytes) &&
           WriteFrame(connection, (uint8_t)MessageType::DATA, bytes, sizeof(bytes)) &&
           ReadFrame(connection, &reply, replyBody, sizeof(replyBody)) &&
           reply.type == (uint8_t)MessageType::ACK && reply.bodyLength == ACK_BODY_SIZE &&
           DeserializeAckBody(replyBody, &ack) && ack.messageId == messageId;
}

TEST(CopyQueueProcStoresEachMessageBeforeItsAck)
{
    SocketInit sockets;
    const char* queueName = "red-copy-store";
    char logPath[MAX_PATH];
    ASSERT_TRUE(BuildCopyLogPath(queueName, logPath, MAX_PATH));
    (void)DeleteFileA(logPath);   // start from an empty log; on the first run the file does not exist yet

    HANDLE job = StartCopyMasterInJob(NULL);
    ASSERT_TRUE(job != NULL);
    JobGuard guard(job);   // ends the master and the Copy-QueueProc it started
    uint16_t port = 0;
    ASSERT_TRUE(RequestCopyPortWithRetry(queueName, &port));

    TcpConnection original;   // plays Original-QueueProc on the direct connection
    ASSERT_TRUE(original.Connect("127.0.0.1", port));
    ASSERT_TRUE(original.SetTimeout(COPY_ACK_TIMEOUT_MS));

    // One message at a time: when its ACK arrives, the message must already be the last record of the log.
    uint64_t ids[COPY_TEST_MESSAGES + 1];
    for (uint64_t id = 1; id <= COPY_TEST_MESSAGES; ++id)
    {
        ASSERT_TRUE(SendDataExpectAck(&original, id));
        int count = ReadCopyLogIds(logPath, ids, COPY_TEST_MESSAGES + 1);
        ASSERT_EQ(count, (int)id);
        ASSERT_EQ(ids[count - 1], id);
    }

    // A resent message (as after a reconnect) gets its ACK again but is not written a second time.
    ASSERT_TRUE(SendDataExpectAck(&original, 50));
    ASSERT_EQ(ReadCopyLogIds(logPath, ids, COPY_TEST_MESSAGES + 1), COPY_TEST_MESSAGES);

    return true;
}

// Step 4 tests for Copy-QueueProc: batches, a failed write, a broken connection, lost ACKs and a restart. The test
// plays Original-QueueProc: it sends up to SEND_WINDOW_SIZE messages without waiting and resends unacknowledged ones.

/** @brief Number of messages in the Step 4 volume test: 10 devices x 1000 messages (milestone M3). */
#define COPY_M3_MESSAGES 10000
/** @brief Number of devices in the Step 4 volume test. */
#define COPY_M3_DEVICES 10

/** @brief Send one DATA frame without waiting for its ACK. */
static bool SendData(TcpConnection* connection, uint64_t messageId)
{
    DataBody body = {};
    body.messageId = messageId;
    body.deviceNumber = (uint32_t)((messageId - 1) % COPY_M3_DEVICES + 1);
    body.current = 1.5f;
    body.voltage = 230.0f;
    body.power = body.current * body.voltage;
    uint8_t bytes[DATA_BODY_SIZE];
    return SerializeDataBody(&body, bytes) &&
           WriteFrame(connection, (uint8_t)MessageType::DATA, bytes, sizeof(bytes));
}

/** @brief Read one frame and return the messageId of its ACK in messageId; false for any other frame or an error. */
static bool ReadAck(TcpConnection* connection, uint64_t* messageId)
{
    FrameHeader reply;
    uint8_t body[ACK_BODY_SIZE];
    AckBody ack;
    if (!ReadFrame(connection, &reply, body, sizeof(body)) || reply.type != (uint8_t)MessageType::ACK ||
        reply.bodyLength != ACK_BODY_SIZE || !DeserializeAckBody(body, &ack))
    {
        return false;
    }
    *messageId = ack.messageId;
    return true;
}

/** @brief Open the direct connection to Copy-QueueProc with a time limit for everything done on it. */
static bool ConnectToCopy(TcpConnection* connection, uint16_t port, DWORD timeoutMs)
{
    return connection->Connect("127.0.0.1", port) && connection->SetTimeout(timeoutMs);
}

/** @brief Return the ID of the only process in the job besides the master, or 0. */
static uint32_t FindCopyQueueProcId(HANDLE job, uint32_t masterId)
{
    uint32_t ids[MAX_JOB_PROCESSES];
    uint32_t count = JobProcessIds(job, ids, MAX_JOB_PROCESSES);
    for (uint32_t i = 0; i < count; ++i)
    {
        if (ids[i] != masterId)
        {
            return ids[i];
        }
    }
    return 0;
}

/** @brief Return true if the log holds exactly the messages 1..count, each one once and in order. */
static bool LogHoldsExactly(const char* path, int count)
{
    uint64_t* ids = new uint64_t[count + 1];
    int found = ReadCopyLogIds(path, ids, count + 1);
    bool ok = found == count;
    for (int i = 0; ok && i < count; ++i)
    {
        ok = ids[i] == (uint64_t)i + 1;
    }
    if (!ok)
    {
        printf("  log: %d record(s), expected exactly 1..%d\n", found, count);
    }
    delete[] ids;
    return ok;
}

/**
 * @brief Send every message up to last that has no ACK yet, oldest first, with at most SEND_WINDOW_SIZE in flight.
 * Stops as soon as *ackedCount reaches stopAt: the messages still in flight then have no ACK, as after a break.
 * @param acked One flag per messageId; *ackedCount is the number of set flags.
 * @return false if a send fails or a frame is not the ACK of a message in flight.
 */
static bool SendWindow(TcpConnection* connection, bool* acked, uint32_t* ackedCount, uint32_t last, uint32_t stopAt)
{
    uint32_t next = 1;
    uint32_t inFlight = 0;
    while (*ackedCount < stopAt)
    {
        for (; next <= last && inFlight < SEND_WINDOW_SIZE; ++next)
        {
            if (!acked[next])
            {
                if (!SendData(connection, next))
                {
                    return false;
                }
                ++inFlight;
            }
        }
        uint64_t id = 0;
        if (!ReadAck(connection, &id) || id == 0 || id >= next || acked[id])
        {
            return false;
        }
        acked[id] = true;
        ++*ackedCount;
        --inFlight;
    }
    return true;
}

TEST(CopyQueueProcAcksEveryMessageOfABatch)
{
    SocketInit sockets;
    const char* queueName = "red-copy-batch";
    char logPath[MAX_PATH];
    ASSERT_TRUE(BuildCopyLogPath(queueName, logPath, MAX_PATH));
    (void)DeleteFileA(logPath);

    HANDLE job = StartCopyMasterInJob(NULL);
    ASSERT_TRUE(job != NULL);
    JobGuard guard(job);
    uint16_t port = 0;
    ASSERT_TRUE(RequestCopyPortWithRetry(queueName, &port));
    TcpConnection original;
    ASSERT_TRUE(ConnectToCopy(&original, port, COPY_ACK_TIMEOUT_MS));

    // Every message is sent twice in a row before any ACK is read, so both copies wait in the queue together.
    const uint32_t messages = 100;   // more than one batch
    for (uint32_t id = 1; id <= messages; ++id)
    {
        ASSERT_TRUE(SendData(&original, id));
        ASSERT_TRUE(SendData(&original, id));
    }
    uint32_t acks[messages + 1] = {};
    for (uint32_t i = 0; i < 2 * messages; ++i)
    {
        uint64_t id = 0;
        ASSERT_TRUE(ReadAck(&original, &id));
        ASSERT_TRUE(id >= 1 && id <= messages);
        ++acks[id];
    }
    for (uint32_t id = 1; id <= messages; ++id)
    {
        ASSERT_EQ(acks[id], 2u);
    }
    ASSERT_TRUE(LogHoldsExactly(logPath, (int)messages));   // the second copy got an ACK but was not written
    return true;
}

TEST(CopyQueueProcSendsNoAckWhenTheWriteFails)
{
    SocketInit sockets;
    const char* queueName = "red-copy-fail";
    char logPath[MAX_PATH];
    ASSERT_TRUE(BuildCopyLogPath(queueName, logPath, MAX_PATH));
    (void)DeleteFileA(logPath);

    HANDLE job = StartCopyMasterInJob(NULL);
    ASSERT_TRUE(job != NULL);
    JobGuard guard(job);
    uint16_t port = 0;
    ASSERT_TRUE(RequestCopyPortWithRetry(queueName, &port));
    TcpConnection original;
    ASSERT_TRUE(ConnectToCopy(&original, port, COPY_ACK_TIMEOUT_MS));
    ASSERT_TRUE(SendDataExpectAck(&original, 1));
    ASSERT_TRUE(SendDataExpectAck(&original, 2));

    // Simulated disk error: everything after the two records is locked, so WriteFile in Copy-QueueProc fails.
    ScopedHandle file(CreateFileA(logPath, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING,
        FILE_ATTRIBUTE_NORMAL, NULL));
    ASSERT_TRUE(file.Get() != INVALID_HANDLE_VALUE);
    const DWORD lockStart = 2 * LOG_DATA_RECORD_SIZE;
    const DWORD lockLength = 1024 * 1024;
    ASSERT_TRUE(LockFile(file.Get(), lockStart, 0, lockLength, 0));

    // First the failed write itself, then a new connection while the log still cannot be used.
    for (int attempt = 0; attempt < 2; ++attempt)
    {
        if (attempt > 0)
        {
            ASSERT_TRUE(ConnectToCopy(&original, port, COPY_ACK_TIMEOUT_MS));
        }
        for (uint32_t id = 3; id <= 12; ++id)
        {
            (void)SendData(&original, id);   // may fail: the connection is closed after the first failed batch
        }
        ULONGLONG start = GetTickCount64();
        uint64_t id = 0;
        ASSERT_TRUE(!ReadAck(&original, &id));                         // ERROR_MSG or a closed connection
        ASSERT_TRUE(GetTickCount64() - start < COPY_ACK_TIMEOUT_MS);   // and not just silence
        original.Close();
    }

    // The error is gone: the resent messages are stored once, after the two old ones.
    ASSERT_TRUE(UnlockFile(file.Get(), lockStart, 0, lockLength, 0));
    ASSERT_TRUE(LogHoldsExactly(logPath, 2));
    ASSERT_TRUE(ConnectToCopy(&original, port, COPY_ACK_TIMEOUT_MS));
    for (uint32_t id = 3; id <= 12; ++id)
    {
        ASSERT_TRUE(SendDataExpectAck(&original, id));
    }
    ASSERT_TRUE(LogHoldsExactly(logPath, 12));
    return true;
}

TEST(CopyQueueProcM3DisconnectAndRestartNoLossNoDuplicates)
{
    SocketInit sockets;
    const char* queueName = "red-copy-m3";
    const DWORD phaseTimeoutMs = 30000;
    char logPath[MAX_PATH];
    ASSERT_TRUE(BuildCopyLogPath(queueName, logPath, MAX_PATH));
    (void)DeleteFileA(logPath);

    uint32_t masterId = 0;
    HANDLE job = StartCopyMasterInJob(&masterId);
    ASSERT_TRUE(job != NULL);
    JobGuard guard(job);
    uint16_t port = 0;
    ASSERT_TRUE(RequestCopyPortWithRetry(queueName, &port));

    static bool acked[COPY_M3_MESSAGES + 1];
    memset(acked, 0, sizeof(acked));
    uint32_t ackedCount = 0;

    // 1. The connection breaks with a full window: stored messages lose their ACK and are sent again.
    TcpConnection original;
    ASSERT_TRUE(ConnectToCopy(&original, port, phaseTimeoutMs));
    ASSERT_TRUE(SendWindow(&original, acked, &ackedCount, COPY_M3_MESSAGES, 2000));
    original.Close();

    // 2. The same process accepts the new connection; then Copy-QueueProc is killed with a full window.
    uint16_t samePort = 0;
    ASSERT_TRUE(RequestCopyPort(queueName, &samePort));
    ASSERT_EQ(samePort, port);
    ASSERT_TRUE(ConnectToCopy(&original, port, phaseTimeoutMs));
    ASSERT_TRUE(SendWindow(&original, acked, &ackedCount, COPY_M3_MESSAGES, 5000));
    uint32_t queueProcId = FindCopyQueueProcId(job, masterId);
    ASSERT_TRUE(queueProcId != 0);
    TerminateById(queueProcId);
    original.Close();

    // 3. The new process rebuilds its index from the log, so messages stored before the kill are not written again.
    ASSERT_TRUE(RequestCopyPort(queueName, &port));
    ASSERT_TRUE(ConnectToCopy(&original, port, phaseTimeoutMs));
    ASSERT_TRUE(SendWindow(&original, acked, &ackedCount, COPY_M3_MESSAGES, COPY_M3_MESSAGES));
    ASSERT_TRUE(LogHoldsExactly(logPath, COPY_M3_MESSAGES));
    return true;
}

// Step 5 tests for Copy-QueueProc: the answer to GET_MESSAGES (contract section 7). The test plays Original-QueueProc.

/**
 * @brief Send GET_MESSAGES and read the RESPONSE packets up to the one with isLast = 1.
 * The messages must have the IDs 1, 2, 3... in this order. packets and messages receive the numbers read.
 * @return false if a send or a read fails, a packet is invalid, another frame arrives or an ID is wrong.
 */
static bool GetStoredMessages(TcpConnection* connection, uint32_t* packets, uint32_t* messages)
{
    *packets = 0;
    *messages = 0;
    if (!WriteFrame(connection, (uint8_t)MessageType::GET_MESSAGES, NULL, 0))
    {
        return false;
    }

    uint8_t body[RESPONSE_HEADER_SIZE + INTEGRITY_PACKET_MAX_RECORDS * DATA_BODY_SIZE];
    ResponseHeader response = {};
    while (response.isLast == 0)
    {
        FrameHeader reply;
        if (!ReadFrame(connection, &reply, body, sizeof(body)) || reply.type != (uint8_t)MessageType::RESPONSE ||
            reply.bodyLength < RESPONSE_HEADER_SIZE || !DeserializeResponseHeader(body, &response) ||
            response.isLast > 1 ||
            reply.bodyLength != (uint32_t)(RESPONSE_HEADER_SIZE + response.count * DATA_BODY_SIZE))
        {
            return false;
        }
        for (uint32_t i = 0; i < response.count; ++i)
        {
            DataBody message;
            if (!DeserializeDataBody(body + RESPONSE_HEADER_SIZE + i * DATA_BODY_SIZE, &message) ||
                message.messageId != *messages + 1)
            {
                return false;
            }
            ++*messages;
        }
        ++*packets;
    }
    return true;
}

TEST(CopyQueueProcAnswersGetMessagesWithAnEmptyLog)
{
    SocketInit sockets;
    const char* queueName = "red-copy-get-empty";
    char logPath[MAX_PATH];
    ASSERT_TRUE(BuildCopyLogPath(queueName, logPath, MAX_PATH));
    (void)DeleteFileA(logPath);

    HANDLE job = StartCopyMasterInJob(NULL);
    ASSERT_TRUE(job != NULL);
    JobGuard guard(job);
    uint16_t port = 0;
    ASSERT_TRUE(RequestCopyPortWithRetry(queueName, &port));
    TcpConnection original;
    ASSERT_TRUE(ConnectToCopy(&original, port, COPY_ACK_TIMEOUT_MS));

    uint32_t packets = 0;
    uint32_t messages = 0;
    ASSERT_TRUE(GetStoredMessages(&original, &packets, &messages));
    ASSERT_EQ(packets, 1u);
    ASSERT_EQ(messages, 0u);
    ASSERT_TRUE(SendDataExpectAck(&original, 1));   // the next frame is the ACK: no second packet was sent
    return true;
}

TEST(CopyQueueProcSendsTenThousandMessagesInTwentyPackets)
{
    SocketInit sockets;
    const char* queueName = "red-copy-get-m4";
    char logPath[MAX_PATH];
    ASSERT_TRUE(BuildCopyLogPath(queueName, logPath, MAX_PATH));
    (void)DeleteFileA(logPath);

    HANDLE job = StartCopyMasterInJob(NULL);
    ASSERT_TRUE(job != NULL);
    JobGuard guard(job);
    uint16_t port = 0;
    ASSERT_TRUE(RequestCopyPortWithRetry(queueName, &port));
    TcpConnection original;
    ASSERT_TRUE(ConnectToCopy(&original, port, COPY_ACK_TIMEOUT_MS));

    static bool acked[COPY_M3_MESSAGES + 1];
    memset(acked, 0, sizeof(acked));
    uint32_t ackedCount = 0;
    ASSERT_TRUE(SendWindow(&original, acked, &ackedCount, COPY_M3_MESSAGES, COPY_M3_MESSAGES));

    uint32_t packets = 0;
    uint32_t messages = 0;
    ASSERT_TRUE(GetStoredMessages(&original, &packets, &messages));
    ASSERT_EQ(packets, 20u);   // 10,000 / 500, without an empty packet at the end
    ASSERT_EQ(messages, (uint32_t)COPY_M3_MESSAGES);
    return true;
}

TEST(CopyQueueProcStoresNewMessagesAfterGetMessages)
{
    SocketInit sockets;
    const char* queueName = "red-copy-get-append";
    char logPath[MAX_PATH];
    ASSERT_TRUE(BuildCopyLogPath(queueName, logPath, MAX_PATH));
    (void)DeleteFileA(logPath);

    HANDLE job = StartCopyMasterInJob(NULL);
    ASSERT_TRUE(job != NULL);
    JobGuard guard(job);
    uint16_t port = 0;
    ASSERT_TRUE(RequestCopyPortWithRetry(queueName, &port));
    TcpConnection original;
    ASSERT_TRUE(ConnectToCopy(&original, port, COPY_ACK_TIMEOUT_MS));
    for (uint32_t id = 1; id <= 3; ++id)
    {
        ASSERT_TRUE(SendDataExpectAck(&original, id));
    }

    uint32_t packets = 0;
    uint32_t messages = 0;
    ASSERT_TRUE(GetStoredMessages(&original, &packets, &messages));
    ASSERT_EQ(packets, 1u);
    ASSERT_EQ(messages, 3u);

    // Reading the log must not move the place where the next message is written.
    ASSERT_TRUE(SendDataExpectAck(&original, 4));
    ASSERT_TRUE(LogHoldsExactly(logPath, 4));
    ASSERT_TRUE(GetStoredMessages(&original, &packets, &messages));
    ASSERT_EQ(packets, 1u);
    ASSERT_EQ(messages, 4u);
    return true;
}
