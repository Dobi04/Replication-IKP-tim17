#include "../TestFramework.h"
#include "Common/Constants.h"
#include "Common/MessageTypes.h"
#include "Common/Protocol.h"
#include "Common/Sync.h"
#include "Net/FrameIO.h"
#include "Net/SocketInit.h"
#include "Net/TcpConnection.h"
#include "Net/TcpListener.h"
#include "../../src/apps/OriginalMaster/ProcessLauncher.h"
#include "../../src/apps/OriginalQueueProc/PendingQueue.h"
#include "ProcessTestHelpers.h"

#include <TlHelp32.h>
#include <stdio.h>
#include <string.h>

#include "ClientLib/ClientLib.h"   // last: removes the Windows SendMessage macro

// Step 3 tests: PendingQueue, and the real OriginalQueueProc.exe forwarding DEVICE_DATA -> DATA -> ACK.
//
// Member B's CopyMaster / Copy-QueueProc do not exist yet, so FakeCopy below plays the Copy side:
// a fake CopyMaster on COPY_MASTER_PORT (6000) that answers PAIR_HELLO, and a fake Copy-QueueProc
// that records every DATA frame and answers ACK. It follows the contract, so it is also the
// specification B's real Copy side has to meet. These tests need ports 5000 and 6000.

/** @brief Most DATA frames one FakeCopy records. */
#define FAKE_COPY_MAX_MESSAGES 2048
/** @brief Default wait for messages to arrive at the fake Copy. */
#define DELIVERY_TIMEOUT_MS 15000

// ---------------------------------------------------------------------------------------------
// PendingQueue unit tests
// ---------------------------------------------------------------------------------------------

/** @brief Build a measurement; messageId is set to a value the queue must ignore. */
static DataBody MakeMeasurement(uint32_t deviceNumber, uint32_t sequence)
{
    DataBody body;
    body.messageId = 999999;   // devices cannot choose the ID
    body.deviceNumber = deviceNumber;
    body.current = 1.5f + (float)sequence;
    body.voltage = 230.25f;
    body.power = 0.125f * (float)sequence;
    return body;
}

TEST(PendingQueueAssignsIdsInFifoOrder)
{
    PendingQueue* queue = new PendingQueue();   // ~32 KB: keep it off the stack
    uint64_t id = 0;
    ASSERT_TRUE(queue->Enqueue(MakeMeasurement(7, 0), 0, &id));
    ASSERT_EQ(id, 1u);
    ASSERT_TRUE(queue->Enqueue(MakeMeasurement(8, 1), 0, &id));
    ASSERT_EQ(id, 2u);
    ASSERT_TRUE(queue->Enqueue(MakeMeasurement(9, 2), 0, NULL));
    ASSERT_EQ(queue->Size(), 3u);

    DataBody oldest;
    ASSERT_TRUE(queue->WaitOldest(&oldest, 0));
    ASSERT_EQ(oldest.messageId, 1u);
    ASSERT_EQ(oldest.deviceNumber, 7u);
    ASSERT_TRUE(oldest.voltage == 230.25f);   // the whole body is kept, not only the ID

    // An ACK for a message in the middle removes only that message.
    ASSERT_TRUE(queue->Remove(2));
    ASSERT_TRUE(!queue->Contains(2));
    ASSERT_TRUE(queue->Contains(1));
    ASSERT_EQ(queue->Size(), 2u);
    ASSERT_TRUE(queue->WaitOldest(&oldest, 0));
    ASSERT_EQ(oldest.messageId, 1u);

    ASSERT_TRUE(queue->Remove(1));
    ASSERT_TRUE(queue->WaitOldest(&oldest, 0));
    ASSERT_EQ(oldest.messageId, 3u);   // the hole left by ID 2 is skipped

    ASSERT_TRUE(queue->Remove(3));
    ASSERT_TRUE(!queue->Remove(3));     // a second ACK for the same message
    ASSERT_TRUE(!queue->Remove(424242));
    ASSERT_EQ(queue->Size(), 0u);
    ASSERT_TRUE(!queue->WaitOldest(&oldest, 50));   // empty: times out
    ASSERT_TRUE(!queue->WaitOldest(NULL, 0));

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
        ASSERT_TRUE(queue->WaitOldest(&oldest, 0));
        ASSERT_EQ(oldest.messageId, expected);
        ASSERT_TRUE(queue->Remove(oldest.messageId));
    }
    ASSERT_EQ(queue->Size(), 0u);
    delete queue;
    return true;
}

// ---------------------------------------------------------------------------------------------
// FakeCopy: test double for CopyMaster + Copy-QueueProc
// ---------------------------------------------------------------------------------------------

/** @brief How the fake Copy-QueueProc reacts to the first DATA frame. */
enum FakeCopyFailure
{
    FAKE_COPY_NO_FAILURE,      // ACK every DATA (unless ACKs are held)
    FAKE_COPY_CLOSE_ON_DATA,   // record the first DATA, then close the connection without an ACK
    FAKE_COPY_ERROR_ON_DATA    // record the first DATA, answer ERROR_MSG(ERR_UNKNOWN) instead of ACK, keep the connection
};

/** @brief Fake Copy side; see the comment at the top of the file. */
class FakeCopy
{
public:
    FakeCopy() : peerPort_(0), pairCount_(0), receivedCount_(0), holdAcks_(false),
        heldCount_(0), unknownAckBeforeFirst_(false), unknownAckSent_(false),
        failure_(FAKE_COPY_NO_FAILURE) {}
    FakeCopy(const FakeCopy&) = delete;
    FakeCopy& operator=(const FakeCopy&) = delete;

    ~FakeCopy()
    {
        Stop();
    }

    /** @brief Listen on COPY_MASTER_PORT and on a free port for the queue process connection. */
    bool Start()
    {
        if (!master_.Listen(COPY_MASTER_PORT) || !peerListener_.Listen(0))
        {
            return false;
        }
        peerPort_ = peerListener_.GetPort();
        return peerPort_ != 0 && masterThread_.Start(MasterMain, this) && peerThread_.Start(PeerMain, this);
    }

    /**
     * @brief Close the listeners and wait for both threads. Terminate the queue process first:
     * its broken connection is what ends the peer thread's read loop.
     */
    void Stop()
    {
        master_.Close();
        peerListener_.Close();
        if (masterThread_.IsRunning())
        {
            (void)masterThread_.Join();
        }
        if (peerThread_.IsRunning())
        {
            (void)peerThread_.Join();
        }
        peer_.Close();
    }

    /** @brief While held, DATA is recorded but not acknowledged. */
    void HoldAcks()
    {
        ScopedLock<CriticalSection> guard(lock_);
        holdAcks_ = true;
    }

    /** @brief Acknowledge everything held so far and acknowledge new DATA at once again. */
    bool ReleaseAcks()
    {
        ScopedLock<CriticalSection> guard(lock_);
        holdAcks_ = false;
        bool ok = true;
        for (uint32_t i = 0; i < heldCount_; ++i)
        {
            ok = SendAckLocked(held_[i]) && ok;
        }
        heldCount_ = 0;
        return ok;
    }

    /** @brief Send an ACK for an unknown messageId just before the first real ACK. */
    void SendUnknownAckFirst()
    {
        ScopedLock<CriticalSection> guard(lock_);
        unknownAckBeforeFirst_ = true;
    }

    /** @brief Make the fake Copy-QueueProc fail on the first DATA frame (call before the queue process pairs). */
    void FailOnFirstData(FakeCopyFailure failure)
    {
        ScopedLock<CriticalSection> guard(lock_);
        failure_ = failure;
    }

    /** @brief Send ACK(messageId) right now, e.g. a late ACK after an ERROR_MSG. */
    bool SendAckNow(uint64_t messageId)
    {
        ScopedLock<CriticalSection> guard(lock_);
        return SendAckFrame(messageId);
    }

    /** @brief Wait until at least count DATA frames arrived. */
    bool WaitForReceived(uint32_t count, DWORD timeoutMs)
    {
        ULONGLONG deadline = GetTickCount64() + timeoutMs;
        while (ReceivedCount() < count)
        {
            if (GetTickCount64() >= deadline)
            {
                return false;
            }
            Sleep(10);
        }
        return true;
    }

    uint32_t ReceivedCount()
    {
        ScopedLock<CriticalSection> guard(lock_);
        return receivedCount_;
    }

    DataBody Received(uint32_t index)
    {
        ScopedLock<CriticalSection> guard(lock_);
        return received_[index];
    }

    uint32_t PairCount()
    {
        ScopedLock<CriticalSection> guard(lock_);
        return pairCount_;
    }

private:
    static DWORD WINAPI MasterMain(LPVOID parameter)
    {
        static_cast<FakeCopy*>(parameter)->ServeMaster();
        return 0;
    }

    static DWORD WINAPI PeerMain(LPVOID parameter)
    {
        static_cast<FakeCopy*>(parameter)->ServePeer();
        return 0;
    }

    /** @brief Fake CopyMaster: answer each PAIR_HELLO with the fake Copy-QueueProc port. */
    void ServeMaster()
    {
        for (;;)
        {
            TcpConnection connection;
            if (!master_.Accept(&connection))
            {
                return;   // listener closed by Stop()
            }

            FrameHeader header;
            uint8_t body[CONNECT_BODY_SIZE];
            QueueNameBody request;
            if (!ReadFrame(&connection, &header, body, sizeof(body)) ||
                header.type != (uint8_t)MessageType::PAIR_HELLO ||
                !DeserializeQueueNameBody(body, &request))
            {
                continue;
            }

            PortBody reply;
            reply.port = peerPort_;
            uint8_t replyBytes[CONNECT_REPLY_BODY_SIZE];
            if (SerializePortBody(&reply, replyBytes) &&
                WriteFrame(&connection, (uint8_t)MessageType::PAIR_HELLO_REPLY, replyBytes, sizeof(replyBytes)))
            {
                ScopedLock<CriticalSection> guard(lock_);
                ++pairCount_;
            }
        }
    }

    /** @brief Fake Copy-QueueProc: accept the queue process, record DATA, answer ACK. */
    void ServePeer()
    {
        if (!peerListener_.Accept(&peer_))
        {
            return;
        }
        for (;;)
        {
            FrameHeader header;
            uint8_t bytes[DATA_BODY_SIZE];
            DataBody data;
            if (!ReadFrame(&peer_, &header, bytes, sizeof(bytes)) ||
                header.type != (uint8_t)MessageType::DATA || header.bodyLength != DATA_BODY_SIZE ||
                !DeserializeDataBody(bytes, &data))
            {
                return;
            }

            ScopedLock<CriticalSection> guard(lock_);
            if (receivedCount_ < FAKE_COPY_MAX_MESSAGES)
            {
                received_[receivedCount_++] = data;
            }
            if (failure_ == FAKE_COPY_CLOSE_ON_DATA)
            {
                peer_.Close();   // Copy went away before it could store and acknowledge the message
                return;
            }
            if (failure_ == FAKE_COPY_ERROR_ON_DATA)
            {
                failure_ = FAKE_COPY_NO_FAILURE;   // only the first DATA fails
                if (!SendErrorFrame(ERR_UNKNOWN))
                {
                    return;
                }
                continue;   // no ACK for this message; keep reading to see whether more DATA comes
            }
            if (holdAcks_)
            {
                if (heldCount_ < FAKE_COPY_MAX_MESSAGES)
                {
                    held_[heldCount_++] = data.messageId;
                }
            }
            else if (!SendAckLocked(data.messageId))
            {
                return;
            }
        }
    }

    /** @brief Send ACK(messageId); lock_ is held, so ACKs from two threads never interleave. */
    bool SendAckLocked(uint64_t messageId)
    {
        if (unknownAckBeforeFirst_ && !unknownAckSent_)
        {
            unknownAckSent_ = true;
            if (!SendAckFrame(424242))   // no such message: the queue process must ignore it
            {
                return false;
            }
        }
        return SendAckFrame(messageId);
    }

    bool SendErrorFrame(uint16_t errorCode)
    {
        ErrorBody error;
        error.errorCode = errorCode;
        uint8_t bytes[ERROR_BODY_SIZE];
        return SerializeErrorBody(&error, bytes) &&
               WriteFrame(&peer_, (uint8_t)MessageType::ERROR_MSG, bytes, sizeof(bytes));
    }

    bool SendAckFrame(uint64_t messageId)
    {
        AckBody ack;
        ack.messageId = messageId;
        uint8_t bytes[ACK_BODY_SIZE];
        return SerializeAckBody(&ack, bytes) &&
               WriteFrame(&peer_, (uint8_t)MessageType::ACK, bytes, sizeof(bytes));
    }

    TcpListener master_;
    TcpListener peerListener_;
    TcpConnection peer_;
    uint16_t peerPort_;
    Thread masterThread_;
    Thread peerThread_;
    CriticalSection lock_;
    uint32_t pairCount_;
    DataBody received_[FAKE_COPY_MAX_MESSAGES];
    uint32_t receivedCount_;
    bool holdAcks_;
    uint64_t held_[FAKE_COPY_MAX_MESSAGES];
    uint32_t heldCount_;
    bool unknownAckBeforeFirst_;
    bool unknownAckSent_;
    FakeCopyFailure failure_;
};

// ---------------------------------------------------------------------------------------------
// Helpers for the real OriginalQueueProc.exe
// ---------------------------------------------------------------------------------------------

/** @brief Terminates the queue process when the test returns, also after a failed ASSERT. */
struct QueueProcGuard
{
    uint32_t processId;

    QueueProcGuard() : processId(0) {}
    ~QueueProcGuard()
    {
        if (processId != 0)
        {
            TerminateById(processId);
        }
    }
    QueueProcGuard(const QueueProcGuard&) = delete;
    QueueProcGuard& operator=(const QueueProcGuard&) = delete;
};

/** @brief Start OriginalQueueProc.exe for queueName the same way OriginalMaster does. */
static bool StartQueueProc(const char* queueName, QueueProcGuard* guard, uint16_t* port)
{
    char path[MAX_PATH];
    ProcessLauncher launcher;
    return BuildSiblingPath("OriginalQueueProc.exe", path, MAX_PATH) &&
           launcher.Launch(path, queueName, QUEUE_PROC_READY_TIMEOUT_MS, &guard->processId, port);
}

/** @brief Send one DEVICE_DATA frame, the way ClientLib.SendMessage does. */
static bool SendDeviceData(TcpConnection* device, uint32_t deviceNumber, uint32_t sequence)
{
    DataBody body = MakeMeasurement(deviceNumber, sequence);
    uint8_t bytes[DATA_BODY_SIZE];
    return SerializeDataBody(&body, bytes) &&
           WriteFrame(device, (uint8_t)MessageType::DEVICE_DATA, bytes, sizeof(bytes));
}

/** @brief Check that the fake Copy received exactly IDs 1..count, in this order, each once. */
static bool ReceivedIdsAreOneToCount(FakeCopy* copy, uint32_t count)
{
    if (copy->ReceivedCount() != count)
    {
        printf("expected %u DATA frames, got %u\n", (unsigned int)count, (unsigned int)copy->ReceivedCount());
        return false;
    }
    for (uint32_t i = 0; i < count; ++i)
    {
        if (copy->Received(i).messageId != (uint64_t)i + 1)
        {
            printf("DATA #%u has messageId %llu\n", (unsigned int)i,
                (unsigned long long)copy->Received(i).messageId);
            return false;
        }
    }
    return true;
}

/** @brief NtQueryInformationThread from ntdll (no import library is needed for one call). */
typedef LONG (NTAPI* NtQueryInformationThreadFunction)(HANDLE, ULONG, PVOID, ULONG, PULONG);
/** @brief THREADINFOCLASS value that returns the thread's start address. */
#define THREAD_QUERY_WIN32_START_ADDRESS 9

/** @brief Find the address range of the process's .exe image (its first module); false on error. */
static bool GetExeImageRange(uint32_t processId, uintptr_t* base, uintptr_t* end)
{
    HANDLE snapshot = CreateToolhelp32Snapshot(TH32CS_SNAPMODULE, processId);
    if (snapshot == INVALID_HANDLE_VALUE)
    {
        return false;
    }
    MODULEENTRY32 module;
    module.dwSize = sizeof(module);
    bool ok = Module32First(snapshot, &module) != FALSE;
    if (ok)
    {
        *base = (uintptr_t)module.modBaseAddr;
        *end = *base + module.modBaseSize;
    }
    CloseHandle(snapshot);
    return ok;
}

/**
 * @brief Count the threads of a process: all of them, and those started by our own code.
 *
 * Windows adds threads of its own to every new process: the parallel DLL loader keeps about three
 * ntdll worker threads for roughly 30 s after start. They are not part of the design's thread
 * count, so a thread counts as ours only if its start address lies in the .exe image (the main
 * thread starts in the CRT entry point, CreateThread threads in our thread functions).
 * @return false on error.
 */
static bool CountThreads(uint32_t processId, uint32_t* ownThreads, uint32_t* allThreads)
{
    NtQueryInformationThreadFunction query = (NtQueryInformationThreadFunction)(void*)
        GetProcAddress(GetModuleHandleA("ntdll.dll"), "NtQueryInformationThread");
    uintptr_t imageBase = 0;
    uintptr_t imageEnd = 0;
    if (query == NULL || !GetExeImageRange(processId, &imageBase, &imageEnd))
    {
        return false;
    }

    HANDLE snapshot = CreateToolhelp32Snapshot(TH32CS_SNAPTHREAD, 0);
    if (snapshot == INVALID_HANDLE_VALUE)
    {
        return false;
    }
    *ownThreads = 0;
    *allThreads = 0;
    bool ok = true;
    THREADENTRY32 entry;
    entry.dwSize = sizeof(entry);
    if (Thread32First(snapshot, &entry))
    {
        do
        {
            if (entry.th32OwnerProcessID != processId)
            {
                continue;
            }
            ++*allThreads;
            HANDLE thread = OpenThread(THREAD_QUERY_INFORMATION, FALSE, entry.th32ThreadID);
            if (thread == NULL)
            {
                continue;   // the thread has just exited
            }
            uintptr_t startAddress = 0;
            if (query(thread, THREAD_QUERY_WIN32_START_ADDRESS, &startAddress, sizeof(startAddress), NULL) != 0)
            {
                ok = false;
            }
            else if (startAddress >= imageBase && startAddress < imageEnd)
            {
                ++*ownThreads;
            }
            CloseHandle(thread);
        } while (Thread32Next(snapshot, &entry));
    }
    CloseHandle(snapshot);
    return ok;
}

/** @brief Wait until the process has exactly expected threads of its own; returns the last count seen. */
static uint32_t WaitForOwnThreadCount(uint32_t processId, uint32_t expected, DWORD timeoutMs)
{
    ULONGLONG deadline = GetTickCount64() + timeoutMs;
    uint32_t own = 0;
    uint32_t all = 0;
    for (;;)
    {
        if (!CountThreads(processId, &own, &all))
        {
            own = 0;
        }
        if (own == expected || GetTickCount64() >= deadline)
        {
            break;
        }
        Sleep(50);
    }
    printf("  OriginalQueueProc threads: %u own (expected %u), %u in total\n",
        (unsigned int)own, (unsigned int)expected, (unsigned int)all);
    return own;
}

// ---------------------------------------------------------------------------------------------
// OriginalQueueProc.exe with the fake Copy
// ---------------------------------------------------------------------------------------------

TEST(OriginalQueueProcForwardsHundredMessages)
{
    SocketInit sockets;
    FakeCopy copy;
    ASSERT_TRUE(copy.Start());
    QueueProcGuard queueProc;   // declared after copy: terminated first, which ends the fake Copy's read loop
    uint16_t port = 0;
    ASSERT_TRUE(StartQueueProc("step3-hundred", &queueProc, &port));

    TcpConnection device;
    ASSERT_TRUE(device.Connect("127.0.0.1", port));
    for (uint32_t i = 0; i < 100; ++i)
    {
        ASSERT_TRUE(SendDeviceData(&device, 7, i));
    }

    ASSERT_TRUE(copy.WaitForReceived(100, DELIVERY_TIMEOUT_MS));
    Sleep(100);   // nothing more may arrive: every message is sent exactly once
    ASSERT_TRUE(ReceivedIdsAreOneToCount(&copy, 100));
    ASSERT_EQ(copy.PairCount(), 1u);

    // The full measurement reaches the Copy unchanged, with the ID assigned by the queue process.
    DataBody last = copy.Received(99);
    DataBody expected = MakeMeasurement(7, 99);
    ASSERT_EQ(last.deviceNumber, 7u);
    ASSERT_TRUE(last.current == expected.current);
    ASSERT_TRUE(last.voltage == expected.voltage);
    ASSERT_TRUE(last.power == expected.power);
    return true;
}

TEST(OriginalQueueProcSendsOneMessageAtATime)
{
    SocketInit sockets;
    FakeCopy copy;
    ASSERT_TRUE(copy.Start());
    copy.HoldAcks();
    copy.SendUnknownAckFirst();
    QueueProcGuard queueProc;
    uint16_t port = 0;
    ASSERT_TRUE(StartQueueProc("step3-one-at-a-time", &queueProc, &port));

    TcpConnection device;
    ASSERT_TRUE(device.Connect("127.0.0.1", port));
    for (uint32_t i = 0; i < 5; ++i)
    {
        ASSERT_TRUE(SendDeviceData(&device, 3, i));
    }

    // Without an ACK for message 1 the queue process must not send message 2.
    ASSERT_TRUE(copy.WaitForReceived(1, DELIVERY_TIMEOUT_MS));
    Sleep(500);
    ASSERT_EQ(copy.ReceivedCount(), 1u);

    // An ACK for an unknown ID (sent first) is ignored; the real ACK lets the rest through.
    ASSERT_TRUE(copy.ReleaseAcks());
    ASSERT_TRUE(copy.WaitForReceived(5, DELIVERY_TIMEOUT_MS));
    Sleep(100);
    ASSERT_TRUE(ReceivedIdsAreOneToCount(&copy, 5));
    return true;
}

#define DEVICE_THREADS 10
#define MESSAGES_PER_DEVICE 100

/** @brief One simulated device in a thread: connect and send MESSAGES_PER_DEVICE measurements. */
struct DeviceRun
{
    uint16_t port;
    uint32_t deviceNumber;
    bool ok;
};

static DWORD WINAPI DeviceThread(LPVOID parameter)
{
    DeviceRun* run = static_cast<DeviceRun*>(parameter);
    TcpConnection device;
    run->ok = device.Connect("127.0.0.1", run->port);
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
    ASSERT_TRUE(copy.WaitForReceived(total, DELIVERY_TIMEOUT_MS));
    Sleep(100);
    ASSERT_TRUE(ReceivedIdsAreOneToCount(&copy, total));   // no loss, no duplicate, increasing IDs

    uint32_t perDevice[DEVICE_THREADS];
    memset(perDevice, 0, sizeof(perDevice));
    for (uint32_t i = 0; i < total; ++i)
    {
        uint32_t device = copy.Received(i).deviceNumber - 100;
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
    SocketInit sockets;
    FakeCopy copy;   // not started yet: the Copy side is down when the queue process starts
    QueueProcGuard queueProc;
    uint16_t port = 0;
    ASSERT_TRUE(StartQueueProc("step3-late-copy", &queueProc, &port));

    TcpConnection device;
    ASSERT_TRUE(device.Connect("127.0.0.1", port));   // devices are accepted while pairing is retried
    for (uint32_t i = 0; i < 5; ++i)
    {
        ASSERT_TRUE(SendDeviceData(&device, 4, i));
    }
    Sleep(800);   // more than one pairing attempt fails meanwhile

    ASSERT_TRUE(copy.Start());
    ASSERT_TRUE(copy.WaitForReceived(5, DELIVERY_TIMEOUT_MS));
    Sleep(100);
    ASSERT_TRUE(ReceivedIdsAreOneToCount(&copy, 5));   // the queued messages were kept, not dropped
    ASSERT_EQ(copy.PairCount(), 1u);
    return true;
}

/** @brief Connect a new device and send one measurement: proves the queue process still serves devices. */
static bool DeviceCanStillSend(uint16_t port)
{
    TcpConnection device;
    return device.Connect("127.0.0.1", port) && SendDeviceData(&device, 9, 0);
}

TEST(OriginalQueueProcStopsWhenCopyClosesConnection)
{
    SocketInit sockets;
    FakeCopy copy;
    copy.FailOnFirstData(FAKE_COPY_CLOSE_ON_DATA);
    ASSERT_TRUE(copy.Start());
    QueueProcGuard queueProc;
    uint16_t port = 0;
    ASSERT_TRUE(StartQueueProc("step3-copy-closes", &queueProc, &port));

    TcpConnection device;
    ASSERT_TRUE(device.Connect("127.0.0.1", port));
    for (uint32_t i = 0; i < 5; ++i)
    {
        ASSERT_TRUE(SendDeviceData(&device, 5, i));
    }

    // The Copy closes the connection after DATA 1 without an ACK. Message 1 is never acknowledged,
    // so it stays pending; no further DATA is sent and, in Step 3, there is no second pairing.
    ASSERT_TRUE(copy.WaitForReceived(1, DELIVERY_TIMEOUT_MS));
    Sleep(1000);   // longer than two pairing retries
    ASSERT_EQ(copy.ReceivedCount(), 1u);
    ASSERT_EQ(copy.Received(0).messageId, 1u);
    ASSERT_EQ(copy.PairCount(), 1u);

    // The process survives the broken connection and still accepts devices.
    ASSERT_TRUE(DeviceCanStillSend(port));
    ASSERT_TRUE(SendDeviceData(&device, 5, 5));
    return true;
}

TEST(OriginalQueueProcTreatsCopyErrorAsBrokenConnection)
{
    SocketInit sockets;
    FakeCopy copy;
    copy.FailOnFirstData(FAKE_COPY_ERROR_ON_DATA);
    ASSERT_TRUE(copy.Start());
    QueueProcGuard queueProc;
    uint16_t port = 0;
    ASSERT_TRUE(StartQueueProc("step3-copy-error", &queueProc, &port));

    TcpConnection device;
    ASSERT_TRUE(device.Connect("127.0.0.1", port));
    for (uint32_t i = 0; i < 5; ++i)
    {
        ASSERT_TRUE(SendDeviceData(&device, 6, i));
    }

    // The Copy answers DATA 1 with ERROR_MSG instead of ACK and keeps the connection open.
    ASSERT_TRUE(copy.WaitForReceived(1, DELIVERY_TIMEOUT_MS));
    Sleep(300);

    // After an ERROR_MSG the queue process must treat the connection as broken and stop reading it.
    // A late ACK for message 1 therefore changes nothing: if the ERROR_MSG were only logged, this ACK
    // would be accepted and DATA 2 would follow.
    ASSERT_TRUE(copy.SendAckNow(1));
    Sleep(1000);
    ASSERT_EQ(copy.ReceivedCount(), 1u);
    ASSERT_EQ(copy.PairCount(), 1u);
    ASSERT_TRUE(DeviceCanStillSend(port));
    return true;
}

TEST(OriginalQueueProcRejectsInvalidDeviceFrames)
{
    SocketInit sockets;
    QueueProcGuard queueProc;
    uint16_t port = 0;
    ASSERT_TRUE(StartQueueProc("step3-bad-frames", &queueProc, &port));

    // A DATA frame is for Copy only; a device must send DEVICE_DATA.
    TcpConnection device;
    ASSERT_TRUE(device.Connect("127.0.0.1", port));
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
    ASSERT_TRUE(second.Connect("127.0.0.1", port));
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
    SocketInit sockets;
    QueueProcGuard queueProc;
    uint16_t port = 0;
    ASSERT_TRUE(StartQueueProc("step3-threads", &queueProc, &port));

    // No device: accept (main thread), sender and ACK. Windows' own loader threads are not counted.
    ASSERT_EQ(WaitForOwnThreadCount(queueProc.processId, 3, 5000), 3u);

    TcpConnection devices[THREAD_TEST_DEVICES];
    for (uint32_t i = 0; i < THREAD_TEST_DEVICES; ++i)
    {
        ASSERT_TRUE(devices[i].Connect("127.0.0.1", port));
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
    ASSERT_TRUE(copy.WaitForReceived(100, DELIVERY_TIMEOUT_MS));
    Sleep(100);
    ASSERT_TRUE(ReceivedIdsAreOneToCount(&copy, 100));
    ASSERT_EQ(copy.Received(0).deviceNumber, 42u);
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
