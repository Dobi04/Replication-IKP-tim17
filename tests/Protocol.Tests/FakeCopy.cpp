#include "FakeCopy.h"

#include "Common/Constants.h"
#include "Common/MessageTypes.h"
#include "Net/FrameIO.h"

#include <stdlib.h>
#include <string.h>

/** @brief messageId of the ACK sent by SendUnknownAckFirst; never assigned in these tests. */
#define FAKE_COPY_UNKNOWN_ID 424242
/** @brief Room for the largest RESPONSE body. */
#define FAKE_COPY_PACKET_CAPACITY (RESPONSE_HEADER_SIZE + INTEGRITY_PACKET_MAX_RECORDS * DATA_BODY_SIZE)

FakeCopy::FakeCopy()
    : peerPort_(0),
      peer_(NULL),
      frames_((DataBody*)calloc(FAKE_COPY_MAX_FRAMES, sizeof(DataBody))),
      frameCount_(0),
      totalFrames_(0),
      stored_((DataBody*)calloc(FAKE_COPY_MAX_ID + 1, sizeof(DataBody))),
      storedFlag_((uint8_t*)calloc(FAKE_COPY_MAX_ID + 1, 1)),
      ackedFlag_((uint8_t*)calloc(FAKE_COPY_MAX_ID + 1, 1)),
      uniqueCount_(0),
      ackedCount_(0),
      duplicateCount_(0),
      badDuplicateCount_(0),
      invalidCount_(0),
      held_((uint64_t*)calloc(FAKE_COPY_MAX_FRAMES, sizeof(uint64_t))),
      heldCount_(0),
      holdAcks_(false),
      holdAfterUnique_(0),
      unknownAckFirst_(false),
      unknownAckSent_(false),
      ackTwice_(false),
      faultFrame_(0),
      fault_(FAKE_COPY_NO_FAULT),
      sessionMode_(SESSION_NORMAL),
      sessionFrames_(0),
      sessionAcks_(0),
      packet_((uint8_t*)calloc(FAKE_COPY_PACKET_CAPACITY, 1)),
      packetDelay_(0),
      holdResponses_(false),
      responseHeld_(false),
      faultPacket_(0),
      packetFault_(FAKE_RESPONSE_NO_FAULT),
      getMessagesCount_(0),
      getMessagesCounter_(0),
      packetCount_(0),
      answerCount_(0),
      pairCount_(0),
      sessionCount_(0)
{
    memset(sessionFirstFrame_, 0, sizeof(sessionFirstFrame_));
}

FakeCopy::~FakeCopy()
{
    Stop();
    free(frames_);
    free(stored_);
    free(storedFlag_);
    free(ackedFlag_);
    free(held_);
    free(packet_);
}

bool FakeCopy::Start()
{
    if (frames_ == NULL || stored_ == NULL || storedFlag_ == NULL || ackedFlag_ == NULL || held_ == NULL ||
        packet_ == NULL)
    {
        return false;
    }
    if (!master_.Listen(COPY_MASTER_PORT) || !peerListener_.Listen(0))
    {
        return false;
    }
    peerPort_ = peerListener_.GetPort();
    return peerPort_ != 0 && masterThread_.Start(MasterMain, this) && peerThread_.Start(PeerMain, this);
}

void FakeCopy::Stop()
{
    master_.Close();
    peerListener_.Close();
    {
        // End a session whose queue process is still running; the peer thread then sees the
        // closed listener and returns.
        ScopedLock<CriticalSection> guard(lock_);
        if (peer_ != NULL)
        {
            (void)peer_->Shutdown();
        }
    }
    if (masterThread_.IsRunning())
    {
        (void)masterThread_.Join();
    }
    if (peerThread_.IsRunning())
    {
        (void)peerThread_.Join();
    }
}

void FakeCopy::HoldAcks()
{
    ScopedLock<CriticalSection> guard(lock_);
    holdAcks_ = true;
}

void FakeCopy::HoldAcksAfterUnique(uint32_t uniqueCount)
{
    ScopedLock<CriticalSection> guard(lock_);
    holdAfterUnique_ = uniqueCount;
}

bool FakeCopy::ReleaseAcks(bool reverse)
{
    ScopedLock<CriticalSection> guard(lock_);
    holdAcks_ = false;
    holdAfterUnique_ = 0;
    bool ok = true;
    for (uint32_t i = 0; i < heldCount_; ++i)
    {
        uint64_t id = reverse ? held_[heldCount_ - 1 - i] : held_[i];
        ok = SendAckLocked(id) && ok;
    }
    heldCount_ = 0;
    return ok;
}

void FakeCopy::SendUnknownAckFirst()
{
    ScopedLock<CriticalSection> guard(lock_);
    unknownAckFirst_ = true;
}

void FakeCopy::SendEveryAckTwice()
{
    ScopedLock<CriticalSection> guard(lock_);
    ackTwice_ = true;
}

void FakeCopy::FailAtData(uint32_t frameNumber, FakeCopyFault fault)
{
    ScopedLock<CriticalSection> guard(lock_);
    faultFrame_ = frameNumber;
    fault_ = fault;
}

bool FakeCopy::SendAckNow(uint64_t messageId)
{
    ScopedLock<CriticalSection> guard(lock_);
    return SendAckFrameLocked(messageId);
}

bool FakeCopy::WaitFor(uint32_t (FakeCopy::*counter)(), uint32_t count, DWORD timeoutMs)
{
    ULONGLONG deadline = GetTickCount64() + timeoutMs;
    while ((this->*counter)() < count)
    {
        if (GetTickCount64() >= deadline)
        {
            return false;
        }
        Sleep(10);
    }
    return true;
}

DataBody FakeCopy::PreloadedMessage(uint64_t messageId)
{
    DataBody body;
    body.messageId = messageId;
    body.deviceNumber = (uint32_t)(messageId % 97);
    body.current = 0.5f * (float)messageId;
    body.voltage = 229.75f;
    body.power = 0.25f * (float)messageId;
    return body;
}

bool FakeCopy::Preload(uint64_t firstId, uint32_t count)
{
    ScopedLock<CriticalSection> guard(lock_);
    if (firstId == 0 || firstId + count - 1 > FAKE_COPY_MAX_ID || storedFlag_ == NULL || stored_ == NULL ||
        ackedFlag_ == NULL)
    {
        return false;
    }
    for (uint32_t i = 0; i < count; ++i)
    {
        stored_[firstId + i] = PreloadedMessage(firstId + i);
        storedFlag_[firstId + i] = 1;
        ackedFlag_[firstId + i] = 1;
    }
    return true;
}

void FakeCopy::SetPacketDelay(DWORD delayMs)
{
    ScopedLock<CriticalSection> guard(lock_);
    packetDelay_ = delayMs;
}

void FakeCopy::HoldResponses()
{
    ScopedLock<CriticalSection> guard(lock_);
    holdResponses_ = true;
}

bool FakeCopy::ReleaseResponses(bool keepHolding)
{
    {
        ScopedLock<CriticalSection> guard(lock_);
        holdResponses_ = keepHolding;
        if (!responseHeld_)
        {
            return false;
        }
        responseHeld_ = false;
    }
    if (SendResponses())
    {
        return true;
    }
    ScopedLock<CriticalSection> guard(lock_);
    if (peer_ != NULL)
    {
        (void)peer_->Shutdown();   // the peer thread then ends the session
    }
    return false;
}

void FakeCopy::FailAtPacket(uint32_t packetNumber, FakeResponseFault fault)
{
    ScopedLock<CriticalSection> guard(lock_);
    faultPacket_ = packetNumber;
    packetFault_ = fault;
}

uint32_t FakeCopy::GetMessagesCount()
{
    ScopedLock<CriticalSection> guard(lock_);
    return getMessagesCount_;
}

LONGLONG FakeCopy::LastGetMessagesCounter()
{
    ScopedLock<CriticalSection> guard(lock_);
    return getMessagesCounter_;
}

uint32_t FakeCopy::PacketCount()
{
    ScopedLock<CriticalSection> guard(lock_);
    return packetCount_;
}

uint32_t FakeCopy::AnswerCount()
{
    ScopedLock<CriticalSection> guard(lock_);
    return answerCount_;
}

bool FakeCopy::WaitForGetMessages(uint32_t count, DWORD timeoutMs)
{
    return WaitFor(&FakeCopy::GetMessagesCount, count, timeoutMs);
}

bool FakeCopy::WaitForPackets(uint32_t count, DWORD timeoutMs)
{
    return WaitFor(&FakeCopy::PacketCount, count, timeoutMs);
}

bool FakeCopy::SendPacketLocked(uint16_t count, uint8_t isLast, uint32_t bodyLength)
{
    // Not SerializeResponseHeader: it would refuse the invalid headers some tests need.
    packet_[0] = (uint8_t)(count >> 8);
    packet_[1] = (uint8_t)(count & 0xFF);
    packet_[2] = isLast;
    return peer_ != NULL && WriteFrame(peer_, (uint8_t)MessageType::RESPONSE, packet_, bodyLength);
}

bool FakeCopy::SendResponses()
{
    uint32_t remaining = 0;
    uint64_t lastId = 0;   // messages stored after the request are not part of the answer
    DWORD delay = 0;
    uint32_t faultPacket = 0;
    FakeResponseFault fault = FAKE_RESPONSE_NO_FAULT;
    {
        ScopedLock<CriticalSection> guard(lock_);
        for (uint64_t id = 1; id <= FAKE_COPY_MAX_ID; ++id)
        {
            if (storedFlag_[id])
            {
                ++remaining;
                lastId = id;
            }
        }
        delay = packetDelay_;
        faultPacket = faultPacket_;
        fault = packetFault_;
        faultPacket_ = 0;   // one-shot
        packetFault_ = FAKE_RESPONSE_NO_FAULT;
    }

    uint64_t nextId = 1;
    for (uint32_t number = 1; ; ++number)
    {
        if (number > 1 && delay > 0)
        {
            Sleep(delay);   // outside lock_, so ACKs can be sent between two packets
        }

        ScopedLock<CriticalSection> guard(lock_);
        uint32_t count = 0;
        while (nextId <= lastId && count < INTEGRITY_PACKET_MAX_RECORDS)
        {
            if (storedFlag_[nextId])
            {
                if (!SerializeDataBody(&stored_[nextId], packet_ + RESPONSE_HEADER_SIZE + count * DATA_BODY_SIZE))
                {
                    return false;
                }
                ++count;
            }
            ++nextId;
        }
        remaining -= count;
        uint8_t isLast = remaining == 0 ? 1 : 0;
        uint32_t length = RESPONSE_HEADER_SIZE + count * DATA_BODY_SIZE;

        if (number == faultPacket && fault == FAKE_RESPONSE_DROP)
        {
            return false;
        }
        // After an invalid packet keep the session: the Original must be the one that closes it.
        if (number == faultPacket && fault == FAKE_RESPONSE_COUNT_TOO_BIG)
        {
            return SendPacketLocked(INTEGRITY_PACKET_MAX_RECORDS + 1, isLast, FAKE_COPY_PACKET_CAPACITY);
        }
        if (number == faultPacket && fault == FAKE_RESPONSE_WRONG_LENGTH)
        {
            return SendPacketLocked((uint16_t)count, isLast, length - 1);
        }
        if (number == faultPacket && fault == FAKE_RESPONSE_BAD_LAST_VALUE)
        {
            return SendPacketLocked((uint16_t)count, 2, length);
        }

        if (!SendPacketLocked((uint16_t)count, isLast, length))
        {
            return false;
        }
        ++packetCount_;
        if (isLast)
        {
            ++answerCount_;
            return fault != FAKE_RESPONSE_LAST_TWICE || SendPacketLocked((uint16_t)count, isLast, length);
        }
    }
}

bool FakeCopy::WaitForUnique(uint32_t count, DWORD timeoutMs)
{
    return WaitFor(&FakeCopy::UniqueCount, count, timeoutMs);
}

bool FakeCopy::WaitForFrames(uint32_t count, DWORD timeoutMs)
{
    return WaitFor(&FakeCopy::FrameCount, count, timeoutMs);
}

bool FakeCopy::WaitForSessions(uint32_t count, DWORD timeoutMs)
{
    return WaitFor(&FakeCopy::SessionCount, count, timeoutMs);
}

bool FakeCopy::WaitForSessionEnd(DWORD timeoutMs)
{
    ULONGLONG deadline = GetTickCount64() + timeoutMs;
    for (;;)
    {
        {
            ScopedLock<CriticalSection> guard(lock_);
            if (peer_ == NULL)
            {
                return true;
            }
        }
        if (GetTickCount64() >= deadline)
        {
            return false;
        }
        Sleep(10);
    }
}

uint32_t FakeCopy::FrameCount()
{
    ScopedLock<CriticalSection> guard(lock_);
    return frameCount_;
}

DataBody FakeCopy::Frame(uint32_t index)
{
    ScopedLock<CriticalSection> guard(lock_);
    DataBody empty;
    memset(&empty, 0, sizeof(empty));
    return index < frameCount_ ? frames_[index] : empty;
}

uint32_t FakeCopy::UniqueCount()
{
    ScopedLock<CriticalSection> guard(lock_);
    return uniqueCount_;
}

bool FakeCopy::Stored(uint64_t messageId, DataBody* body)
{
    ScopedLock<CriticalSection> guard(lock_);
    if (messageId == 0 || messageId > FAKE_COPY_MAX_ID || !storedFlag_[messageId])
    {
        return false;
    }
    if (body != NULL)
    {
        *body = stored_[messageId];
    }
    return true;
}

uint32_t FakeCopy::DuplicateCount()
{
    ScopedLock<CriticalSection> guard(lock_);
    return duplicateCount_;
}

uint32_t FakeCopy::BadDuplicateCount()
{
    ScopedLock<CriticalSection> guard(lock_);
    return badDuplicateCount_;
}

uint32_t FakeCopy::AckedCount()
{
    ScopedLock<CriticalSection> guard(lock_);
    return ackedCount_;
}

uint32_t FakeCopy::InvalidCount()
{
    ScopedLock<CriticalSection> guard(lock_);
    return invalidCount_;
}

uint32_t FakeCopy::PairCount()
{
    ScopedLock<CriticalSection> guard(lock_);
    return pairCount_;
}

uint32_t FakeCopy::SessionCount()
{
    ScopedLock<CriticalSection> guard(lock_);
    return sessionCount_;
}

uint32_t FakeCopy::SessionFirstFrame(uint32_t session)
{
    ScopedLock<CriticalSection> guard(lock_);
    return session < FAKE_COPY_MAX_SESSIONS ? sessionFirstFrame_[session] : 0;
}

DWORD WINAPI FakeCopy::MasterMain(LPVOID parameter)
{
    static_cast<FakeCopy*>(parameter)->ServeMaster();
    return 0;
}

DWORD WINAPI FakeCopy::PeerMain(LPVOID parameter)
{
    static_cast<FakeCopy*>(parameter)->ServePeer();
    return 0;
}

void FakeCopy::ServeMaster()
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

void FakeCopy::ServePeer()
{
    for (;;)
    {
        TcpConnection* connection = new TcpConnection();   // deleted below when the session ends
        if (!peerListener_.Accept(connection))
        {
            delete connection;
            return;   // listener closed by Stop()
        }
        {
            ScopedLock<CriticalSection> guard(lock_);
            peer_ = connection;
            sessionMode_ = SESSION_NORMAL;
            sessionFrames_ = 0;
            sessionAcks_ = 0;
            if (sessionCount_ < FAKE_COPY_MAX_SESSIONS)
            {
                sessionFirstFrame_[sessionCount_] = frameCount_;
            }
            ++sessionCount_;
        }

        ServeSession(connection);

        {
            ScopedLock<CriticalSection> guard(lock_);
            peer_ = NULL;
            responseHeld_ = false;
            heldCount_ = 0;   // held ACKs belong to the ended connection
        }
        delete connection;    // closes the socket
    }
}

void FakeCopy::ServeSession(TcpConnection* connection)
{
    for (;;)
    {
        FrameHeader header;
        uint8_t bytes[DATA_BODY_SIZE];
        DataBody data;
        // Only this thread reads; ACKs are written under lock_ by this or the test thread.
        if (!ReadFrame(connection, &header, bytes, sizeof(bytes)))
        {
            return;
        }
        if (header.type == (uint8_t)MessageType::GET_MESSAGES && header.bodyLength == 0)
        {
            bool held = false;
            {
                ScopedLock<CriticalSection> guard(lock_);
                ++getMessagesCount_;
                LARGE_INTEGER now;
                getMessagesCounter_ = QueryPerformanceCounter(&now) ? now.QuadPart : 0;
                held = holdResponses_;
                responseHeld_ = held;
            }
            if (!held && !SendResponses())
            {
                return;
            }
            continue;
        }
        if (header.type != (uint8_t)MessageType::DATA || header.bodyLength != DATA_BODY_SIZE ||
            !DeserializeDataBody(bytes, &data))
        {
            return;
        }

        ScopedLock<CriticalSection> guard(lock_);
        if (!HandleDataLocked(data))
        {
            return;
        }
    }
}

bool FakeCopy::HandleDataLocked(const DataBody& data)
{
    if (frameCount_ < FAKE_COPY_MAX_FRAMES)
    {
        frames_[frameCount_++] = data;
    }
    ++totalFrames_;
    ++sessionFrames_;

    uint64_t id = data.messageId;
    if (id == 0 || id > FAKE_COPY_MAX_ID)
    {
        ++invalidCount_;
        return false;   // a real Copy would answer ERROR_MSG; for the tests this is a failure
    }

    // Store a new message; a duplicate is not stored again (contract 10).
    if (storedFlag_[id])
    {
        ++duplicateCount_;
        if (ackedFlag_[id])
        {
            ++badDuplicateCount_;   // the Original resent a message whose ACK it had received
        }
    }
    else
    {
        stored_[id] = data;
        storedFlag_[id] = 1;
        ++uniqueCount_;
        if (holdAfterUnique_ != 0 && uniqueCount_ >= holdAfterUnique_)
        {
            holdAcks_ = true;
            holdAfterUnique_ = 0;
        }
    }

    if (faultFrame_ != 0 && totalFrames_ == faultFrame_)
    {
        faultFrame_ = 0;   // one-shot
        if (fault_ == FAKE_COPY_CLOSE)
        {
            sessionMode_ = SESSION_CLOSE_WHEN_WINDOW_FULL;
        }
        else if (fault_ == FAKE_COPY_ERROR)
        {
            sessionMode_ = SESSION_NO_ACKS;
            if (!SendErrorFrameLocked(ERR_UNKNOWN))
            {
                return false;
            }
        }
        else if (fault_ == FAKE_COPY_SILENT)
        {
            sessionMode_ = SESSION_NO_ACKS;
        }
    }

    if (sessionMode_ == SESSION_NORMAL)
    {
        if (holdAcks_)
        {
            if (heldCount_ < FAKE_COPY_MAX_FRAMES)
            {
                held_[heldCount_++] = id;
            }
        }
        else if (!SendAckLocked(id))
        {
            return false;
        }
    }

    if (sessionMode_ == SESSION_CLOSE_WHEN_WINDOW_FULL && sessionFrames_ - sessionAcks_ >= SEND_WINDOW_SIZE)
    {
        // The Original has a full window without ACKs and sends nothing more: closing now leaves
        // nothing unread, so the Original reads every earlier ACK before the end of the stream.
        return false;
    }
    return true;
}

bool FakeCopy::SendAckLocked(uint64_t messageId)
{
    if (unknownAckFirst_ && !unknownAckSent_)
    {
        unknownAckSent_ = true;
        if (!SendAckFrameLocked(FAKE_COPY_UNKNOWN_ID))   // no such message: the Original must ignore it
        {
            return false;
        }
    }
    if (!SendAckFrameLocked(messageId) || (ackTwice_ && !SendAckFrameLocked(messageId)))
    {
        return false;
    }
    ++sessionAcks_;
    if (messageId != 0 && messageId <= FAKE_COPY_MAX_ID && !ackedFlag_[messageId])
    {
        ackedFlag_[messageId] = 1;
        ++ackedCount_;
    }
    return true;
}

bool FakeCopy::SendAckFrameLocked(uint64_t messageId)
{
    if (peer_ == NULL)
    {
        return false;
    }
    AckBody ack;
    ack.messageId = messageId;
    uint8_t bytes[ACK_BODY_SIZE];
    return SerializeAckBody(&ack, bytes) &&
           WriteFrame(peer_, (uint8_t)MessageType::ACK, bytes, sizeof(bytes));
}

bool FakeCopy::SendErrorFrameLocked(uint16_t errorCode)
{
    if (peer_ == NULL)
    {
        return false;
    }
    ErrorBody error;
    error.errorCode = errorCode;
    uint8_t bytes[ERROR_BODY_SIZE];
    return SerializeErrorBody(&error, bytes) &&
           WriteFrame(peer_, (uint8_t)MessageType::ERROR_MSG, bytes, sizeof(bytes));
}
