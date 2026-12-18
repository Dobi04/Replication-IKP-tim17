#include "../TestFramework.h"
#include "Common/ByteOrder.h"
#include "Common/Constants.h"
#include "Common/LogFormat.h"
#include "Common/MessageTypes.h"
#include "Common/Protocol.h"
#include "Common/Sync.h"
#include "Net/FrameIO.h"
#include "Net/SocketInit.h"
#include "Net/TcpConnection.h"
#include "../../src/apps/OriginalQueueProc/GetMessagesRelay.h"
#include "../../src/apps/OriginalQueueProc/IntegrityUpdate.h"
#include "../../src/apps/OriginalQueueProc/PendingQueue.h"
#include "../../src/apps/OriginalQueueProc/SenderThread.h"
#include "FakeCopy.h"
#include "ProcessTestHelpers.h"
#include "QueueProcTestHelpers.h"

#include <crtdbg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "ClientLib/ClientLib.h"   // last: removes the Windows SendMessage macro

// Step 5 tests: integrity update at startup (GET_MESSAGES / RESPONSE, staging file, next messageId),
// device handshake with BUSY, the GET_MESSAGES relay, and ClientLib Connect / GetMessages.
// Most run the real OriginalQueueProc.exe against FakeCopy, each with a fresh data folder (TestDataDir).
// Ports 5000 and 6000 must be free.

// ---------------------------------------------------------------------------------------------
// Helpers
// ---------------------------------------------------------------------------------------------

/** @brief Build a RESPONSE body with records firstId..firstId+count-1; returns its length. */
static uint32_t BuildPacket(uint8_t* body, uint16_t count, uint8_t isLast, uint64_t firstId)
{
    body[0] = (uint8_t)(count >> 8);
    body[1] = (uint8_t)(count & 0xFF);
    body[2] = isLast;
    for (uint32_t i = 0; i < count; ++i)
    {
        DataBody record = FakeCopy::PreloadedMessage(firstId + i);
        (void)SerializeDataBody(&record, body + RESPONSE_HEADER_SIZE + i * DATA_BODY_SIZE);
    }
    return RESPONSE_HEADER_SIZE + (uint32_t)count * DATA_BODY_SIZE;
}

/** @brief Write a LocalLog with DATA 1..count and ACKED 1..acked (a log left by an earlier run). */
static bool WriteLocalLog(const char* path, uint32_t count, uint32_t acked)
{
    uint32_t length = count * LOG_DATA_RECORD_SIZE + acked * LOG_ACKED_RECORD_SIZE;
    uint8_t* bytes = (uint8_t*)malloc(length);
    if (bytes == NULL)
    {
        return false;
    }
    uint8_t* next = bytes;
    for (uint32_t id = 1; id <= count; ++id)
    {
        DataBody body = MakeMeasurement(50, id);
        body.messageId = id;
        BuildDataRecord(body, next);
        next += LOG_DATA_RECORD_SIZE;
        if (id <= acked)   // right behind its DATA: recovery allows at most 1024 pending messages
        {
            BuildAckedRecord(id, next);
            next += LOG_ACKED_RECORD_SIZE;
        }
    }
    bool ok = WriteWholeFile(path, bytes, length);
    free(bytes);
    return ok;
}

/** @brief Check that the staging file holds exactly the preloaded records firstId..firstId+count-1, in order. */
static bool StagingHoldsPreloaded(const char* path, uint64_t firstId, uint32_t count)
{
    FILE* file = NULL;
    if (FileSize(path) != (int64_t)count * DATA_BODY_SIZE || fopen_s(&file, path, "rb") != 0 || file == NULL)
    {
        printf("  staging file: %lld bytes, expected %u records\n", (long long)FileSize(path), (unsigned int)count);
        return false;
    }
    bool ok = true;
    for (uint32_t i = 0; i < count && ok; ++i)
    {
        uint8_t bytes[DATA_BODY_SIZE];
        DataBody record;
        DataBody expected = FakeCopy::PreloadedMessage(firstId + i);
        ok = fread(bytes, 1, sizeof(bytes), file) == sizeof(bytes) && DeserializeDataBody(bytes, &record) &&
             record.messageId == expected.messageId && SameMeasurement(record, expected);
    }
    fclose(file);
    return ok;
}

/** @brief Send GET_MESSAGES the way ClientLib does. */
static bool SendGetMessages(TcpConnection* device)
{
    return WriteFrame(device, (uint8_t)MessageType::GET_MESSAGES, NULL, 0);
}

/**
 * @brief Read one whole answer to GET_MESSAGES and check that it is preloaded records 1..expected in order.
 * @param packets Receives the number of RESPONSE packets.
 */
static bool ReadPreloadedAnswer(TcpConnection* device, uint32_t expected, uint32_t* packets)
{
    uint8_t* body = (uint8_t*)malloc(RESPONSE_BODY_MAX);
    if (body == NULL)
    {
        return false;
    }
    uint32_t received = 0;
    bool ok = true;
    bool last = false;
    *packets = 0;
    while (ok && !last)
    {
        FrameHeader header;
        ResponseHeader response = { 0, 0 };
        ok = ReadFrame(device, &header, body, RESPONSE_BODY_MAX) &&
             header.type == (uint8_t)MessageType::RESPONSE && ParseResponsePacket(body, header.bodyLength, &response);
        for (uint32_t i = 0; ok && i < response.count; ++i)
        {
            DataBody record;
            DataBody wanted = FakeCopy::PreloadedMessage(++received);
            ok = DeserializeDataBody(body + RESPONSE_HEADER_SIZE + i * DATA_BODY_SIZE, &record) &&
                 record.messageId == wanted.messageId && SameMeasurement(record, wanted);
        }
        if (ok)
        {
            ++*packets;
            last = response.isLast == 1;
        }
    }
    free(body);
    if (!ok || received != expected)
    {
        printf("  answer: %u records in %u packets, expected %u records\n", (unsigned int)received,
            (unsigned int)*packets, (unsigned int)expected);
        return false;
    }
    return true;
}

/** @brief Wait until OriginalMaster.exe listens on its port. */
static bool WaitForMaster()
{
    for (int attempt = 0; attempt < 100; ++attempt)
    {
        TcpConnection probe;
        if (probe.Connect("127.0.0.1", ORIGINAL_MASTER_PORT))
        {
            return true;
        }
        Sleep(50);
    }
    return false;
}

// ---------------------------------------------------------------------------------------------
// Unit tests
// ---------------------------------------------------------------------------------------------

TEST(ResponsePacketValidation)
{
    uint8_t* body = (uint8_t*)calloc(RESPONSE_BODY_MAX + DATA_BODY_SIZE, 1);
    ASSERT_TRUE(body != NULL);
    ResponseHeader header;

    uint32_t length = BuildPacket(body, INTEGRITY_PACKET_MAX_RECORDS, 1, 1);
    ASSERT_EQ(length, (uint32_t)RESPONSE_BODY_MAX);
    ASSERT_TRUE(ParseResponsePacket(body, length, &header));
    ASSERT_EQ(header.count, INTEGRITY_PACKET_MAX_RECORDS);
    ASSERT_EQ(header.isLast, 1);
    ASSERT_TRUE(!ParseResponsePacket(body, length - 1, &header));
    ASSERT_TRUE(!ParseResponsePacket(body, length + 1, &header));
    body[2] = 2;   // isLast must be 0 or 1
    ASSERT_TRUE(!ParseResponsePacket(body, length, &header));

    length = BuildPacket(body, INTEGRITY_PACKET_MAX_RECORDS + 1, 1, 1);
    ASSERT_TRUE(!ParseResponsePacket(body, length, &header));   // the length matches, but 501 records

    length = BuildPacket(body, 0, 1, 1);   // empty Copy
    ASSERT_TRUE(ParseResponsePacket(body, length, &header));
    ASSERT_EQ(header.count, 0);
    ASSERT_TRUE(!ParseResponsePacket(body, RESPONSE_HEADER_SIZE - 1, &header));
    ASSERT_TRUE(!ParseResponsePacket(body, 0, &header));
    ASSERT_TRUE(!ParseResponsePacket(NULL, length, &header));
    ASSERT_TRUE(!ParseResponsePacket(body, length, NULL));
    free(body);
    return true;
}

TEST(IntegrityUpdateStagesPacketsAndRestarts)
{
    TestDataDir data;
    ASSERT_TRUE(data.IsReady());
    char path[MAX_PATH];
    wchar_t widePath[MAX_PATH];
    ASSERT_TRUE(data.StagingPath("unit", path, MAX_PATH));
    ASSERT_TRUE(MultiByteToWideChar(CP_ACP, 0, path, -1, widePath, MAX_PATH) > 0);
    static uint8_t body[RESPONSE_BODY_MAX];

    IntegrityUpdate update;
    ASSERT_TRUE(!update.Begin());   // no path yet
    ASSERT_TRUE(!update.SetStagingPath(L""));
    ASSERT_TRUE(update.SetStagingPath(widePath));
    ASSERT_TRUE(!update.ProcessPacket(body, BuildPacket(body, 1, 1, 1)));   // not started

    // First attempt: breaks after one packet.
    ASSERT_TRUE(update.Begin());
    ASSERT_TRUE(!update.Begin());
    ASSERT_TRUE(update.ProcessPacket(body, BuildPacket(body, 500, 0, 5000)));
    ASSERT_TRUE(update.IsRunning());
    ASSERT_TRUE(!update.IsComplete(NULL));
    update.Abort();
    ASSERT_TRUE(!update.IsRunning());
    ASSERT_EQ(FileSize(path), 500 * DATA_BODY_SIZE);

    // Second attempt starts from the beginning: file and maximum do not keep the first attempt.
    ASSERT_TRUE(update.Begin());
    ASSERT_EQ(FileSize(path), 0);
    ASSERT_TRUE(update.ProcessPacket(body, BuildPacket(body, 500, 0, 1)));
    ASSERT_TRUE(update.ProcessPacket(body, BuildPacket(body, 20, 1, 501)));
    IntegrityResult result;
    ASSERT_TRUE(update.IsComplete(&result));
    ASSERT_EQ(result.maxIdCopy, 520u);
    ASSERT_EQ(result.records, 520u);
    ASSERT_EQ(result.packets, 2u);
    ASSERT_TRUE(StagingHoldsPreloaded(path, 1, 520));
    ASSERT_TRUE(!update.ProcessPacket(body, BuildPacket(body, 20, 1, 501)));   // a second last packet

    ASSERT_TRUE(!update.IsSynchronized());
    update.MarkSynchronized();
    ASSERT_TRUE(update.IsSynchronized());
    update.Abort();   // a later broken link does not undo the synchronization
    ASSERT_TRUE(update.IsSynchronized());
    ASSERT_TRUE(!update.Begin());

    // IDs that leave no valid next ID are refused.
    IntegrityUpdate bad;
    ASSERT_TRUE(bad.SetStagingPath(widePath));
    ASSERT_TRUE(bad.Begin());
    ASSERT_TRUE(!bad.ProcessPacket(body, BuildPacket(body, 1, 1, 0)));
    ASSERT_TRUE(!bad.ProcessPacket(body, BuildPacket(body, 1, 1, UINT64_MAX)));
    ASSERT_TRUE(!bad.IsComplete(NULL));
    return true;
}

TEST(PendingQueueRaiseNextMessageIdNeverGoesDown)
{
    PendingQueue* queue = new PendingQueue();
    DataBody recovered = MakeMeasurement(1, 1);
    recovered.messageId = 7;
    ASSERT_TRUE(queue->Restore(&recovered, 1, 8));
    ASSERT_EQ(queue->RaiseNextMessageId(1), 8u);      // empty Copy
    ASSERT_EQ(queue->RaiseNextMessageId(101), 101u);
    ASSERT_EQ(queue->RaiseNextMessageId(50), 101u);
    uint64_t id = 0;
    ASSERT_TRUE(queue->Enqueue(MakeMeasurement(1, 2), 0, &id));
    ASSERT_EQ(id, 101u);
    DataBody body;
    ASSERT_TRUE(queue->TakeNextUnsent(&body, SEND_WINDOW_SIZE));
    ASSERT_EQ(body.messageId, 7u);   // recovered messages stay in front
    delete queue;
    return true;
}

// ---------------------------------------------------------------------------------------------
// Integrity update at startup
// ---------------------------------------------------------------------------------------------

/** @brief Starts of the queue process used to measure the integrity update. */
#define M4_TIMED_STARTS 5

TEST(IntegrityUpdateM4TenThousandMessages)
{
    const uint32_t stored = 10000;
    const char* queue = "step5-m4";
    TestDataDir data;   // first: removed last, after the queue process has ended
    ASSERT_TRUE(data.IsReady());
    SocketInit sockets;
    FakeCopy copy;
    ASSERT_TRUE(copy.Preload(1, stored));
    ASSERT_TRUE(copy.Start());
    char stagingPath[MAX_PATH];
    ASSERT_TRUE(data.StagingPath(queue, stagingPath, MAX_PATH));

    // Timed starts: nothing is held back. Measured from the arrival of GET_MESSAGES at the fake Copy until
    // the staging file is complete, i.e. all 20 packets are processed (the process prints its own time too).
    LARGE_INTEGER frequency;
    ASSERT_TRUE(QueryPerformanceFrequency(&frequency) != FALSE);
    for (uint32_t run = 1; run <= M4_TIMED_STARTS; ++run)
    {
        QueueProcGuard queueProc;
        uint16_t port = 0;
        ASSERT_TRUE(StartQueueProc(queue, &queueProc, &port));
        // The staging file of the previous start has the same size, so wait for this start's answer first.
        ULONGLONG deadline = GetTickCount64() + DELIVERY_TIMEOUT_MS;
        while (copy.AnswerCount() < run || FileSize(stagingPath) != (int64_t)stored * DATA_BODY_SIZE)
        {
            ASSERT_TRUE(GetTickCount64() < deadline);
            YieldProcessor();
        }
        LARGE_INTEGER complete;
        ASSERT_TRUE(QueryPerformanceCounter(&complete) != FALSE);
        TcpConnection device;
        ASSERT_TRUE(ConnectDevice(&device, queue, port));
        LARGE_INTEGER accepted;
        ASSERT_TRUE(QueryPerformanceCounter(&accepted) != FALSE);
        double toMs = 1000.0 / (double)frequency.QuadPart;
        printf("  M4 start %u: 10000 records processed in %.1f ms, first device accepted after %.1f ms "
            "(includes %u ms settle time)\n", (unsigned int)run,
            (double)(complete.QuadPart - copy.LastGetMessagesCounter()) * toMs,
            (double)(accepted.QuadPart - copy.LastGetMessagesCounter()) * toMs, (unsigned int)INTEGRITY_SETTLE_MS);
        ASSERT_EQ(copy.PacketCount(), run * 20u);
        ASSERT_TRUE(StagingHoldsPreloaded(stagingPath, 1, stored));
    }

    // One more start, for the behavior: the answer is held, so the update is certainly running during the checks.
    copy.HoldResponses();
    QueueProcGuard queueProc;
    uint16_t port = 0;
    ASSERT_TRUE(StartQueueProc(queue, &queueProc, &port));
    ASSERT_TRUE(copy.WaitForGetMessages(M4_TIMED_STARTS + 1, DELIVERY_TIMEOUT_MS));
    ASSERT_EQ(FileSize(stagingPath), 0);   // truncated at the new start
    for (int i = 0; i < 10; ++i)
    {
        TcpConnection early;
        ASSERT_EQ((int)TryConnectDevice(&early, queue, port), (int)DEVICE_BUSY);
        Sleep(30);
    }
    ASSERT_TRUE(copy.ReleaseResponses(false));
    ASSERT_EQ(copy.PacketCount(), (M4_TIMED_STARTS + 1) * 20u);   // 20 packets per start, one of them last
    ASSERT_EQ(copy.AnswerCount(), M4_TIMED_STARTS + 1u);

    TcpConnection device;
    ASSERT_TRUE(ConnectDevice(&device, queue, port));
    ASSERT_TRUE(StagingHoldsPreloaded(stagingPath, 1, stored));
    ASSERT_TRUE(SendDeviceData(&device, 1, 0));
    ASSERT_TRUE(copy.WaitForFrames(1, DELIVERY_TIMEOUT_MS));
    ASSERT_EQ(copy.Frame(0).messageId, (uint64_t)stored + 1);   // max(10000, 0) + 1
    ASSERT_EQ(copy.DuplicateCount(), 0u);
    ASSERT_EQ(copy.GetMessagesCount(), M4_TIMED_STARTS + 1u);
    return true;
}

TEST(IntegrityUpdateEmptyCopyContinuesAfterLocalLog)
{
    const char* queue = "step5-empty";
    TestDataDir data;
    ASSERT_TRUE(data.IsReady());
    char logPath[MAX_PATH];
    char stagingPath[MAX_PATH];
    ASSERT_TRUE(data.LogPath(queue, logPath, MAX_PATH));
    ASSERT_TRUE(data.StagingPath(queue, stagingPath, MAX_PATH));
    ASSERT_TRUE(WriteLocalLog(logPath, 3, 3));
    const uint8_t garbage[5] = { 1, 2, 3, 4, 5 };
    ASSERT_TRUE(WriteWholeFile(stagingPath, garbage, sizeof(garbage)));   // left by an earlier run

    SocketInit sockets;
    FakeCopy copy;
    ASSERT_TRUE(copy.Start());
    QueueProcGuard queueProc;
    uint16_t port = 0;
    ASSERT_TRUE(StartQueueProc(queue, &queueProc, &port));
    TcpConnection device;
    ASSERT_TRUE(ConnectDevice(&device, queue, port));
    ASSERT_EQ(copy.PacketCount(), 1u);   // count 0, isLast 1
    ASSERT_EQ(FileSize(stagingPath), 0);
    ASSERT_TRUE(SendDeviceData(&device, 1, 0));
    ASSERT_TRUE(copy.WaitForFrames(1, DELIVERY_TIMEOUT_MS));
    ASSERT_EQ(copy.Frame(0).messageId, 4u);
    return true;
}

TEST(IntegrityUpdateNextIdUsesTheLargerMaximum)
{
    TestDataDir data;
    ASSERT_TRUE(data.IsReady());
    SocketInit sockets;
    char logPath[MAX_PATH];

    // maxIdLocal (20) > maxIdCopy (10): 18..20 are still pending and go first, then 21.
    {
        ASSERT_TRUE(data.LogPath("step5-local-larger", logPath, MAX_PATH));
        ASSERT_TRUE(WriteLocalLog(logPath, 20, 17));
        FakeCopy copy;
        ASSERT_TRUE(copy.Preload(1, 10));
        ASSERT_TRUE(copy.Start());
        QueueProcGuard queueProc;
        uint16_t port = 0;
        ASSERT_TRUE(StartQueueProc("step5-local-larger", &queueProc, &port));
        TcpConnection device;
        ASSERT_TRUE(ConnectDevice(&device, "step5-local-larger", port));
        ASSERT_TRUE(SendDeviceData(&device, 1, 0));
        ASSERT_TRUE(copy.WaitForFrames(4, DELIVERY_TIMEOUT_MS));
        for (uint32_t i = 0; i < 4; ++i)
        {
            ASSERT_EQ(copy.Frame(i).messageId, (uint64_t)18 + i);
        }
        ASSERT_TRUE(SameMeasurement(copy.Frame(3), MakeMeasurement(1, 0)));
    }

    // maxIdCopy (30) > maxIdLocal (5), e.g. the local log was lost or is older.
    {
        ASSERT_TRUE(data.LogPath("step5-copy-larger", logPath, MAX_PATH));
        ASSERT_TRUE(WriteLocalLog(logPath, 5, 5));
        FakeCopy copy;
        ASSERT_TRUE(copy.Preload(1, 30));
        ASSERT_TRUE(copy.Start());
        QueueProcGuard queueProc;
        uint16_t port = 0;
        ASSERT_TRUE(StartQueueProc("step5-copy-larger", &queueProc, &port));
        TcpConnection device;
        ASSERT_TRUE(ConnectDevice(&device, "step5-copy-larger", port));
        ASSERT_TRUE(SendDeviceData(&device, 1, 0));
        ASSERT_TRUE(copy.WaitForFrames(1, DELIVERY_TIMEOUT_MS));
        ASSERT_EQ(copy.Frame(0).messageId, 31u);
        ASSERT_EQ(copy.DuplicateCount(), 0u);
    }
    return true;
}

TEST(IntegrityUpdateRestartsAfterDroppedLink)
{
    const char* queue = "step5-dropped";
    TestDataDir data;
    ASSERT_TRUE(data.IsReady());
    char logPath[MAX_PATH];
    char stagingPath[MAX_PATH];
    ASSERT_TRUE(data.LogPath(queue, logPath, MAX_PATH));
    ASSERT_TRUE(data.StagingPath(queue, stagingPath, MAX_PATH));
    ASSERT_TRUE(WriteLocalLog(logPath, 1251, 1250));   // 1251 is pending: it must wait for the update too

    SocketInit sockets;
    FakeCopy copy;
    ASSERT_TRUE(copy.Preload(1, 1250));
    ASSERT_TRUE(copy.Start());
    copy.HoldResponses();
    copy.FailAtPacket(3, FAKE_RESPONSE_DROP);   // 1000 of 1250 records arrive, the last packet does not
    QueueProcGuard queueProc;
    uint16_t port = 0;
    ASSERT_TRUE(StartQueueProc(queue, &queueProc, &port));
    ASSERT_TRUE(copy.WaitForGetMessages(1, DELIVERY_TIMEOUT_MS));
    ASSERT_TRUE(!copy.ReleaseResponses(true));  // ends with the closed connection
    ASSERT_EQ(copy.PacketCount(), 2u);

    // The second session asks again from the beginning. Until it is answered: BUSY and no DATA at all.
    ASSERT_TRUE(copy.WaitForGetMessages(2, DELIVERY_TIMEOUT_MS));
    ASSERT_EQ(copy.SessionCount(), 2u);
    ASSERT_EQ(FileSize(stagingPath), 0);
    TcpConnection device;
    Sleep(300);
    ASSERT_EQ((int)TryConnectDevice(&device, queue, port), (int)DEVICE_BUSY);
    ASSERT_EQ(copy.FrameCount(), 0u);

    ASSERT_TRUE(copy.ReleaseResponses(false));
    ASSERT_TRUE(ConnectDevice(&device, queue, port));
    ASSERT_TRUE(StagingHoldsPreloaded(stagingPath, 1, 1250));
    ASSERT_TRUE(SendDeviceData(&device, 1, 0));
    ASSERT_TRUE(copy.WaitForFrames(2, DELIVERY_TIMEOUT_MS));
    ASSERT_EQ(copy.Frame(0).messageId, 1251u);
    ASSERT_EQ(copy.Frame(1).messageId, 1252u);

    // Exactly one synchronization per process start: a later reconnect does not repeat it, and devices
    // are still served meanwhile.
    copy.FailAtData(3, FAKE_COPY_ERROR);
    ASSERT_TRUE(SendDeviceData(&device, 1, 1));
    ASSERT_TRUE(copy.WaitForFrames(3, DELIVERY_TIMEOUT_MS));
    TcpConnection second;
    ASSERT_EQ((int)TryConnectDevice(&second, queue, port), (int)DEVICE_READY);
    ASSERT_TRUE(copy.WaitForSessions(3, DELIVERY_TIMEOUT_MS));
    ASSERT_TRUE(WaitForLogRecords(logPath, 1253, 1253, DELIVERY_TIMEOUT_MS));
    ASSERT_EQ(copy.GetMessagesCount(), 2u);
    ASSERT_EQ(copy.AnswerCount(), 1u);
    return true;
}

TEST(IntegrityUpdateInvalidResponseBreaksLink)
{
    const FakeResponseFault faults[] = { FAKE_RESPONSE_COUNT_TOO_BIG, FAKE_RESPONSE_WRONG_LENGTH,
        FAKE_RESPONSE_BAD_LAST_VALUE, FAKE_RESPONSE_LAST_TWICE };
    const uint32_t faultCount = sizeof(faults) / sizeof(faults[0]);
    const uint32_t stored = 600;   // two packets; the fault hits the second one
    TestDataDir data;
    ASSERT_TRUE(data.IsReady());
    SocketInit sockets;
    FakeCopy copy;
    ASSERT_TRUE(copy.Preload(1, stored));
    ASSERT_TRUE(copy.Start());

    for (uint32_t i = 0; i < faultCount; ++i)
    {
        char queue[32];
        ASSERT_TRUE(sprintf_s(queue, sizeof(queue), "step5-invalid-%u", (unsigned int)i) > 0);
        uint32_t sessions = copy.SessionCount();
        uint32_t requests = copy.GetMessagesCount();
        copy.HoldResponses();
        copy.FailAtPacket(2, faults[i]);
        QueueProcGuard queueProc;
        uint16_t port = 0;
        ASSERT_TRUE(StartQueueProc(queue, &queueProc, &port));
        ASSERT_TRUE(copy.WaitForGetMessages(requests + 1, DELIVERY_TIMEOUT_MS));
        ASSERT_TRUE(copy.ReleaseResponses(true));   // the fake keeps the session: the Original must close it

        // A second GET_MESSAGES on a new session proves both: link broken, queue not synchronized.
        ASSERT_TRUE(copy.WaitForGetMessages(requests + 2, DELIVERY_TIMEOUT_MS));
        ASSERT_EQ(copy.SessionCount(), sessions + 2);
        TcpConnection device;
        ASSERT_EQ((int)TryConnectDevice(&device, queue, port), (int)DEVICE_BUSY);

        ASSERT_TRUE(copy.ReleaseResponses(false));
        ASSERT_TRUE(ConnectDevice(&device, queue, port));
        ASSERT_TRUE(SendDeviceData(&device, 1, i));
        ASSERT_TRUE(copy.WaitForFrames(i + 1, DELIVERY_TIMEOUT_MS));
        ASSERT_EQ(copy.Frame(i).messageId, (uint64_t)stored + 1 + i);   // the fake keeps the earlier messages
    }
    return true;
}

TEST(IntegrityUpdateTimesOutWithoutResponse)
{
    const char* queue = "step5-silent";
    TestDataDir data;
    ASSERT_TRUE(data.IsReady());
    SocketInit sockets;
    FakeCopy copy;
    ASSERT_TRUE(copy.Start());
    copy.HoldResponses();   // the connection stays open, but no RESPONSE comes
    QueueProcGuard queueProc;
    uint16_t port = 0;
    ASSERT_TRUE(StartQueueProc(queue, &queueProc, &port));
    ASSERT_TRUE(copy.WaitForGetMessages(1, DELIVERY_TIMEOUT_MS));
    ULONGLONG start = GetTickCount64();
    ASSERT_TRUE(copy.WaitForGetMessages(2, RESPONSE_TIMEOUT_MS + DELIVERY_TIMEOUT_MS));
    ULONGLONG waited = GetTickCount64() - start;
    printf("  second GET_MESSAGES after %llu ms without RESPONSE\n", (unsigned long long)waited);
    ASSERT_TRUE(waited >= RESPONSE_TIMEOUT_MS - 500);
    ASSERT_TRUE(copy.ReleaseResponses(false));
    ASSERT_TRUE(DeviceCanStillSend(queue, port));
    ASSERT_TRUE(copy.WaitForFrames(1, DELIVERY_TIMEOUT_MS));
    ASSERT_EQ(copy.Frame(0).messageId, 1u);
    return true;
}

TEST(IntegrityUpdateHandlesAckBetweenResponses)
{
    const char* queue = "step5-ack-mix";
    TestDataDir data;
    ASSERT_TRUE(data.IsReady());
    char logPath[MAX_PATH];
    ASSERT_TRUE(data.LogPath(queue, logPath, MAX_PATH));
    ASSERT_TRUE(WriteLocalLog(logPath, 1501, 1500));   // 1501 is pending

    SocketInit sockets;
    FakeCopy copy;
    ASSERT_TRUE(copy.Preload(1, 1500));
    copy.SetPacketDelay(1000);
    ASSERT_TRUE(copy.Start());
    QueueProcGuard queueProc;
    uint16_t port = 0;
    ASSERT_TRUE(StartQueueProc(queue, &queueProc, &port));
    ASSERT_TRUE(copy.WaitForPackets(1, DELIVERY_TIMEOUT_MS));
    ASSERT_TRUE(copy.SendAckNow(1501));   // between packet 1 and 2 of 3
    ASSERT_TRUE(WaitForLogRecords(logPath, 1501, 1501, DELIVERY_TIMEOUT_MS));
    ASSERT_TRUE(copy.PacketCount() < 3);  // processed while the update was still running

    TcpConnection device;
    ASSERT_TRUE(ConnectDevice(&device, queue, port));
    ASSERT_EQ(copy.SessionCount(), 1u);
    ASSERT_TRUE(SendDeviceData(&device, 1, 0));
    ASSERT_TRUE(copy.WaitForFrames(1, DELIVERY_TIMEOUT_MS));
    ASSERT_EQ(copy.Frame(0).messageId, 1502u);   // 1501 was acknowledged, so it is not sent again
    return true;
}

// ---------------------------------------------------------------------------------------------
// Device handshake
// ---------------------------------------------------------------------------------------------

TEST(DeviceHandshakeRepliesAndRejects)
{
    const char* queue = "step5-handshake";
    TestDataDir data;
    ASSERT_TRUE(data.IsReady());
    SocketInit sockets;
    FakeCopy copy;
    ASSERT_TRUE(copy.Start());
    copy.HoldResponses();
    QueueProcGuard queueProc;
    uint16_t port = 0;
    ASSERT_TRUE(StartQueueProc(queue, &queueProc, &port));
    ASSERT_TRUE(copy.WaitForGetMessages(1, DELIVERY_TIMEOUT_MS));

    // During the update: BUSY and close, but a wrong name is an error, not BUSY.
    TcpConnection device;
    ASSERT_EQ((int)TryConnectDevice(&device, queue, port), (int)DEVICE_BUSY);
    ASSERT_EQ((int)TryConnectDevice(&device, "step5-other", port), (int)DEVICE_REJECTED);
    ASSERT_TRUE(copy.ReleaseResponses(false));
    ASSERT_TRUE(ConnectDevice(&device, queue, port));   // CONNECT_REPLY with the process's own port
    ASSERT_EQ((int)TryConnectDevice(&device, "step5-other", port), (int)DEVICE_REJECTED);

    // DEVICE_DATA or GET_MESSAGES before the handshake: ERR_BAD_FRAME, closed, nothing stored.
    uint16_t error = 0;
    FrameHeader header;
    ASSERT_TRUE(device.Connect("127.0.0.1", port));
    ASSERT_TRUE(SendDeviceData(&device, 1, 0));
    ASSERT_TRUE(ReadDeviceError(&device, &error));
    ASSERT_EQ(error, (uint16_t)ERR_BAD_FRAME);
    ASSERT_TRUE(!ReadFrame(&device, &header, NULL, 0));
    ASSERT_TRUE(device.Connect("127.0.0.1", port));
    ASSERT_TRUE(SendGetMessages(&device));
    ASSERT_TRUE(ReadDeviceError(&device, &error));
    ASSERT_EQ(error, (uint16_t)ERR_BAD_FRAME);

    // CONNECT with a short body.
    uint8_t shortName[8] = { 's', 't', 'e', 'p', '5', 0, 0, 0 };
    ASSERT_TRUE(device.Connect("127.0.0.1", port));
    ASSERT_TRUE(WriteFrame(&device, (uint8_t)MessageType::CONNECT, shortName, sizeof(shortName)));
    ASSERT_TRUE(ReadDeviceError(&device, &error));
    ASSERT_EQ(error, (uint16_t)ERR_BAD_FRAME);

    // A second CONNECT on a connection that is already served.
    uint8_t name[CONNECT_BODY_SIZE];
    memset(name, 0, sizeof(name));
    memcpy(name, queue, strlen(queue));
    ASSERT_TRUE(ConnectDevice(&device, queue, port));
    ASSERT_TRUE(WriteFrame(&device, (uint8_t)MessageType::CONNECT, name, sizeof(name)));
    ASSERT_TRUE(ReadDeviceError(&device, &error));
    ASSERT_EQ(error, (uint16_t)ERR_BAD_FRAME);

    Sleep(200);
    ASSERT_EQ(copy.FrameCount(), 0u);
    char logPath[MAX_PATH];
    ASSERT_TRUE(data.LogPath(queue, logPath, MAX_PATH));
    ASSERT_EQ(FileSize(logPath), 0);
    return true;
}

#define STEP5_THREAD_DEVICES 5

TEST(OriginalQueueProcThreadCountDuringAndAfterUpdate)
{
    const char* queue = "step5-threads";
    TestDataDir data;
    ASSERT_TRUE(data.IsReady());
    SocketInit sockets;
    FakeCopy copy;
    ASSERT_TRUE(copy.Preload(1, 1250));
    ASSERT_TRUE(copy.Start());
    copy.HoldResponses();
    QueueProcGuard queueProc;
    uint16_t port = 0;
    ASSERT_TRUE(StartQueueProc(queue, &queueProc, &port));
    ASSERT_TRUE(copy.WaitForGetMessages(1, DELIVERY_TIMEOUT_MS));
    ASSERT_EQ(WaitForOwnThreadCount(queueProc.processId, 3, 2000), 3u);

    // Connected devices that have not sent CONNECT yet: one worker each, also during the update.
    const uint32_t expected = STEP5_THREAD_DEVICES + 3;
    {
        TcpConnection waiting[STEP5_THREAD_DEVICES];
        for (uint32_t i = 0; i < STEP5_THREAD_DEVICES; ++i)
        {
            ASSERT_TRUE(waiting[i].Connect("127.0.0.1", port));
        }
        ASSERT_EQ(WaitForOwnThreadCount(queueProc.processId, expected, 2000), expected);
    }
    ASSERT_TRUE(copy.ReleaseResponses(false));

    TcpConnection devices[STEP5_THREAD_DEVICES];
    for (uint32_t i = 0; i < STEP5_THREAD_DEVICES; ++i)
    {
        ASSERT_TRUE(ConnectDevice(&devices[i], queue, port));
    }
    ASSERT_EQ(WaitForOwnThreadCount(queueProc.processId, expected, 5000), expected);

    // And while a GET_MESSAGES relay is running.
    copy.HoldResponses();
    ASSERT_TRUE(SendGetMessages(&devices[0]));
    ASSERT_TRUE(copy.WaitForGetMessages(2, DELIVERY_TIMEOUT_MS));
    ASSERT_EQ(WaitForOwnThreadCount(queueProc.processId, expected, 2000), expected);
    ASSERT_TRUE(copy.ReleaseResponses(false));
    uint32_t packets = 0;
    ASSERT_TRUE(ReadPreloadedAnswer(&devices[0], 1250, &packets));
    ASSERT_EQ(packets, 3u);
    return true;
}

// ---------------------------------------------------------------------------------------------
// GET_MESSAGES relay with raw devices
// ---------------------------------------------------------------------------------------------

TEST(GetMessagesRelayServesOneRequestAtATime)
{
    const char* queue = "step5-relay-turns";
    TestDataDir data;
    ASSERT_TRUE(data.IsReady());
    SocketInit sockets;
    FakeCopy copy;
    ASSERT_TRUE(copy.Preload(1, 1250));
    ASSERT_TRUE(copy.Start());
    QueueProcGuard queueProc;
    uint16_t port = 0;
    ASSERT_TRUE(StartQueueProc(queue, &queueProc, &port));
    TcpConnection devices[3];
    for (int i = 0; i < 3; ++i)
    {
        ASSERT_TRUE(ConnectDevice(&devices[i], queue, port));
    }

    // Three requests at once, but only one GET_MESSAGES is on the Copy link (plus the one at startup).
    copy.HoldResponses();
    for (int i = 0; i < 3; ++i)
    {
        ASSERT_TRUE(SendGetMessages(&devices[i]));
    }
    ASSERT_TRUE(copy.WaitForGetMessages(2, DELIVERY_TIMEOUT_MS));
    Sleep(300);
    ASSERT_EQ(copy.GetMessagesCount(), 2u);
    ASSERT_TRUE(copy.ReleaseResponses(false));
    for (int i = 0; i < 3; ++i)
    {
        uint32_t packets = 0;
        ASSERT_TRUE(ReadPreloadedAnswer(&devices[i], 1250, &packets));
        ASSERT_EQ(packets, 3u);
    }
    ASSERT_EQ(copy.GetMessagesCount(), 4u);

    // A device that leaves in the middle: the rest of its answer is discarded, the next one is complete.
    copy.SetPacketDelay(200);
    uint32_t before = copy.PacketCount();
    ASSERT_TRUE(SendGetMessages(&devices[0]));
    ASSERT_TRUE(copy.WaitForPackets(before + 1, DELIVERY_TIMEOUT_MS));
    devices[0].Close();
    uint32_t packets = 0;
    ASSERT_TRUE(SendGetMessages(&devices[1]));
    ASSERT_TRUE(ReadPreloadedAnswer(&devices[1], 1250, &packets));
    ASSERT_EQ(packets, 3u);
    ASSERT_EQ(copy.SessionCount(), 1u);
    return true;
}

TEST(GetMessagesRelayDoesNotDisturbReplication)
{
    const char* queue = "step5-relay-acks";
    TestDataDir data;
    ASSERT_TRUE(data.IsReady());
    char logPath[MAX_PATH];
    ASSERT_TRUE(data.LogPath(queue, logPath, MAX_PATH));
    SocketInit sockets;
    FakeCopy copy;
    ASSERT_TRUE(copy.Preload(1, 5000));   // 10 packets
    ASSERT_TRUE(copy.Start());
    QueueProcGuard queueProc;
    uint16_t port = 0;
    ASSERT_TRUE(StartQueueProc(queue, &queueProc, &port));
    TcpConnection reader;
    TcpConnection writer;
    ASSERT_TRUE(ConnectDevice(&reader, queue, port));
    ASSERT_TRUE(ConnectDevice(&writer, queue, port));

    // A transfer longer than ACK_TIMEOUT_MS. The fake does not read DATA meanwhile, so DATA sent during it
    // gets its ACK only afterwards: the ACK timeout must not break the link.
    copy.SetPacketDelay((ACK_TIMEOUT_MS + 1500) / 9);
    ULONGLONG start = GetTickCount64();
    ASSERT_TRUE(SendGetMessages(&reader));
    ASSERT_TRUE(copy.WaitForGetMessages(2, DELIVERY_TIMEOUT_MS));
    for (uint32_t i = 0; i < 10; ++i)
    {
        ASSERT_TRUE(SendDeviceData(&writer, 2, i));
    }
    uint32_t packets = 0;
    ASSERT_TRUE(ReadPreloadedAnswer(&reader, 5000, &packets));
    ASSERT_EQ(packets, 10u);
    ASSERT_TRUE(GetTickCount64() - start > ACK_TIMEOUT_MS);
    ASSERT_TRUE(WaitForLogRecords(logPath, 10, 10, DELIVERY_TIMEOUT_MS));
    ASSERT_EQ(copy.SessionCount(), 1u);
    ASSERT_EQ(copy.DuplicateCount(), 0u);

    // ACKs between RESPONSE packets are processed while the transfer is running.
    copy.HoldAcks();
    for (uint32_t i = 10; i < 15; ++i)
    {
        ASSERT_TRUE(SendDeviceData(&writer, 2, i));
    }
    ASSERT_TRUE(copy.WaitForFrames(15, DELIVERY_TIMEOUT_MS));
    copy.SetPacketDelay(150);
    uint32_t answers = copy.AnswerCount();
    uint32_t sent = copy.PacketCount();
    ASSERT_TRUE(SendGetMessages(&reader));
    ASSERT_TRUE(copy.WaitForPackets(sent + 1, DELIVERY_TIMEOUT_MS));
    ASSERT_TRUE(copy.ReleaseAcks(false));
    ASSERT_TRUE(WaitForLogRecords(logPath, 15, 15, DELIVERY_TIMEOUT_MS));
    ASSERT_EQ(copy.AnswerCount(), answers);   // the transfer had not ended yet
    ASSERT_EQ(copy.SessionCount(), 1u);
    return true;
}

TEST(GetMessagesRelayDropsDeviceThatDoesNotRead)
{
    const char* queue = "step5-relay-slow";
    TestDataDir data;
    ASSERT_TRUE(data.IsReady());
    char logPath[MAX_PATH];
    ASSERT_TRUE(data.LogPath(queue, logPath, MAX_PATH));
    SocketInit sockets;
    FakeCopy copy;
    ASSERT_TRUE(copy.Preload(1, FAKE_COPY_MAX_ID - 100));   // more than the socket buffers can hold
    ASSERT_TRUE(copy.Start());
    QueueProcGuard queueProc;
    uint16_t port = 0;
    ASSERT_TRUE(StartQueueProc(queue, &queueProc, &port));
    TcpConnection stuck;
    TcpConnection other;
    ASSERT_TRUE(ConnectDevice(&stuck, queue, port));
    ASSERT_TRUE(ConnectDevice(&other, queue, port));

    // Several requests without reading one byte: the answers must fill the buffers.
    ULONGLONG start = GetTickCount64();
    const uint32_t requests = 20;
    for (uint32_t i = 0; i < requests; ++i)
    {
        ASSERT_TRUE(SendGetMessages(&stuck));
    }
    // The stuck device's worker stays blocked, so at some point its requests stop reaching the Copy.
    uint32_t seen = 0;
    for (uint32_t current = copy.GetMessagesCount(); ; current = copy.GetMessagesCount())
    {
        ASSERT_TRUE(GetTickCount64() - start < 60000);
        if (current == seen && current == copy.AnswerCount())
        {
            break;
        }
        seen = current;
        Sleep(RELAY_DEVICE_TIMEOUT_MS + 1000);
    }
    printf("  the device blocked its worker in request %u of %u\n", (unsigned int)(seen - 1), (unsigned int)requests);
    ASSERT_TRUE(seen > 1 && seen < 1 + requests);

    // Replication and other requests go on, on the same Copy connection.
    for (uint32_t i = 0; i < 10; ++i)
    {
        ASSERT_TRUE(SendDeviceData(&other, 3, i));
    }
    ASSERT_TRUE(WaitForLogRecords(logPath, 10, 10, DELIVERY_TIMEOUT_MS));
    ASSERT_TRUE(SendGetMessages(&other));
    ASSERT_TRUE(copy.WaitForGetMessages(seen + 1, DELIVERY_TIMEOUT_MS));
    ASSERT_EQ(copy.SessionCount(), 1u);
    return true;
}

TEST(GetMessagesRelayReportsUnavailableCopy)
{
    const char* queue = "step5-relay-down";
    TestDataDir data;
    ASSERT_TRUE(data.IsReady());
    SocketInit sockets;
    FakeCopy copy;
    ASSERT_TRUE(copy.Preload(1, 1250));
    ASSERT_TRUE(copy.Start());
    QueueProcGuard queueProc;
    uint16_t port = 0;
    ASSERT_TRUE(StartQueueProc(queue, &queueProc, &port));
    TcpConnection device;
    TcpConnection waiting;
    ASSERT_TRUE(ConnectDevice(&device, queue, port));
    ASSERT_TRUE(ConnectDevice(&waiting, queue, port));

    // The Copy accepts GET_MESSAGES but never answers: after RESPONSE_TIMEOUT_MS the link counts as broken.
    // The active request and the one waiting for its turn both fail.
    copy.HoldResponses();
    ASSERT_TRUE(SendGetMessages(&device));
    ASSERT_TRUE(copy.WaitForGetMessages(2, DELIVERY_TIMEOUT_MS));
    ULONGLONG start = GetTickCount64();
    ASSERT_TRUE(SendGetMessages(&waiting));
    uint16_t error = 0;
    ASSERT_TRUE(ReadDeviceError(&device, &error));
    ASSERT_EQ(error, (uint16_t)ERR_PEER_UNAVAILABLE);
    ASSERT_TRUE(GetTickCount64() - start >= RESPONSE_TIMEOUT_MS - 500);
    ASSERT_TRUE(ReadDeviceError(&waiting, &error));
    ASSERT_EQ(error, (uint16_t)ERR_PEER_UNAVAILABLE);

    // Not paired (the sender waits 500 ms before it pairs again): the error comes at once.
    ASSERT_TRUE(SendGetMessages(&device));
    ASSERT_TRUE(ReadDeviceError(&device, &error));
    ASSERT_EQ(error, (uint16_t)ERR_PEER_UNAVAILABLE);

    // The connection stays usable: after pairing again the same device gets a complete answer.
    ASSERT_TRUE(!copy.ReleaseResponses(false));   // the old session is gone, nothing is held
    ASSERT_TRUE(copy.WaitForSessions(2, DELIVERY_TIMEOUT_MS));
    Sleep(200);
    uint32_t packets = 0;
    ASSERT_TRUE(SendGetMessages(&device));
    ASSERT_TRUE(ReadPreloadedAnswer(&device, 1250, &packets));
    return true;
}

// ---------------------------------------------------------------------------------------------
// ClientLib through the real OriginalMaster.exe
// ---------------------------------------------------------------------------------------------

/** @brief Input and result of a Connect call on its own thread. */
struct ConnectCall
{
    const char* queueName;
    volatile LONG done;
    bool ok;
};

static DWORD WINAPI ConnectCallThread(LPVOID parameter)
{
    ConnectCall* call = static_cast<ConnectCall*>(parameter);
    call->ok = Connect(call->queueName);
    InterlockedExchange(&call->done, 1);
    return 0;
}

TEST(ClientLibConnectRetriesWhileBusy)
{
    TestDataDir data;
    ASSERT_TRUE(data.IsReady());
    SocketInit sockets;
    FakeCopy copy;
    ASSERT_TRUE(copy.Preload(1, 700));
    ASSERT_TRUE(copy.Start());
    copy.HoldResponses();
    HANDLE job = StartMasterInJob(NULL);
    ASSERT_TRUE(job != NULL);
    JobGuard guard(job);
    ASSERT_TRUE(WaitForMaster());

    ConnectCall call = { "step5-busy-retry", 0, false };
    Thread thread;
    ASSERT_TRUE(thread.Start(ConnectCallThread, &call));
    bool asked = copy.WaitForGetMessages(1, DELIVERY_TIMEOUT_MS);
    Sleep(1000);   // several BUSY replies
    LONG doneWhileBusy = InterlockedCompareExchange(&call.done, 0, 0);
    bool released = copy.ReleaseResponses(false);
    (void)thread.Join();   // before any ASSERT can leave this function: the thread uses call
    ASSERT_TRUE(asked);
    ASSERT_EQ(doneWhileBusy, 0);
    ASSERT_TRUE(released);
    ASSERT_TRUE(call.ok);

    DataBody measurement = MakeMeasurement(5, 1);
    ASSERT_TRUE(SendMessage(&measurement, (int)sizeof(measurement)));
    ASSERT_TRUE(copy.WaitForFrames(1, DELIVERY_TIMEOUT_MS));
    ASSERT_EQ(copy.Frame(0).messageId, 701u);
    ASSERT_EQ(JobProcessCount(job), 2u);   // every retry reached the same queue process
    return true;
}

TEST(ClientLibConnectGivesUpWhenCopyNeverAppears)
{
    TestDataDir data;
    ASSERT_TRUE(data.IsReady());
    SocketInit sockets;
    HANDLE job = StartMasterInJob(NULL);   // no FakeCopy: the queue stays BUSY
    ASSERT_TRUE(job != NULL);
    JobGuard guard(job);
    ASSERT_TRUE(WaitForMaster());

    ULONGLONG start = GetTickCount64();
    ASSERT_TRUE(!Connect("step5-no-copy"));
    ULONGLONG waited = GetTickCount64() - start;
    printf("  Connect gave up after %llu ms\n", (unsigned long long)waited);
    ASSERT_TRUE(waited >= CONNECT_BUSY_TIMEOUT_MS - 1000);
    ASSERT_TRUE(waited <= CONNECT_BUSY_TIMEOUT_MS + 2000);

    DataBody measurement = MakeMeasurement(5, 1);
    ASSERT_TRUE(!SendMessage(&measurement, (int)sizeof(measurement)));   // no connection is left open
    return true;
}

TEST(ClientLibGetMessagesReturnsStoredMessages)
{
    TestDataDir data;
    ASSERT_TRUE(data.IsReady());
    SocketInit sockets;
    FakeCopy copy;
    ASSERT_TRUE(copy.Preload(1, 1250));
    ASSERT_TRUE(copy.Start());
    HANDLE job = StartMasterInJob(NULL);
    ASSERT_TRUE(job != NULL);
    JobGuard guard(job);
    ASSERT_TRUE(WaitForMaster());

    void* messages = &copy;   // must be overwritten, also on an error
    int count = -1;
    ASSERT_TRUE(!Connect("bad name"));
    ASSERT_TRUE(!GetMessages(NULL, &count));
    ASSERT_TRUE(!GetMessages(&messages, NULL));
    ASSERT_TRUE(Connect("step5-get"));
    uint32_t packetsBefore = copy.PacketCount();

    // Heap blocks before and after: the array is one block, and FreeMessages returns it.
    _CrtMemState before;
    _CrtMemState during;
    _CrtMemState after;
    _CrtMemCheckpoint(&before);
    bool ok = GetMessages(&messages, &count);
    _CrtMemCheckpoint(&during);
    ASSERT_TRUE(ok);
    ASSERT_EQ(copy.PacketCount() - packetsBefore, 3u);
    ASSERT_EQ(count, 1250);
    ASSERT_TRUE(messages != NULL);
    const DataBody* bodies = static_cast<const DataBody*>(messages);
    for (int i = 0; i < count; ++i)
    {
        DataBody expected = FakeCopy::PreloadedMessage((uint64_t)i + 1);
        ASSERT_EQ(bodies[i].messageId, expected.messageId);
        ASSERT_TRUE(SameMeasurement(bodies[i], expected));
    }
    FreeMessages(messages);
    _CrtMemCheckpoint(&after);
    ASSERT_EQ(during.lCounts[_NORMAL_BLOCK], before.lCounts[_NORMAL_BLOCK] + 1);   // also: the check works
    ASSERT_EQ(after.lCounts[_NORMAL_BLOCK], before.lCounts[_NORMAL_BLOCK]);
    ASSERT_EQ(after.lSizes[_NORMAL_BLOCK], before.lSizes[_NORMAL_BLOCK]);

    // The connection is still good for new messages, and they are in the next answer.
    for (uint32_t i = 0; i < 5; ++i)
    {
        DataBody measurement = MakeMeasurement(6, i);
        ASSERT_TRUE(SendMessage(&measurement, (int)sizeof(measurement)));
    }
    ASSERT_TRUE(copy.WaitForUnique(5, DELIVERY_TIMEOUT_MS));
    ASSERT_TRUE(GetMessages(&messages, &count));
    ASSERT_EQ(count, 1255);
    bodies = static_cast<const DataBody*>(messages);
    ASSERT_EQ(bodies[1254].messageId, 1255u);
    ASSERT_TRUE(SameMeasurement(bodies[1254], MakeMeasurement(6, 4)));
    FreeMessages(messages);
    return true;
}

TEST(ClientLibGetMessagesEmptyCopyAndUnreachableCopy)
{
    TestDataDir data;
    ASSERT_TRUE(data.IsReady());
    SocketInit sockets;
    FakeCopy* copy = new FakeCopy();   // replaced below by a second Copy; the guard deletes the current one
    struct CopyGuard
    {
        FakeCopy*& copy;
        ~CopyGuard() { delete copy; }
    } copyGuard = { copy };
    ASSERT_TRUE(copy->Start());
    HANDLE job = StartMasterInJob(NULL);
    ASSERT_TRUE(job != NULL);
    JobGuard guard(job);
    ASSERT_TRUE(WaitForMaster());
    ASSERT_TRUE(Connect("step5-get-empty"));

    void* messages = &data;
    int count = -1;
    ASSERT_TRUE(GetMessages(&messages, &count));   // empty Copy: success without an array
    ASSERT_TRUE(messages == NULL);
    ASSERT_EQ(count, 0);
    FreeMessages(messages);

    // The Copy goes away: false with the empty output.
    copy->Stop();
    messages = &data;
    count = -1;
    ASSERT_TRUE(!GetMessages(&messages, &count));
    ASSERT_TRUE(messages == NULL);
    ASSERT_EQ(count, 0);

    // It comes back with 1250 messages; the link breaks in the middle of the first transfer.
    delete copy;
    copy = new FakeCopy();
    ASSERT_TRUE(copy->Preload(1, 1250));
    copy->FailAtPacket(2, FAKE_RESPONSE_DROP);
    ASSERT_TRUE(copy->Start());
    ASSERT_TRUE(copy->WaitForSessions(1, DELIVERY_TIMEOUT_MS));
    ULONGLONG deadline = GetTickCount64() + DELIVERY_TIMEOUT_MS;
    uint32_t failures = 0;
    for (;;)
    {
        messages = &data;
        count = -1;
        if (GetMessages(&messages, &count))   // always on the connection opened above
        {
            break;
        }
        ++failures;
        ASSERT_TRUE(messages == NULL);        // never a part of the messages
        ASSERT_EQ(count, 0);
        ASSERT_TRUE(GetTickCount64() < deadline);
        Sleep(50);
    }
    ASSERT_TRUE(failures >= 1);
    ASSERT_EQ(count, 1250);
    FreeMessages(messages);
    ASSERT_EQ(copy->PacketCount(), 1u + 3u);   // one packet before the break, then a complete answer
    ASSERT_EQ(copy->SessionCount(), 2u);
    return true;
}
