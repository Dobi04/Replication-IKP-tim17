#include "GetMessagesRelay.h"

#include <string.h>

GetMessagesRelay::GetMessagesRelay()
    : state_(TRANSFER_IDLE),
      linkUp_(false),
      stopped_(false),
      request_(NULL),
      lastActivity_(0),
      idle_(true, true),
      slotFree_(false, false)
{
}

void GetMessagesRelay::SetStateLocked(TransferState state)
{
    state_ = state;
    if (state == TRANSFER_IDLE || stopped_)
    {
        (void)idle_.Set();
    }
    else
    {
        (void)idle_.Reset();
    }
}

void GetMessagesRelay::FailRequestLocked(RelayStatus failure)
{
    if (request_ != NULL)
    {
        request_->failure = failure;
        (void)request_->changed.Set();
        request_ = NULL;   // never touched again: the worker may free it
    }
}

RelayStatus GetMessagesRelay::Request(RelayRequest* request)
{
    for (;;)
    {
        {
            ScopedLock<CriticalSection> guard(lock_);
            if (stopped_)
            {
                return RELAY_STOPPED;
            }
            if (!linkUp_)
            {
                return RELAY_PEER_UNAVAILABLE;
            }
            if (state_ == TRANSFER_IDLE)
            {
                request_ = request;
                SetStateLocked(TRANSFER_REQUESTED);
                return RELAY_OK;
            }
        }
        // LinkDown and Stop also set idle_, so a waiting worker sees a broken link or the shutdown at once.
        if (idle_.Wait(INFINITE) != WAIT_OBJECT_0)
        {
            return RELAY_WAIT_FAILED;
        }
    }
}

RelayStatus GetMessagesRelay::Next(RelayRequest* request)
{
    for (;;)
    {
        {
            ScopedLock<CriticalSection> guard(lock_);
            if (request->full)
            {
                return RELAY_OK;
            }
            if (request->failure != RELAY_OK)
            {
                return request->failure;
            }
        }
        // Every transfer ends with a packet or a failure: the sender's RESPONSE timeout,
        // LinkDown and Stop see to it.
        if (request->changed.Wait(INFINITE) != WAIT_OBJECT_0)
        {
            return RELAY_WAIT_FAILED;
        }
    }
}

void GetMessagesRelay::Release(RelayRequest* request)
{
    ScopedLock<CriticalSection> guard(lock_);
    request->full = false;
    if (request_ == request)
    {
        (void)slotFree_.Set();   // the ACK thread may be waiting with the next packet
    }
}

void GetMessagesRelay::Cancel(RelayRequest* request)
{
    ScopedLock<CriticalSection> guard(lock_);
    if (request_ != request)
    {
        return;   // already finished or failed
    }
    request_ = NULL;
    if (state_ == TRANSFER_REQUESTED)
    {
        SetStateLocked(TRANSFER_IDLE);   // GET_MESSAGES was not sent yet
    }
    (void)slotFree_.Set();
}

void GetMessagesRelay::Stop()
{
    ScopedLock<CriticalSection> guard(lock_);
    stopped_ = true;
    FailRequestLocked(RELAY_STOPPED);
    // A request that was not sent yet is dropped; an active transfer goes on without a device.
    SetStateLocked(state_ == TRANSFER_REQUESTED ? TRANSFER_IDLE : state_);
    (void)slotFree_.Set();   // the ACK thread may be waiting for the detached device
}

bool GetMessagesRelay::TakeRequest()
{
    ScopedLock<CriticalSection> guard(lock_);
    if (state_ != TRANSFER_REQUESTED)
    {
        return false;
    }
    // Active before the frame is sent: the first RESPONSE may arrive before the send returns.
    lastActivity_ = GetTickCount64();
    SetStateLocked(TRANSFER_ACTIVE);
    return true;
}

void GetMessagesRelay::LinkUp()
{
    ScopedLock<CriticalSection> guard(lock_);
    linkUp_ = true;
}

void GetMessagesRelay::LinkDown()
{
    ScopedLock<CriticalSection> guard(lock_);
    linkUp_ = false;
    FailRequestLocked(RELAY_PEER_UNAVAILABLE);
    SetStateLocked(TRANSFER_IDLE);
}

bool GetMessagesRelay::IsActive(ULONGLONG* lastActivityTick) const
{
    ScopedLock<CriticalSection> guard(lock_);
    if (lastActivityTick != NULL)
    {
        *lastActivityTick = lastActivity_;
    }
    return state_ == TRANSFER_ACTIVE;
}

bool GetMessagesRelay::Deliver(const uint8_t* body, uint32_t length, bool isLast)
{
    if (body == NULL || length > RESPONSE_BODY_MAX)
    {
        return false;
    }
    ULONGLONG start = GetTickCount64();
    for (;;)
    {
        DWORD remaining = 0;
        {
            ScopedLock<CriticalSection> guard(lock_);
            if (state_ != TRANSFER_ACTIVE)
            {
                return false;
            }
            ULONGLONG now = GetTickCount64();
            if (request_ != NULL && request_->full && now - start >= RELAY_DEVICE_TIMEOUT_MS)
            {
                FailRequestLocked(RELAY_DEVICE_TOO_SLOW);   // this packet and the rest are discarded
            }
            if (request_ == NULL || !request_->full)
            {
                if (request_ != NULL)
                {
                    memcpy(request_->body, body, length);
                    request_->length = length;
                    request_->isLast = isLast;
                    request_->full = true;
                    (void)request_->changed.Set();
                }
                lastActivity_ = now;
                if (isLast)
                {
                    request_ = NULL;   // the worker has the last packet in its own request
                    SetStateLocked(TRANSFER_IDLE);
                }
                return true;
            }
            remaining = (DWORD)(RELAY_DEVICE_TIMEOUT_MS - (now - start));
        }
        // Outside the lock. A stale signal only causes one more check; a failed wait must not spin.
        if (slotFree_.Wait(remaining) == WAIT_FAILED)
        {
            Sleep(1);
        }
    }
}
