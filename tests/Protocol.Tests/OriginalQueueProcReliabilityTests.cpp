#include "../TestFramework.h"
#include "Common/Constants.h"
#include "Common/LogFormat.h"
#include "Common/Protocol.h"
#include "Common/Sync.h"
#include "Net/SocketInit.h"
#include "Net/TcpConnection.h"
#include "../../src/apps/OriginalQueueProc/PendingQueue.h"
#include "../../src/apps/OriginalQueueProc/SenderThread.h"
#include "FakeCopy.h"
#include "QueueProcTestHelpers.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

// Step 4 tests: send window of 64, reconnect and resend, LocalLog recovery after a restart, thread count,
// and the M3 scenario. They run the real OriginalQueueProc.exe against FakeCopy (FakeCopy.h), each with a
// fresh log folder (TestDataDir). Ports 5000 and 6000 must be free.

// ---------------------------------------------------------------------------------------------
// PendingQueue window bookkeeping
// ---------------------------------------------------------------------------------------------

TEST(PendingQueueWindowTracksUnsentAndInFlight)
{
    PendingQueue* queue = new PendingQueue();
    for (uint32_t i = 0; i < 100; ++i)
    {
        ASSERT_TRUE(queue->Enqueue(MakeMeasurement(1, i), 0, NULL));
    }

    // Exactly 64 can be in flight, taken in ID order.
    DataBody body;
    for (uint64_t expected = 1; expected <= SEND_WINDOW_SIZE; ++expected)
    {
        ASSERT_TRUE(queue->TakeNextUnsent(&body, SEND_WINDOW_SIZE));
        ASSERT_EQ(body.messageId, expected);
    }
    ASSERT_TRUE(!queue->TakeNextUnsent(&body, SEND_WINDOW_SIZE));   // window full
    ASSERT_EQ(queue->InFlightCount(), (uint32_t)SEND_WINDOW_SIZE);
    ASSERT_EQ(queue->Size(), 100u);

    uint64_t oldest = 0;
    ULONGLONG sentTick = 0;
    ASSERT_TRUE(queue->OldestInFlight(&oldest, &sentTick));
    ASSERT_EQ(oldest, 1u);
    ASSERT_TRUE(sentTick != 0 && sentTick <= GetTickCount64());

    // An ACK out of order frees one slot; the next message to send is 65.
    ASSERT_TRUE(queue->Remove(40));
    ASSERT_EQ(queue->InFlightCount(), (uint32_t)SEND_WINDOW_SIZE - 1);
    ASSERT_TRUE(queue->TakeNextUnsent(&body, SEND_WINDOW_SIZE));
    ASSERT_EQ(body.messageId, 65u);
    ASSERT_TRUE(!queue->TakeNextUnsent(&body, SEND_WINDOW_SIZE));

    // ACKs in reverse order for 64..2: the oldest stays 1 until it is acknowledged itself.
    for (uint64_t id = 64; id >= 2; --id)
    {
        if (id != 40)
        {
            ASSERT_TRUE(queue->Remove(id));
        }
    }
    ASSERT_TRUE(queue->OldestInFlight(&oldest, NULL));
    ASSERT_EQ(oldest, 1u);
    ASSERT_EQ(queue->InFlightCount(), 2u);   // 1 and 65
    ASSERT_TRUE(queue->Remove(1));
    ASSERT_TRUE(queue->OldestInFlight(&oldest, NULL));
    ASSERT_EQ(oldest, 65u);

    // An ACK for a message that was never sent (e.g. from a misbehaving peer) removes it too;
    // the sender then skips it.
    ASSERT_TRUE(queue->Remove(66));
    ASSERT_TRUE(queue->TakeNextUnsent(&body, SEND_WINDOW_SIZE));
    ASSERT_EQ(body.messageId, 67u);
    ASSERT_TRUE(!queue->Remove(66));
    ASSERT_EQ(queue->Size(), 100u - 65u);
    delete queue;
    return true;
}

TEST(PendingQueueResetInFlightResendsInIdOrder)
{
    PendingQueue* queue = new PendingQueue();
    for (uint32_t i = 0; i < 10; ++i)
    {
        ASSERT_TRUE(queue->Enqueue(MakeMeasurement(2, i), 0, NULL));
    }
    DataBody body;
    for (int i = 0; i < 6; ++i)
    {
        ASSERT_TRUE(queue->TakeNextUnsent(&body, SEND_WINDOW_SIZE));   // 1..6 in flight
    }
    ASSERT_TRUE(queue->Remove(3));
    ASSERT_TRUE(queue->Remove(5));

    // The connection broke: 1, 2, 4, 6 must be sent again, before 7.
    ASSERT_EQ(queue->ResetInFlight(), 4u);
    ASSERT_EQ(queue->InFlightCount(), 0u);
    ASSERT_TRUE(!queue->OldestInFlight(NULL, NULL));
    const uint64_t expected[] = { 1, 2, 4, 6, 7, 8, 9, 10 };
    for (uint32_t i = 0; i < sizeof(expected) / sizeof(expected[0]); ++i)
    {
        ASSERT_TRUE(queue->TakeNextUnsent(&body, SEND_WINDOW_SIZE));
        ASSERT_EQ(body.messageId, expected[i]);
        ASSERT_EQ(body.deviceNumber, 2u);   // the full body is resent
    }
    ASSERT_TRUE(!queue->TakeNextUnsent(&body, SEND_WINDOW_SIZE));

    // A late ACK for a resent message removes it once; the second one is ignored.
    ASSERT_TRUE(queue->Remove(2));
    ASSERT_TRUE(!queue->Remove(2));
    ASSERT_EQ(queue->Size(), 7u);
    ASSERT_EQ(queue->InFlightCount(), 7u);

    // Reset with holes in front of the cursor, after the head has moved.
    ASSERT_TRUE(queue->Remove(1));
    ASSERT_TRUE(queue->Remove(6));
    ASSERT_EQ(queue->ResetInFlight(), 5u);   // 4, 7, 8, 9, 10
    ASSERT_TRUE(queue->TakeNextUnsent(&body, 1));
    ASSERT_EQ(body.messageId, 4u);
    ASSERT_TRUE(!queue->TakeNextUnsent(&body, 1));   // a window of 1 is respected as well
    delete queue;
    return true;
}

TEST(PendingQueueRestoreKeepsRecoveredIds)
{
    DataBody recovered[3];
    const uint64_t ids[3] = { 3, 7, 9 };
    for (uint32_t i = 0; i < 3; ++i)
    {
        recovered[i] = MakeMeasurement(5, i);
        recovered[i].messageId = ids[i];
    }

    PendingQueue* queue = new PendingQueue();
    ASSERT_TRUE(!queue->Restore(recovered, 3, 9));        // next ID must be above the last one
    DataBody unordered[2] = { recovered[1], recovered[0] };
    ASSERT_TRUE(!queue->Restore(unordered, 2, 10));       // IDs must increase
    ASSERT_TRUE(!queue->Restore(NULL, 1, 10));
    ASSERT_TRUE(!queue->Restore(recovered, PENDING_QUEUE_CAPACITY + 1, 10));
    ASSERT_TRUE(queue->Restore(recovered, 3, 12));
    ASSERT_TRUE(!queue->Restore(recovered, 3, 12));       // only once, on a fresh queue

    ASSERT_EQ(queue->Size(), 3u);
    ASSERT_EQ(queue->NextMessageId(), 12u);
    uint64_t id = 0;
    ASSERT_TRUE(queue->Enqueue(MakeMeasurement(5, 9), 0, &id));
    ASSERT_EQ(id, 12u);   // new messages continue after the recovered maximum

    // The recovered messages are sent first, with their old IDs; lookups work across the gaps.
    DataBody body;
    ASSERT_TRUE(queue->TakeNextUnsent(&body, SEND_WINDOW_SIZE));
    ASSERT_EQ(body.messageId, 3u);
    ASSERT_TRUE(SameMeasurement(body, recovered[0]));
    ASSERT_TRUE(queue->Contains(7));
    ASSERT_TRUE(!queue->Contains(8));
    ASSERT_TRUE(queue->Remove(7));
    ASSERT_TRUE(queue->TakeNextUnsent(&body, SEND_WINDOW_SIZE));
    ASSERT_EQ(body.messageId, 9u);
    ASSERT_TRUE(queue->TakeNextUnsent(&body, SEND_WINDOW_SIZE));
    ASSERT_EQ(body.messageId, 12u);

    PendingQueue* used = new PendingQueue();
    ASSERT_TRUE(used->Enqueue(MakeMeasurement(5, 0), 0, NULL));
    ASSERT_TRUE(!used->Restore(recovered, 3, 12));        // not on a queue that was already used
    delete used;
    delete queue;
    return true;
}

// ---------------------------------------------------------------------------------------------
// Helpers
// ---------------------------------------------------------------------------------------------

/** @brief Send count measurements with sequences first..first+count-1 from one device connection. */
static bool SendMany(TcpConnection* device, uint32_t deviceNumber, uint32_t first, uint32_t count)
{
    for (uint32_t i = 0; i < count; ++i)
    {
        if (!SendDeviceData(device, deviceNumber, first + i))
        {
            return false;
        }
    }
    return true;
}

/** @brief Check that the fake stored exactly IDs 1..count and nothing else. */
static bool StoredExactlyOneToCount(FakeCopy* copy, uint32_t count)
{
    if (copy->UniqueCount() != count || copy->InvalidCount() != 0)
    {
        printf("  stored %u distinct messages (expected %u), %u invalid\n", (unsigned int)copy->UniqueCount(),
            (unsigned int)count, (unsigned int)copy->InvalidCount());
        return false;
    }
    for (uint64_t id = 1; id <= count; ++id)
    {
        if (!copy->Stored(id, NULL))
        {
            printf("  messageId %llu is missing\n", (unsigned long long)id);
            return false;
        }
    }
    return true;
}

/** @brief Check that the frames of one session have strictly increasing IDs; returns the first ID. */
static bool SessionFramesIncrease(FakeCopy* copy, uint32_t session, uint32_t endFrame, uint64_t* firstId)
{
    uint32_t start = copy->SessionFirstFrame(session);
    if (start >= endFrame)
    {
        return false;
    }
    *firstId = copy->Frame(start).messageId;
    for (uint32_t i = start + 1; i < endFrame; ++i)
    {
        if (copy->Frame(i).messageId <= copy->Frame(i - 1).messageId)
        {
            printf("  session %u: DATA %llu after %llu\n", (unsigned int)session,
                (unsigned long long)copy->Frame(i).messageId, (unsigned long long)copy->Frame(i - 1).messageId);
            return false;
        }
    }
    return true;
}

// ---------------------------------------------------------------------------------------------
// Send window
// ---------------------------------------------------------------------------------------------

TEST(OriginalQueueProcSendWindowIsSixtyFour)
{
    TestDataDir data;   // first: removed last, after the queue process has ended
    ASSERT_TRUE(data.IsReady());
    SocketInit sockets;
    FakeCopy fake;   // its tables are on the heap; destroyed after the queue process guards below
    FakeCopy* copy = &fake;
    ASSERT_TRUE(copy->Start());
    copy->HoldAcks();
    QueueProcGuard queueProc;
    uint16_t port = 0;
    ASSERT_TRUE(StartQueueProc("step4-window", &queueProc, &port));

    TcpConnection device;
    ASSERT_TRUE(ConnectDevice(&device, "step4-window", port));
    ASSERT_TRUE(SendMany(&device, 11, 0, 100));

    // Without any ACK exactly 64 DATA frames arrive (1..64), and no 65th.
    ASSERT_TRUE(copy->WaitForFrames(SEND_WINDOW_SIZE, DELIVERY_TIMEOUT_MS));
    char logPath[MAX_PATH];
    ASSERT_TRUE(data.LogPath("step4-window", logPath, MAX_PATH));
    ASSERT_TRUE(WaitForLogRecords(logPath, 100, 0, DELIVERY_TIMEOUT_MS));   // all 100 are queued by now
    Sleep(500);
    ASSERT_EQ(copy->FrameCount(), (uint32_t)SEND_WINDOW_SIZE);
    for (uint32_t i = 0; i < SEND_WINDOW_SIZE; ++i)
    {
        ASSERT_EQ(copy->Frame(i).messageId, (uint64_t)i + 1);
    }

    // ACKs in reverse order (64..1): every one frees a slot, the other 36 follow, nothing is resent.
    ASSERT_TRUE(copy->ReleaseAcks(true));
    ASSERT_TRUE(copy->WaitForUnique(100, DELIVERY_TIMEOUT_MS));
    ASSERT_TRUE(WaitForLogRecords(logPath, 100, 100, DELIVERY_TIMEOUT_MS));
    Sleep(200);
    ASSERT_EQ(copy->FrameCount(), 100u);
    ASSERT_EQ(copy->DuplicateCount(), 0u);
    for (uint32_t i = 0; i < 100; ++i)
    {
        ASSERT_EQ(copy->Frame(i).messageId, (uint64_t)i + 1);
    }
    ASSERT_EQ(copy->SessionCount(), 1u);
    queueProc.Terminate();
    return true;
}

// ---------------------------------------------------------------------------------------------
// Reconnect and resend
// ---------------------------------------------------------------------------------------------

TEST(OriginalQueueProcReconnectsWhenCopyCloses)
{
    // Replaces the Step 3 test OriginalQueueProcStopsWhenCopyClosesConnection.
    TestDataDir data;
    ASSERT_TRUE(data.IsReady());
    SocketInit sockets;
    FakeCopy fake;   // its tables are on the heap; destroyed after the queue process guards below
    FakeCopy* copy = &fake;
    ASSERT_TRUE(copy->Start());
    copy->FailAtData(50, FAKE_COPY_CLOSE);   // no ACK from DATA 50 on; close once 64 are in flight
    QueueProcGuard queueProc;
    uint16_t port = 0;
    ASSERT_TRUE(StartQueueProc("step4-copy-closes", &queueProc, &port));

    TcpConnection device;
    ASSERT_TRUE(ConnectDevice(&device, "step4-copy-closes", port));
    ASSERT_TRUE(SendMany(&device, 12, 0, 200));

    ASSERT_TRUE(copy->WaitForUnique(200, DELIVERY_TIMEOUT_MS));
    char logPath[MAX_PATH];
    ASSERT_TRUE(data.LogPath("step4-copy-closes", logPath, MAX_PATH));
    ASSERT_TRUE(WaitForLogRecords(logPath, 200, 200, DELIVERY_TIMEOUT_MS));
    Sleep(200);

    // Paired twice; after dedup exactly 1..200. The 64 unacknowledged messages (50..113) were resent,
    // first and in ID order, and nothing the Copy had acknowledged was resent.
    ASSERT_EQ(copy->PairCount(), 2u);
    ASSERT_EQ(copy->SessionCount(), 2u);
    ASSERT_TRUE(StoredExactlyOneToCount(copy, 200));
    ASSERT_EQ(copy->BadDuplicateCount(), 0u);
    ASSERT_EQ(copy->DuplicateCount(), (uint32_t)SEND_WINDOW_SIZE);
    uint64_t firstResent = 0;
    ASSERT_TRUE(SessionFramesIncrease(copy, 1, copy->FrameCount(), &firstResent));
    ASSERT_EQ(firstResent, 50u);
    ASSERT_EQ(copy->FrameCount(), 200u + SEND_WINDOW_SIZE);

    // Every message was acknowledged exactly once in the log, and the process still serves devices.
    LogFileSummary summary;
    ASSERT_TRUE(ReadLogFile(logPath, &summary));
    ASSERT_EQ(summary.ackedRecords, 200u);
    ASSERT_TRUE(DeviceCanStillSend("step4-copy-closes", port));
    queueProc.Terminate();
    return true;
}

TEST(OriginalQueueProcReconnectsAfterCopyError)
{
    // Replaces the Step 3 test OriginalQueueProcTreatsCopyErrorAsBrokenConnection.
    TestDataDir data;
    ASSERT_TRUE(data.IsReady());
    SocketInit sockets;
    FakeCopy fake;   // its tables are on the heap; destroyed after the queue process guards below
    FakeCopy* copy = &fake;
    ASSERT_TRUE(copy->Start());
    copy->FailAtData(30, FAKE_COPY_ERROR);   // ERROR_MSG instead of ACK 30; no ACKs after it on that connection
    QueueProcGuard queueProc;
    uint16_t port = 0;
    ASSERT_TRUE(StartQueueProc("step4-copy-error", &queueProc, &port));

    TcpConnection device;
    ASSERT_TRUE(ConnectDevice(&device, "step4-copy-error", port));
    ASSERT_TRUE(SendMany(&device, 13, 0, 100));

    ASSERT_TRUE(copy->WaitForUnique(100, DELIVERY_TIMEOUT_MS));
    char logPath[MAX_PATH];
    ASSERT_TRUE(data.LogPath("step4-copy-error", logPath, MAX_PATH));
    ASSERT_TRUE(WaitForLogRecords(logPath, 100, 100, DELIVERY_TIMEOUT_MS));
    Sleep(200);

    ASSERT_EQ(copy->SessionCount(), 2u);
    ASSERT_TRUE(StoredExactlyOneToCount(copy, 100));
    ASSERT_EQ(copy->BadDuplicateCount(), 0u);
    uint64_t firstResent = 0;
    ASSERT_TRUE(SessionFramesIncrease(copy, 1, copy->FrameCount(), &firstResent));
    ASSERT_EQ(firstResent, 30u);   // resending starts at the message the Copy could not store

    // Every frame of the first session from DATA 30 on had no ACK, so exactly those were resent.
    uint32_t secondSession = copy->SessionFirstFrame(1);
    ASSERT_EQ(copy->DuplicateCount(), secondSession - 29u);
    LogFileSummary summary;
    ASSERT_TRUE(ReadLogFile(logPath, &summary));
    ASSERT_EQ(summary.ackedRecords, 100u);
    queueProc.Terminate();
    return true;
}

TEST(OriginalQueueProcReconnectsAfterAckTimeout)
{
    TestDataDir data;
    ASSERT_TRUE(data.IsReady());
    SocketInit sockets;
    FakeCopy fake;   // its tables are on the heap; destroyed after the queue process guards below
    FakeCopy* copy = &fake;
    ASSERT_TRUE(copy->Start());
    copy->FailAtData(10, FAKE_COPY_SILENT);   // reads on, but never acknowledges DATA 10 or later
    QueueProcGuard queueProc;
    uint16_t port = 0;
    ASSERT_TRUE(StartQueueProc("step4-ack-timeout", &queueProc, &port));

    TcpConnection device;
    ASSERT_TRUE(ConnectDevice(&device, "step4-ack-timeout", port));
    ASSERT_TRUE(SendMany(&device, 14, 0, 40));

    ASSERT_TRUE(copy->WaitForFrames(10, DELIVERY_TIMEOUT_MS));
    ULONGLONG silentSince = GetTickCount64();
    ASSERT_TRUE(copy->WaitForSessions(2, ACK_TIMEOUT_MS + DELIVERY_TIMEOUT_MS));
    ULONGLONG waited = GetTickCount64() - silentSince;
    printf("  second session after %llu ms without ACK\n", (unsigned long long)waited);
    // The connection stays open, so only the ACK timeout (plus the pause before pairing) ends it.
    ASSERT_TRUE(waited >= ACK_TIMEOUT_MS - 500);

    ASSERT_TRUE(copy->WaitForUnique(40, DELIVERY_TIMEOUT_MS));
    char logPath[MAX_PATH];
    ASSERT_TRUE(data.LogPath("step4-ack-timeout", logPath, MAX_PATH));
    ASSERT_TRUE(WaitForLogRecords(logPath, 40, 40, DELIVERY_TIMEOUT_MS));
    ASSERT_TRUE(StoredExactlyOneToCount(copy, 40));
    ASSERT_EQ(copy->BadDuplicateCount(), 0u);
    uint64_t firstResent = 0;
    ASSERT_TRUE(SessionFramesIncrease(copy, 1, copy->FrameCount(), &firstResent));
    ASSERT_EQ(firstResent, 10u);
    queueProc.Terminate();
    return true;
}

TEST(OriginalQueueProcIgnoresDuplicateAndLateAcks)
{
    TestDataDir data;
    ASSERT_TRUE(data.IsReady());
    SocketInit sockets;
    FakeCopy fake;   // its tables are on the heap; destroyed after the queue process guards below
    FakeCopy* copy = &fake;
    ASSERT_TRUE(copy->Start());
    copy->SendEveryAckTwice();               // the second ACK of each pair is a duplicate
    copy->FailAtData(20, FAKE_COPY_CLOSE);   // and a reconnect, so resent messages are acknowledged again
    QueueProcGuard queueProc;
    uint16_t port = 0;
    ASSERT_TRUE(StartQueueProc("step4-duplicate-acks", &queueProc, &port));

    TcpConnection device;
    ASSERT_TRUE(ConnectDevice(&device, "step4-duplicate-acks", port));
    ASSERT_TRUE(SendMany(&device, 15, 0, 150));

    ASSERT_TRUE(copy->WaitForUnique(150, DELIVERY_TIMEOUT_MS));
    char logPath[MAX_PATH];
    ASSERT_TRUE(data.LogPath("step4-duplicate-acks", logPath, MAX_PATH));
    ASSERT_TRUE(WaitForLogRecords(logPath, 150, 150, DELIVERY_TIMEOUT_MS));
    Sleep(300);

    // Each message was removed exactly once: one ACKED record per message, although the Original
    // received at least two ACKs for each.
    LogFileSummary summary;
    ASSERT_TRUE(ReadLogFile(logPath, &summary));
    ASSERT_EQ(summary.dataRecords, 150u);
    ASSERT_EQ(summary.ackedRecords, 150u);
    ASSERT_TRUE(StoredExactlyOneToCount(copy, 150));
    ASSERT_EQ(copy->BadDuplicateCount(), 0u);
    ASSERT_EQ(copy->SessionCount(), 2u);
    queueProc.Terminate();
    return true;
}

#define RECONNECT_THREAD_DEVICES 5
#define RECONNECT_ROUNDS 3

TEST(OriginalQueueProcThreadCountStaysAfterReconnects)
{
    TestDataDir data;
    ASSERT_TRUE(data.IsReady());
    SocketInit sockets;
    FakeCopy fake;   // its tables are on the heap; destroyed after the queue process guards below
    FakeCopy* copy = &fake;
    ASSERT_TRUE(copy->Start());
    QueueProcGuard queueProc;
    uint16_t port = 0;
    ASSERT_TRUE(StartQueueProc("step4-threads", &queueProc, &port));

    TcpConnection devices[RECONNECT_THREAD_DEVICES];
    for (uint32_t i = 0; i < RECONNECT_THREAD_DEVICES; ++i)
    {
        ASSERT_TRUE(ConnectDevice(&devices[i], "step4-threads", port));
    }
    const uint32_t expected = RECONNECT_THREAD_DEVICES + 3;
    ASSERT_EQ(WaitForOwnThreadCount(queueProc.processId, expected, 5000), expected);

    uint32_t sent = 0;
    for (uint32_t round = 0; round < RECONNECT_ROUNDS; ++round)
    {
        // The next DATA gets ERROR_MSG: the link breaks and the same sender/ACK threads pair again.
        uint32_t target = copy->FrameCount() + 1;
        copy->FailAtData(target, FAKE_COPY_ERROR);
        ASSERT_TRUE(SendDeviceData(&devices[round % RECONNECT_THREAD_DEVICES], 16, sent++));
        ASSERT_TRUE(copy->WaitForFrames(target, DELIVERY_TIMEOUT_MS));

        // Around the break (the queue process ends the session and waits before pairing): still N + 3.
        uint32_t own = 0;
        uint32_t all = 0;
        ASSERT_TRUE(CountThreads(queueProc.processId, &own, &all));
        printf("  round %u, link broken: %u own threads, %u in total\n", (unsigned int)round,
            (unsigned int)own, (unsigned int)all);
        ASSERT_EQ(own, expected);

        ASSERT_TRUE(copy->WaitForSessions(round + 2, DELIVERY_TIMEOUT_MS));
        ASSERT_TRUE(copy->WaitForUnique(sent, DELIVERY_TIMEOUT_MS));
        ASSERT_EQ(WaitForOwnThreadCount(queueProc.processId, expected, 5000), expected);
    }

    ASSERT_TRUE(StoredExactlyOneToCount(copy, sent));
    ASSERT_EQ(copy->BadDuplicateCount(), 0u);
    queueProc.Terminate();
    return true;
}

// ---------------------------------------------------------------------------------------------
// Restart with the LocalLog
// ---------------------------------------------------------------------------------------------

TEST(OriginalQueueProcRestartResendsPendingWithOldIds)
{
    TestDataDir data;
    ASSERT_TRUE(data.IsReady());
    SocketInit sockets;
    FakeCopy fake;   // its tables are on the heap; destroyed after the queue process guards below
    FakeCopy* copy = &fake;
    ASSERT_TRUE(copy->Start());
    const char* queue = "step4-restart";
    char logPath[MAX_PATH];
    ASSERT_TRUE(data.LogPath(queue, logPath, MAX_PATH));

    // First process: 1..5 are acknowledged, 6..10 are sent while the Copy holds their ACKs.
    QueueProcGuard first;
    uint16_t firstPort = 0;
    ASSERT_TRUE(StartQueueProc(queue, &first, &firstPort));
    {
        TcpConnection device;
        ASSERT_TRUE(ConnectDevice(&device, queue, firstPort));
        ASSERT_TRUE(SendMany(&device, 21, 0, 5));
        ASSERT_TRUE(WaitForLogRecords(logPath, 5, 5, DELIVERY_TIMEOUT_MS));
        copy->HoldAcks();
        ASSERT_TRUE(SendMany(&device, 21, 5, 5));
        ASSERT_TRUE(copy->WaitForFrames(10, DELIVERY_TIMEOUT_MS));
        ASSERT_TRUE(WaitForLogRecords(logPath, 10, 5, DELIVERY_TIMEOUT_MS));
    }
    first.Terminate();   // the process dies with 6..10 unacknowledged
    uint32_t sessionsBefore = copy->SessionCount();

    // Second process, same queue and folder: 6..10 come back with their old IDs, before anything new.
    QueueProcGuard second;
    uint16_t secondPort = 0;
    ASSERT_TRUE(StartQueueProc(queue, &second, &secondPort));
    ASSERT_TRUE(copy->WaitForSessions(sessionsBefore + 1, DELIVERY_TIMEOUT_MS));
    ASSERT_TRUE(copy->WaitForFrames(15, DELIVERY_TIMEOUT_MS));
    ASSERT_TRUE(copy->ReleaseAcks(false));

    TcpConnection device;
    ASSERT_TRUE(ConnectDevice(&device, queue, secondPort));
    ASSERT_TRUE(SendMany(&device, 22, 0, 5));
    ASSERT_TRUE(copy->WaitForUnique(15, DELIVERY_TIMEOUT_MS));
    ASSERT_TRUE(WaitForLogRecords(logPath, 15, 15, DELIVERY_TIMEOUT_MS));
    Sleep(200);

    uint32_t start = copy->SessionFirstFrame(sessionsBefore);
    ASSERT_EQ(copy->FrameCount() - start, 10u);   // 5 resent + 5 new, nothing else
    for (uint32_t i = 0; i < 10; ++i)
    {
        DataBody frame = copy->Frame(start + i);
        ASSERT_EQ(frame.messageId, (uint64_t)i + 6);   // 6..10 resent, then 11..15 (maxIdLocal + 1)
        DataBody expected = i < 5 ? MakeMeasurement(21, 5 + i) : MakeMeasurement(22, i - 5);
        ASSERT_TRUE(SameMeasurement(frame, expected));
    }
    ASSERT_TRUE(StoredExactlyOneToCount(copy, 15));
    ASSERT_EQ(copy->DuplicateCount(), 5u);
    ASSERT_EQ(copy->BadDuplicateCount(), 0u);
    second.Terminate();
    return true;
}

TEST(OriginalQueueProcRecoversLogWithCutLastRecord)
{
    TestDataDir data;
    ASSERT_TRUE(data.IsReady());
    SocketInit sockets;
    const char* queue = "step4-cut-log";
    char logPath[MAX_PATH];
    ASSERT_TRUE(data.LogPath(queue, logPath, MAX_PATH));

    // A log left by a crash: DATA 1..3, ACKED 1, and DATA 4 cut in the middle of its write.
    uint8_t bytes[4 * LOG_DATA_RECORD_SIZE + LOG_ACKED_RECORD_SIZE];
    uint32_t length = 0;
    for (uint32_t i = 1; i <= 3; ++i)
    {
        DataBody body = MakeMeasurement(31, i);
        body.messageId = i;
        BuildDataRecord(body, bytes + length);
        length += LOG_DATA_RECORD_SIZE;
    }
    BuildAckedRecord(1, bytes + length);
    length += LOG_ACKED_RECORD_SIZE;
    uint32_t validLength = length;
    DataBody cut = MakeMeasurement(31, 4);
    cut.messageId = 4;
    BuildDataRecord(cut, bytes + length);
    length += LOG_DATA_RECORD_SIZE / 2;
    ASSERT_TRUE(WriteWholeFile(logPath, bytes, length));

    FakeCopy fake;   // its tables are on the heap; destroyed after the queue process guards below
    FakeCopy* copy = &fake;
    ASSERT_TRUE(copy->Start());
    QueueProcGuard queueProc;
    uint16_t port = 0;
    ASSERT_TRUE(StartQueueProc(queue, &queueProc, &port));

    // 2 and 3 are resent; the cut message 4 never existed, so the next new message gets ID 4.
    ASSERT_TRUE(copy->WaitForFrames(2, DELIVERY_TIMEOUT_MS));
    TcpConnection device;
    ASSERT_TRUE(ConnectDevice(&device, queue, port));
    ASSERT_TRUE(SendMany(&device, 32, 0, 1));
    ASSERT_TRUE(copy->WaitForFrames(3, DELIVERY_TIMEOUT_MS));
    ASSERT_TRUE(WaitForLogRecords(logPath, 4, 4, DELIVERY_TIMEOUT_MS));
    Sleep(200);

    ASSERT_EQ(copy->FrameCount(), 3u);
    ASSERT_EQ(copy->Frame(0).messageId, 2u);
    ASSERT_EQ(copy->Frame(1).messageId, 3u);
    ASSERT_TRUE(SameMeasurement(copy->Frame(1), MakeMeasurement(31, 3)));
    ASSERT_EQ(copy->Frame(2).messageId, 4u);
    ASSERT_TRUE(SameMeasurement(copy->Frame(2), MakeMeasurement(32, 0)));

    // The half record was cut off: the file is valid and holds exactly the expected records.
    LogFileSummary summary;
    ASSERT_TRUE(ReadLogFile(logPath, &summary));
    ASSERT_EQ(summary.validBytes, summary.fileBytes);
    ASSERT_EQ(summary.dataRecords, 4u);
    ASSERT_EQ(summary.ackedRecords, 4u);
    ASSERT_EQ(summary.fileBytes, (uint64_t)validLength + LOG_DATA_RECORD_SIZE + 3 * LOG_ACKED_RECORD_SIZE);
    queueProc.Terminate();
    return true;
}

// ---------------------------------------------------------------------------------------------
// M3: 10 devices x 1000 messages, a forced disconnect and a restart of the queue process
// ---------------------------------------------------------------------------------------------

#define M3_DEVICES 10
#define M3_MESSAGES_PER_DEVICE 1000
#define M3_FIRST_DEVICE 200
/** @brief Generous limit for the whole delivery: every message is flushed to the LocalLog once. */
#define M3_TIMEOUT_MS 180000

/** @brief One device thread: connect and send sequences first..first+count-1. */
struct M3Device
{
    const char* queueName;
    uint16_t port;
    uint32_t deviceNumber;
    uint32_t first;
    uint32_t count;
    bool ok;
};

static DWORD WINAPI M3DeviceThread(LPVOID parameter)
{
    M3Device* run = static_cast<M3Device*>(parameter);
    TcpConnection device;
    run->ok = ConnectDevice(&device, run->queueName, run->port) && SendMany(&device, run->deviceNumber, run->first, run->count);
    return 0;
}

/** @brief Run M3_DEVICES device threads against port, each sending count messages from first on. */
static bool RunM3Devices(const char* queueName, uint16_t port, uint32_t first, uint32_t count)
{
    M3Device runs[M3_DEVICES];
    Thread threads[M3_DEVICES];
    bool started[M3_DEVICES];
    bool ok = true;
    for (uint32_t i = 0; i < M3_DEVICES; ++i)
    {
        runs[i].queueName = queueName;
        runs[i].port = port;
        runs[i].deviceNumber = M3_FIRST_DEVICE + i;
        runs[i].first = first;
        runs[i].count = count;
        runs[i].ok = false;
        started[i] = threads[i].Start(M3DeviceThread, &runs[i]);
        ok = ok && started[i];
    }
    for (uint32_t i = 0; i < M3_DEVICES; ++i)
    {
        if (started[i])
        {
            (void)threads[i].Join();
        }
        ok = ok && runs[i].ok;
    }
    return ok;
}

TEST(OriginalQueueProcM3DisconnectAndRestartNoLossNoDuplicates)
{
    const uint32_t total = M3_DEVICES * M3_MESSAGES_PER_DEVICE;
    const uint32_t half = M3_MESSAGES_PER_DEVICE / 2;
    ULONGLONG started = GetTickCount64();

    TestDataDir data;
    ASSERT_TRUE(data.IsReady());
    SocketInit sockets;
    FakeCopy fake;   // its tables are on the heap; destroyed after the queue process guards below
    FakeCopy* copy = &fake;
    ASSERT_TRUE(copy->Start());
    copy->FailAtData(total / 5, FAKE_COPY_CLOSE);    // forced disconnect in the first half
    // Then leave messages unacknowledged for the restart: about 500 stay pending, well below the
    // pending queue capacity (1024), so the devices of phase 1 are never blocked by backpressure.
    copy->HoldAcksAfterUnique(total * 9 / 20);
    const char* queue = "step4-m3";
    char logPath[MAX_PATH];
    ASSERT_TRUE(data.LogPath(queue, logPath, MAX_PATH));

    // Phase 1: every device sends its first half to the first process.
    QueueProcGuard first;
    uint16_t firstPort = 0;
    ASSERT_TRUE(StartQueueProc(queue, &first, &firstPort));
    ASSERT_TRUE(RunM3Devices(queue, firstPort, 0, half));
    // Wait until every message of phase 1 is durable and every ACK the Copy sent is processed.
    ASSERT_TRUE(WaitForLogRecords(logPath, total / 2, 0, M3_TIMEOUT_MS));
    ULONGLONG deadline = GetTickCount64() + DELIVERY_TIMEOUT_MS;
    LogFileSummary summary;
    for (;;)
    {
        ASSERT_TRUE(ReadLogFile(logPath, &summary));
        if (summary.ackedRecords >= copy->AckedCount())
        {
            break;
        }
        ASSERT_TRUE(GetTickCount64() < deadline);
        Sleep(20);
    }
    printf("  phase 1: %u DATA, %u ACKED, Copy stored %u, sessions %u\n", (unsigned int)summary.dataRecords,
        (unsigned int)summary.ackedRecords, (unsigned int)copy->UniqueCount(), (unsigned int)copy->SessionCount());
    ASSERT_TRUE(copy->SessionCount() >= 2u);         // the forced disconnect happened
    ASSERT_TRUE(summary.ackedRecords < total / 2);   // and messages are pending at the restart
    first.Terminate();
    uint32_t sessionsBefore = copy->SessionCount();

    // Restart: the second process resends the pending messages; then the Copy acknowledges again.
    QueueProcGuard second;
    uint16_t secondPort = 0;
    ASSERT_TRUE(StartQueueProc(queue, &second, &secondPort));
    ASSERT_TRUE(copy->WaitForSessions(sessionsBefore + 1, DELIVERY_TIMEOUT_MS));
    ASSERT_TRUE(copy->ReleaseAcks(false));

    // Phase 2: every device sends its second half to the second process.
    ASSERT_TRUE(RunM3Devices(queue, secondPort, half, M3_MESSAGES_PER_DEVICE - half));
    ASSERT_TRUE(copy->WaitForUnique(total, M3_TIMEOUT_MS));
    ASSERT_TRUE(WaitForLogRecords(logPath, total, total, M3_TIMEOUT_MS));
    Sleep(200);

    // No loss, no duplicate after dedup: IDs exactly 1..total, and every (device, sequence) once.
    ASSERT_TRUE(StoredExactlyOneToCount(copy, total));
    ASSERT_EQ(copy->BadDuplicateCount(), 0u);
    uint8_t* seen = (uint8_t*)calloc(total, 1);
    ASSERT_TRUE(seen != NULL);
    bool unique = true;
    for (uint64_t id = 1; id <= total && unique; ++id)
    {
        DataBody body;
        unique = copy->Stored(id, &body);
        uint32_t device = body.deviceNumber - M3_FIRST_DEVICE;
        uint32_t sequence = (uint32_t)(body.current - 1.5f);
        unique = unique && device < M3_DEVICES && sequence < M3_MESSAGES_PER_DEVICE &&
                 seen[device * M3_MESSAGES_PER_DEVICE + sequence]++ == 0;
    }
    free(seen);
    ASSERT_TRUE(unique);
    ASSERT_TRUE(ReadLogFile(logPath, &summary));
    ASSERT_EQ(summary.dataRecords, total);
    ASSERT_EQ(summary.validBytes, summary.fileBytes);
    printf("  M3: %u messages, %u DATA frames, %u duplicates (all unacknowledged), %u sessions, %llu ms\n",
        (unsigned int)total, (unsigned int)copy->FrameCount(), (unsigned int)copy->DuplicateCount(),
        (unsigned int)copy->SessionCount(), (unsigned long long)(GetTickCount64() - started));
    second.Terminate();
    return true;
}
