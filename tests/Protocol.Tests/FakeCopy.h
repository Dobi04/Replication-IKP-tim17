#pragma once

// FakeCopy: test double for Member B's CopyMaster + Copy-QueueProc (they do not exist yet).
//
// A fake CopyMaster on COPY_MASTER_PORT (6000) answers every PAIR_HELLO with the port of a fake
// Copy-QueueProc. The fake Copy-QueueProc accepts one queue-process connection at a time (a session)
// and accepts again after it ends, so it supports reconnects and restarts of the queue process.
// For every DATA frame it behaves like the real Copy must (contract sections 10 and 13.4):
// a new messageId is "stored" and acknowledged; a duplicate is not stored again but acknowledged,
// because the earlier copy is already stored. It counts duplicates, and in particular duplicates of
// messages it had already acknowledged ("bad duplicates": the Original must only resend messages
// whose ACK it has not processed).
//
// Faults (one-shot, armed with FailAtData) make the Original's connection break in a controlled way.
// Each keeps every ACK the fake sent before the fault readable by the Original, so the bad-duplicate
// count stays exact:
//   FAKE_COPY_CLOSE  - stop acknowledging; once the Original's window is full (it cannot send more),
//                      close the connection (nothing unread, so the close is a FIN, not a reset).
//   FAKE_COPY_ERROR  - answer that DATA with ERROR_MSG(ERR_UNKNOWN), stop acknowledging in this session,
//                      keep reading until the Original closes.
//   FAKE_COPY_SILENT - stop acknowledging in this session and keep reading (the Original's ACK timeout).

#include "Common/Protocol.h"
#include "Common/Sync.h"
#include "Net/TcpConnection.h"
#include "Net/TcpListener.h"

#include <stdint.h>

/** @brief Highest messageId the fake can store. */
#define FAKE_COPY_MAX_ID 16384
/** @brief Most DATA frames (including duplicates) the fake records. */
#define FAKE_COPY_MAX_FRAMES 32768
/** @brief Most sessions whose first frame index is recorded. */
#define FAKE_COPY_MAX_SESSIONS 64

/** @brief Fault the fake Copy-QueueProc injects at one DATA frame. */
enum FakeCopyFault
{
    FAKE_COPY_NO_FAULT,
    FAKE_COPY_CLOSE,
    FAKE_COPY_ERROR,
    FAKE_COPY_SILENT
};

/** @brief Fake Copy side; see the comment at the top of the file. Allocate it with new (large tables). */
class FakeCopy
{
public:
    FakeCopy();
    ~FakeCopy();
    FakeCopy(const FakeCopy&) = delete;
    FakeCopy& operator=(const FakeCopy&) = delete;

    /** @brief Listen on COPY_MASTER_PORT and on a free port for the queue process; false on error. */
    bool Start();
    /** @brief Close the listeners, end the current session and wait for both threads. */
    void Stop();

    /** @brief While held, DATA is stored but not acknowledged. */
    void HoldAcks();
    /** @brief Start holding ACKs once this many distinct messages are stored. */
    void HoldAcksAfterUnique(uint32_t uniqueCount);
    /**
     * @brief Acknowledge everything held in the current session (in arrival order, or reversed) and
     * acknowledge new DATA at once again. Held ACKs of an ended session are dropped with it.
     */
    bool ReleaseAcks(bool reverse);
    /** @brief Send an ACK for an unknown messageId just before the first real ACK. */
    void SendUnknownAckFirst();
    /** @brief Send every ACK twice (the second one is a duplicate the Original must ignore). */
    void SendEveryAckTwice();
    /** @brief Inject a fault at the frameNumber-th DATA frame counted over all sessions (1-based). */
    void FailAtData(uint32_t frameNumber, FakeCopyFault fault);
    /** @brief Send ACK(messageId) on the current session right now; false without a session. */
    bool SendAckNow(uint64_t messageId);

    /** @brief Wait until at least count distinct messages are stored. */
    bool WaitForUnique(uint32_t count, DWORD timeoutMs);
    /** @brief Wait until at least count DATA frames (duplicates included) arrived. */
    bool WaitForFrames(uint32_t count, DWORD timeoutMs);
    /** @brief Wait until at least count sessions have started. */
    bool WaitForSessions(uint32_t count, DWORD timeoutMs);

    /** @brief DATA frames received, duplicates included. */
    uint32_t FrameCount();
    /** @brief The index-th DATA frame in arrival order. */
    DataBody Frame(uint32_t index);
    /** @brief Distinct messages stored. */
    uint32_t UniqueCount();
    /** @brief Return true if messageId is stored; copies it into body (may be NULL). */
    bool Stored(uint64_t messageId, DataBody* body);
    /** @brief DATA frames for a messageId that was already stored. */
    uint32_t DuplicateCount();
    /** @brief Duplicates of a message the fake had already acknowledged (must stay 0). */
    uint32_t BadDuplicateCount();
    /** @brief Distinct messages acknowledged at least once. */
    uint32_t AckedCount();
    /** @brief DATA frames with messageId 0 or above FAKE_COPY_MAX_ID (must stay 0). */
    uint32_t InvalidCount();
    /** @brief PAIR_HELLO requests answered. */
    uint32_t PairCount();
    /** @brief Queue-process connections accepted. */
    uint32_t SessionCount();
    /** @brief Index of the first DATA frame of a session (0-based session number). */
    uint32_t SessionFirstFrame(uint32_t session);

private:
    /** @brief Behavior of the current session after a fault. */
    enum SessionMode
    {
        SESSION_NORMAL,
        SESSION_CLOSE_WHEN_WINDOW_FULL,
        SESSION_NO_ACKS
    };

    static DWORD WINAPI MasterMain(LPVOID parameter);
    static DWORD WINAPI PeerMain(LPVOID parameter);
    void ServeMaster();
    void ServePeer();
    /** @brief Read DATA frames of one session until it ends. */
    void ServeSession(TcpConnection* connection);
    /** @brief Handle one DATA frame; false if the session must end. Caller holds lock_. */
    bool HandleDataLocked(const DataBody& data);
    /** @brief Send ACK(messageId) (twice if requested) and count it. Caller holds lock_. */
    bool SendAckLocked(uint64_t messageId);
    bool SendAckFrameLocked(uint64_t messageId);
    bool SendErrorFrameLocked(uint16_t errorCode);
    /** @brief Poll until counter() >= count. */
    bool WaitFor(uint32_t (FakeCopy::*counter)(), uint32_t count, DWORD timeoutMs);

    TcpListener master_;
    TcpListener peerListener_;
    uint16_t peerPort_;
    Thread masterThread_;
    Thread peerThread_;
    CriticalSection lock_;           // protects everything below

    TcpConnection* peer_;            // current session (owned by the peer thread), NULL between sessions
    DataBody* frames_;               // FAKE_COPY_MAX_FRAMES, malloc
    uint32_t frameCount_;
    uint32_t totalFrames_;           // also counts frames beyond FAKE_COPY_MAX_FRAMES
    DataBody* stored_;               // FAKE_COPY_MAX_ID + 1, indexed by messageId, malloc
    uint8_t* storedFlag_;            // FAKE_COPY_MAX_ID + 1
    uint8_t* ackedFlag_;             // FAKE_COPY_MAX_ID + 1
    uint32_t uniqueCount_;
    uint32_t ackedCount_;
    uint32_t duplicateCount_;
    uint32_t badDuplicateCount_;
    uint32_t invalidCount_;
    uint64_t* held_;                 // FAKE_COPY_MAX_FRAMES, malloc
    uint32_t heldCount_;
    bool holdAcks_;
    uint32_t holdAfterUnique_;       // 0 = off
    bool unknownAckFirst_;
    bool unknownAckSent_;
    bool ackTwice_;
    uint32_t faultFrame_;            // 0 = no fault armed
    FakeCopyFault fault_;
    SessionMode sessionMode_;
    uint32_t sessionFrames_;         // DATA frames in the current session
    uint32_t sessionAcks_;           // DATA frames acknowledged in the current session
    uint32_t pairCount_;
    uint32_t sessionCount_;
    uint32_t sessionFirstFrame_[FAKE_COPY_MAX_SESSIONS];
};
