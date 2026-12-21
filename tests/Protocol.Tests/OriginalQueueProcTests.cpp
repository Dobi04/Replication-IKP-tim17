#include "../TestFramework.h"
#include "Common/Constants.h"
#include "Common/MessageTypes.h"
#include "Common/Protocol.h"
#include "Common/Sync.h"
#include "Net/FrameIO.h"
#include "Net/SocketInit.h"
#include "Net/TcpConnection.h"
#include "../../src/apps/OriginalQueueProc/PendingQueue.h"
#include "FakeCopy.h"
#include "ProcessTestHelpers.h"
#include "QueueProcTestHelpers.h"

#include <stdio.h>
#include <string.h>

#include "ClientLib/ClientLib.h"   // last: removes the Windows SendMessage macro

// Step 3 tests: PendingQueue, and the real OriginalQueueProc.exe forwarding DEVICE_DATA -> DATA -> ACK.
// Updated in Step 4 where the expected behavior changed on purpose (send window, LocalLog); the
// Step 4 tests are in OriginalQueueProcReliabilityTests.cpp and LocalLogTests.cpp. Since Step 5 every
// device does the CONNECT handshake (ConnectDevice) and needs a synchronized queue, i.e. a FakeCopy.
//
// Member B's CopyMaster / Copy-QueueProc do not exist yet, so FakeCopy (FakeCopy.h) plays the Copy side.
// It follows the contract, so it is also the specification B's real Copy side has to meet.
// These tests need ports 5000 and 6000. Every test that starts a queue process gives it a fresh log
// folder (TestDataDir), so message IDs start at 1.

// ---------------------------------------------------------------------------------------------
// PendingQueue unit tests
// ---------------------------------------------------------------------------------------------

TEST(PendingQueueAssignsIdsInFifoOrder)
{
    PendingQueue* queue = new PendingQueue();   // ~40 KB: keep it off the stack
    uint64_t id = 0;
    ASSERT_TRUE(queue->Enqueue(MakeMeasurement(7, 0), 0, &id));
    ASSERT_EQ(id, 1u);
    ASSERT_TRUE(queue->Enqueue(MakeMeasurement(8, 1), 0, &id));
    ASSERT_EQ(id, 2u);
    ASSERT_TRUE(queue->Enqueue(MakeMeasurement(9, 2), 0, NULL));
    ASSERT_EQ(queue->Size(), 3u);

    DataBody oldest;
    ASSERT_TRUE(queue->TakeNextUnsent(&oldest, SEND_WINDOW_SIZE));
    ASSERT_EQ(oldest.messageId, 1u);
    ASSERT_EQ(oldest.deviceNumber, 7u);
    ASSERT_TRUE(oldest.voltage == 230.25f);   // the whole body is kept, not only the ID

    // An ACK for a message in the middle removes only that message.
    ASSERT_TRUE(queue->Remove(2));
    ASSERT_TRUE(!queue->Contains(2));
    ASSERT_TRUE(queue->Contains(1));
    ASSERT_EQ(queue->Size(), 2u);
    ASSERT_TRUE(queue->TakeNextUnsent(&oldest, SEND_WINDOW_SIZE));
    ASSERT_EQ(oldest.messageId, 3u);   // the hole left by ID 2 is skipped

    ASSERT_TRUE(queue->Remove(1));
    ASSERT_TRUE(queue->Remove(3));
    ASSERT_TRUE(!queue->Remove(3));     // a second ACK for the same message
    ASSERT_TRUE(!queue->Remove(424242));
    ASSERT_EQ(queue->Size(), 0u);
    ASSERT_TRUE(!queue->TakeNextUnsent(&oldest, SEND_WINDOW_SIZE));   // empty
    ASSERT_TRUE(!queue->TakeNextUnsent(NULL, SEND_WINDOW_SIZE));

    ASSERT_TRUE(queue->Enqueue(MakeMeasurement(7, 3), 0, &id));
    ASSERT_EQ(id, 4u);   // IDs never go back
    delete queue;
    return true;
}

/** @brief Input and result of a producer thread that waits on a full PendingQueue. */
struct BlockedProducer
{
    PendingQueue* queue;
    volatile LONG done;
    uint64_t assignedId;
};

static DWORD WINAPI BlockedProducerThread(LPVOID parameter)
{
    BlockedProducer* producer = static_cast<BlockedProducer*>(parameter);
    bool ok = producer->queue->Enqueue(MakeMeasurement(1, 0), INFINITE, &producer->assignedId);
    InterlockedExchange(&producer->done, 1);
    return ok ? 0 : 1;
}

TEST(PendingQueueIsBoundedAndBlocksWhenFull)
{
    PendingQueue* queue = new PendingQueue();
    for (uint32_t i = 0; i < PENDING_QUEUE_CAPACITY; ++i)
    {
        ASSERT_TRUE(queue->Enqueue(MakeMeasurement(1, i), 0, NULL));
    }
    ASSERT_EQ(queue->Size(), (uint32_t)PENDING_QUEUE_CAPACITY);
    ASSERT_TRUE(!queue->Enqueue(MakeMeasurement(1, 0), 50, NULL));   // full: times out, nothing stored

    // A producer with no timeout waits until an ACK frees a slot (backpressure, no drop).
    BlockedProducer producer = { queue, 0, 0 };
    Thread thread;
    ASSERT_TRUE(thread.Start(BlockedProducerThread, &producer));
    Sleep(200);
    ASSERT_EQ(InterlockedCompareExchange(&producer.done, 0, 0), 0);

    ASSERT_TRUE(queue->Remove(1));
    ASSERT_EQ(thread.Join(), 0u);
    ASSERT_EQ(producer.assignedId, (uint64_t)PENDING_QUEUE_CAPACITY + 1);   // the timed-out call used no ID
    ASSERT_EQ(queue->Size(), (uint32_t)PENDING_QUEUE_CAPACITY);
    delete queue;
    return true;
}

TEST(PendingQueueStopProducersEndsOnlyTheWait)
{
    PendingQueue* queue = new PendingQueue();
    for (uint32_t i = 0; i < PENDING_QUEUE_CAPACITY; ++i)
    {
        ASSERT_TRUE(queue->Enqueue(MakeMeasurement(1, i), 0, NULL));
    }
    BlockedProducer producer = { queue, 0, 0 };
    Thread thread;
    ASSERT_TRUE(thread.Start(BlockedProducerThread, &producer));
    Sleep(100);
    ASSERT_EQ(InterlockedCompareExchange(&producer.done, 0, 0), 0);

    ASSERT_TRUE(queue->StopProducers());
    ASSERT_EQ(thread.Join(), 1u);                                          // Enqueue returned false
    ASSERT_EQ(queue->Size(), (uint32_t)PENDING_QUEUE_CAPACITY);
    ASSERT_TRUE(!queue->Enqueue(MakeMeasurement(1, 0), INFINITE, NULL));   // later calls do not wait either

    // A message that fits is still stored: a worker finishes the measurement it has already read.
    ASSERT_TRUE(queue->Remove(1));
    uint64_t id = 0;
    ASSERT_TRUE(queue->Enqueue(MakeMeasurement(1, 0), INFINITE, &id));
    ASSERT_EQ(id, (uint64_t)PENDING_QUEUE_CAPACITY + 1);
    delete queue;
    return true;
}

#define PRODUCER_THREADS 4
#define MESSAGES_PER_PRODUCER 200

static DWORD WINAPI ProducerThread(LPVOID parameter)
{
    PendingQueue* queue = static_cast<PendingQueue*>(parameter);
    for (uint32_t i = 0; i < MESSAGES_PER_PRODUCER; ++i)
    {
        if (!queue->Enqueue(MakeMeasurement(GetCurrentThreadId(), i), INFINITE, NULL))
        {
            return 1;
        }
    }
    return 0;
}

TEST(PendingQueueConcurrentProducersGetUniqueIncreasingIds)
{
    PendingQueue* queue = new PendingQueue();
    Thread threads[PRODUCER_THREADS];
    for (int i = 0; i < PRODUCER_THREADS; ++i)
    {
        ASSERT_TRUE(threads[i].Start(ProducerThread, queue));
    }
    for (int i = 0; i < PRODUCER_THREADS; ++i)
    {
        ASSERT_EQ(threads[i].Join(), 0u);
    }

    const uint32_t total = PRODUCER_THREADS * MESSAGES_PER_PRODUCER;
    ASSERT_EQ(queue->Size(), total);

    // Draining in FIFO order must give exactly 1..total: unique IDs, in queue order.
    for (uint64_t expected = 1; expected <= total; ++expected)
    {
        DataBody oldest;
        ASSERT_TRUE(queue->TakeNextUnsent(&oldest, SEND_WINDOW_SIZE));
        ASSERT_EQ(oldest.messageId, expected);
        ASSERT_TRUE(queue->Remove(oldest.messageId));
    }
    ASSERT_EQ(queue->Size(), 0u);
    delete queue;
    return true;
}

// ---------------------------------------------------------------------------------------------
// Helpers
// ---------------------------------------------------------------------------------------------

/** @brief Check that the fake Copy received exactly IDs 1..count, in this order, each once (no resend). */
static bool ReceivedIdsAreOneToCount(FakeCopy* copy, uint32_t count)
{
    if (copy->FrameCount() != count)
    {
        printf("expected %u DATA frames, got %u\n", (unsigned int)count, (unsigned int)copy->FrameCount());
        return false;
    }
    for (uint32_t i = 0; i < count; ++i)
    {
        if (copy->Frame(i).messageId != (uint64_t)i + 1)
        {
            printf("DATA #%u has messageId %llu\n", (unsigned int)i,
                (unsigned long long)copy->Frame(i).messageId);
            return false;
        }
    }
    return true;
}

// ---------------------------------------------------------------------------------------------
// OriginalQueueProc.exe with the fake Copy
// ---------------------------------------------------------------------------------------------

TEST(OriginalQueueProcForwardsHundredMessages)
{
    TestDataDir data;   // first: removed last, after the queue process has ended
    ASSERT_TRUE(data.IsReady());
    SocketInit sockets;
    FakeCopy copy;
    ASSERT_TRUE(copy.Start());
    QueueProcGuard queueProc;   // declared after copy: terminated first, which ends the fake Copy's read loop
    uint16_t port = 0;
    ASSERT_TRUE(StartQueueProc("step3-hundred", &queueProc, &port));

    TcpConnection device;
    ASSERT_TRUE(ConnectDevice(&device, "step3-hundred", port));
    for (uint32_t i = 0; i < 100; ++i)
    {
        ASSERT_TRUE(SendDeviceData(&device, 7, i));
    }

    ASSERT_TRUE(copy.WaitForFrames(100, DELIVERY_TIMEOUT_MS));
    Sleep(100);   // nothing more may arrive: every message is sent exactly once
    ASSERT_TRUE(ReceivedIdsAreOneToCount(&copy, 100));
    ASSERT_EQ(copy.PairCount(), 1u);

    // The full measurement reaches the Copy unchanged, with the ID assigned by the queue process.
    DataBody last = copy.Frame(99);
    DataBody expected = MakeMeasurement(7, 99);
    ASSERT_EQ(last.deviceNumber, 7u);
    ASSERT_TRUE(last.current == expected.current);
    ASSERT_TRUE(last.voltage == expected.voltage);
    ASSERT_TRUE(last.power == expected.power);
    return true;
}

TEST(OriginalQueueProcSendsWithoutWaitingAndIgnoresUnknownAck)
{
    // Step 3 version: only DATA 1 arrived while its ACK was held. With the Step 4 window all 5 are sent
    // without waiting (the window limit itself is tested in OriginalQueueProcSendWindowIsSixtyFour).
    TestDataDir data;   // first: removed last, after the queue process has ended
    ASSERT_TRUE(data.IsReady());
    SocketInit sockets;
    FakeCopy copy;
    ASSERT_TRUE(copy.Start());
    copy.HoldAcks();
    copy.SendUnknownAckFirst();
    QueueProcGuard queueProc;
    uint16_t port = 0;
    ASSERT_TRUE(StartQueueProc("step3-one-at-a-time", &queueProc, &port));

    TcpConnection device;
    ASSERT_TRUE(ConnectDevice(&device, "step3-one-at-a-time", port));
    for (uint32_t i = 0; i < 5; ++i)
    {
        ASSERT_TRUE(SendDeviceData(&device, 3, i));
    }

    // All 5 are in flight at once, in ID order, although no ACK has arrived.
    ASSERT_TRUE(copy.WaitForFrames(5, DELIVERY_TIMEOUT_MS));
    ASSERT_TRUE(ReceivedIdsAreOneToCount(&copy, 5));

    // An ACK for an unknown ID (sent first) is ignored; the real ACKs are all processed (one ACKED
    // record each) and nothing is sent again.
    ASSERT_TRUE(copy.ReleaseAcks(false));
    char logPath[MAX_PATH];
    ASSERT_TRUE(data.LogPath("step3-one-at-a-time", logPath, MAX_PATH));
    ASSERT_TRUE(WaitForLogRecords(logPath, 5, 5, DELIVERY_TIMEOUT_MS));
    Sleep(200);
    ASSERT_TRUE(ReceivedIdsAreOneToCount(&copy, 5));
    return true;
}

#define DEVICE_THREADS 10
#define MESSAGES_PER_DEVICE 100

/** @brief One simulated device in a thread: connect and send MESSAGES_PER_DEVICE measurements. */
struct DeviceRun
{
    const char* queueName;
    uint16_t port;
    uint32_t deviceNumber;
    bool ok;
};

static DWORD WINAPI DeviceThread(LPVOID parameter)
{
    DeviceRun* run = static_cast<DeviceRun*>(parameter);
    TcpConnection device;
    run->ok = ConnectDevice(&device, run->queueName, run->port);
    for (uint32_t i = 0; run->ok && i < MESSAGES_PER_DEVICE; ++i)
    {
        run->ok = SendDeviceData(&device, run->deviceNumber, i);
    }
    // Keep the connection until the queue process has read everything: closing early is fine for TCP,
    // but waiting makes the test independent of how quickly the worker drains its socket.
    Sleep(200);
    return 0;
}

TEST(OriginalQueueProcManyDevicesNoLossNoDuplicates)
{
    TestDataDir data;   // first: removed last, after the queue process has ended
    ASSERT_TRUE(data.IsReady());
    SocketInit sockets;
    FakeCopy copy;
    ASSERT_TRUE(copy.Start());
    QueueProcGuard queueProc;
    uint16_t port = 0;
    ASSERT_TRUE(StartQueueProc("step3-many-devices", &queueProc, &port));

    DeviceRun runs[DEVICE_THREADS];
    Thread threads[DEVICE_THREADS];
    for (uint32_t i = 0; i < DEVICE_THREADS; ++i)
    {
        runs[i].queueName = "step3-many-devices";
        runs[i].port = port;
        runs[i].deviceNumber = 100 + i;
        runs[i].ok = false;
        ASSERT_TRUE(threads[i].Start(DeviceThread, &runs[i]));
    }
    for (uint32_t i = 0; i < DEVICE_THREADS; ++i)
    {
        ASSERT_EQ(threads[i].Join(), 0u);
        ASSERT_TRUE(runs[i].ok);
    }

    const uint32_t total = DEVICE_THREADS * MESSAGES_PER_DEVICE;
    ASSERT_TRUE(copy.WaitForFrames(total, DELIVERY_TIMEOUT_MS));
    Sleep(100);
    ASSERT_TRUE(ReceivedIdsAreOneToCount(&copy, total));   // no loss, no duplicate, increasing IDs

    uint32_t perDevice[DEVICE_THREADS];
    memset(perDevice, 0, sizeof(perDevice));
    for (uint32_t i = 0; i < total; ++i)
    {
        uint32_t device = copy.Frame(i).deviceNumber - 100;
        ASSERT_TRUE(device < DEVICE_THREADS);
        ++perDevice[device];
    }
    for (uint32_t i = 0; i < DEVICE_THREADS; ++i)
    {
        ASSERT_EQ(perDevice[i], (uint32_t)MESSAGES_PER_DEVICE);
    }
    return true;
}

TEST(OriginalQueueProcWaitsForCopyThenDelivers)
{
    TestDataDir data;   // first: removed last, after the queue process has ended
    ASSERT_TRUE(data.IsReady());
    SocketInit sockets;
    FakeCopy copy;   // not started yet: the Copy side is down when the queue process starts
    QueueProcGuard queueProc;
    uint16_t port = 0;
    ASSERT_TRUE(StartQueueProc("step3-late-copy", &queueProc, &port));

    // Step 3 version: the device was accepted and its messages were queued while the Copy was down.
    // Since Step 5 the queue is not synchronized without the Copy, so the device gets BUSY.
    TcpConnection device;
    ULONGLONG until = GetTickCount64() + 800;   // more than one pairing attempt fails meanwhile
    while (GetTickCount64() < until)
    {
        ASSERT_EQ((int)TryConnectDevice(&device, "step3-late-copy", port), (int)DEVICE_BUSY);
        Sleep(50);
    }

    ASSERT_TRUE(copy.Start());
    ASSERT_TRUE(ConnectDevice(&device, "step3-late-copy", port));
    for (uint32_t i = 0; i < 5; ++i)
    {
        ASSERT_TRUE(SendDeviceData(&device, 4, i));
    }
    ASSERT_TRUE(copy.WaitForFrames(5, DELIVERY_TIMEOUT_MS));
    Sleep(100);
    ASSERT_TRUE(ReceivedIdsAreOneToCount(&copy, 5));
    ASSERT_EQ(copy.PairCount(), 1u);
    return true;
}

// OriginalQueueProcStopsWhenCopyClosesConnection and OriginalQueueProcTreatsCopyErrorAsBrokenConnection
// (Step 3: no second pairing after a broken connection) are replaced in Step 4 by
// OriginalQueueProcReconnectsWhenCopyCloses and OriginalQueueProcReconnectsAfterCopyError, because the
// queue process now pairs again and resends.

TEST(OriginalQueueProcRejectsInvalidDeviceFrames)
{
    TestDataDir data;   // first: removed last, after the queue process has ended
    ASSERT_TRUE(data.IsReady());
    SocketInit sockets;
    FakeCopy copy;   // since Step 5 devices are served only after the integrity update
    ASSERT_TRUE(copy.Start());
    QueueProcGuard queueProc;
    uint16_t port = 0;
    ASSERT_TRUE(StartQueueProc("step3-bad-frames", &queueProc, &port));

    // A DATA frame is for Copy only; a device must send DEVICE_DATA.
    TcpConnection device;
    ASSERT_TRUE(ConnectDevice(&device, "step3-bad-frames", port));
    DataBody body = MakeMeasurement(1, 0);
    uint8_t bytes[DATA_BODY_SIZE];
    ASSERT_TRUE(SerializeDataBody(&body, bytes));
    ASSERT_TRUE(WriteFrame(&device, (uint8_t)MessageType::DATA, bytes, sizeof(bytes)));

    FrameHeader reply;
    uint8_t replyBody[ERROR_BODY_SIZE];
    ErrorBody error;
    ASSERT_TRUE(ReadFrame(&device, &reply, replyBody, sizeof(replyBody)));
    ASSERT_EQ(reply.type, (uint8_t)MessageType::ERROR_MSG);
    ASSERT_TRUE(DeserializeErrorBody(replyBody, &error));
    ASSERT_EQ(error.errorCode, (uint16_t)ERR_BAD_FRAME);
    ASSERT_TRUE(!ReadFrame(&device, &reply, replyBody, sizeof(replyBody)));   // then the connection is closed

    // DEVICE_DATA with a body that is not 24 bytes.
    TcpConnection second;
    ASSERT_TRUE(ConnectDevice(&second, "step3-bad-frames", port));
    ASSERT_TRUE(WriteFrame(&second, (uint8_t)MessageType::DEVICE_DATA, bytes, 8));
    ASSERT_TRUE(ReadFrame(&second, &reply, replyBody, sizeof(replyBody)));
    ASSERT_EQ(reply.type, (uint8_t)MessageType::ERROR_MSG);
    ASSERT_TRUE(DeserializeErrorBody(replyBody, &error));
    ASSERT_EQ(error.errorCode, (uint16_t)ERR_BAD_FRAME);
    return true;
}

#define THREAD_TEST_DEVICES 10

TEST(OriginalQueueProcHasDevicesPlusThreeThreads)
{
    TestDataDir data;   // first: removed last, after the queue process has ended
    ASSERT_TRUE(data.IsReady());
    SocketInit sockets;
    FakeCopy copy;   // since Step 5 devices are served only after the integrity update
    ASSERT_TRUE(copy.Start());
    QueueProcGuard queueProc;
    uint16_t port = 0;
    ASSERT_TRUE(StartQueueProc("step3-threads", &queueProc, &port));

    // No device: accept (main thread), sender and ACK. Windows' own loader threads are not counted.
    ASSERT_EQ(WaitForOwnThreadCount(queueProc.processId, 3, 5000), 3u);

    TcpConnection devices[THREAD_TEST_DEVICES];
    for (uint32_t i = 0; i < THREAD_TEST_DEVICES; ++i)
    {
        ASSERT_TRUE(ConnectDevice(&devices[i], "step3-threads", port));
    }
    ASSERT_EQ(WaitForOwnThreadCount(queueProc.processId, THREAD_TEST_DEVICES + 3, 5000),
        (uint32_t)THREAD_TEST_DEVICES + 3);

    // A worker ends with its device.
    for (uint32_t i = 0; i < THREAD_TEST_DEVICES; ++i)
    {
        devices[i].Close();
    }
    ASSERT_EQ(WaitForOwnThreadCount(queueProc.processId, 3, 5000), 3u);
    return true;
}

// ---------------------------------------------------------------------------------------------
// ClientLib.SendMessage through the real OriginalMaster.exe
// ---------------------------------------------------------------------------------------------

TEST(ClientLibSendMessageEndToEnd)
{
    TestDataDir data;   // first: removed last, after the queue process has ended
    ASSERT_TRUE(data.IsReady());
    SocketInit sockets;
    FakeCopy copy;
    ASSERT_TRUE(copy.Start());
    HANDLE job = StartMasterInJob(NULL);
    ASSERT_TRUE(job != NULL);
    JobGuard guard(job);   // declared after copy: the queue process ends first

    bool connected = false;
    for (int attempt = 0; attempt < 50 && !connected; ++attempt)
    {
        connected = Connect("step3-clientlib");
        if (!connected)
        {
            Sleep(100);   // the master needs a moment before it listens on port 5000
        }
    }
    ASSERT_TRUE(connected);

    DataBody measurement = MakeMeasurement(42, 0);
    ASSERT_TRUE(!SendMessage(NULL, (int)sizeof(DataBody)));
    ASSERT_TRUE(!SendMessage(&measurement, (int)sizeof(DataBody) - 1));
    ASSERT_TRUE(!SendMessage(&measurement, (int)sizeof(DataBody) + 1));

    for (uint32_t i = 0; i < 100; ++i)
    {
        measurement = MakeMeasurement(42, i);
        ASSERT_TRUE(SendMessage(&measurement, (int)sizeof(measurement)));
    }
    ASSERT_TRUE(copy.WaitForFrames(100, DELIVERY_TIMEOUT_MS));
    Sleep(100);
    ASSERT_TRUE(ReceivedIdsAreOneToCount(&copy, 100));
    ASSERT_EQ(copy.Frame(0).deviceNumber, 42u);
    return true;
}

TEST(ClientLibSendMessageNeedsConnection)
{
    SocketInit sockets;
    // No master is running now: Connect fails and leaves no queue connection behind.
    ASSERT_TRUE(!Connect("step3-no-master"));
    DataBody measurement = MakeMeasurement(1, 0);
    ASSERT_TRUE(!SendMessage(&measurement, (int)sizeof(measurement)));
    return true;
}
