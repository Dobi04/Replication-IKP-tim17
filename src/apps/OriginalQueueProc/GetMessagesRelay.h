#pragma once

#include <stdint.h>

#include "Common/Sync.h"
#include "IntegrityUpdate.h"

/**
 * @brief How long the ACK thread waits for a device to take the previous RESPONSE packet. After that the
 * device is dropped from the transfer, so a device that does not read cannot stop ACK processing.
 * Must stay below RESPONSE_TIMEOUT_MS (SenderThread.h).
 */
#define RELAY_DEVICE_TIMEOUT_MS 2000

/** @brief Outcome of GetMessagesRelay::Request and GetMessagesRelay::Next. */
enum RelayStatus
{
    RELAY_OK,
    RELAY_PEER_UNAVAILABLE,   // the Copy is not connected, or the link broke during the transfer
    RELAY_DEVICE_TOO_SLOW,    // the device did not take a packet within RELAY_DEVICE_TIMEOUT_MS
    RELAY_STOPPED,            // the process is shutting down
    RELAY_WAIT_FAILED         // a Win32 wait failed
};

/**
 * @brief One GET_MESSAGES request of one device, with room for exactly one RESPONSE body.
 * Allocated and freed by the device worker, which must call Cancel before freeing it. The worker may read
 * body, length and isLast after Next returned RELAY_OK until it calls Release; everything else belongs
 * to GetMessagesRelay.
 */
struct RelayRequest
{
    /** @brief Construct an unused request. */
    RelayRequest() : length(0), isLast(false), full(false), failure(RELAY_OK), changed(false, false) {}
    RelayRequest(const RelayRequest&) = delete;
    RelayRequest& operator=(const RelayRequest&) = delete;

    uint8_t body[RESPONSE_BODY_MAX];
    uint32_t length;
    bool isLast;
    bool full;             // body holds a packet that the worker has not finished sending
    RelayStatus failure;   // RELAY_OK while the transfer is alive
    Event changed;         // auto reset: a packet or a failure is waiting
};

/**
 * @brief Relays RESPONSE packets from the Copy link to the device that asked for them, one transfer at a time.
 *
 * Who does what (so no socket ever has two writers or two readers):
 *   device worker: Request, then per packet Next, write to its own device, Release, up to the last one
 *   sender thread: TakeRequest, then sends GET_MESSAGES to the Copy; LinkUp / LinkDown
 *   ACK thread:    reads RESPONSE from the Copy and calls Deliver
 * A packet is handed over through the single body buffer of the request, so nothing is collected here.
 *
 * If the device leaves or is too slow, the request is detached but the transfer stays active: the remaining
 * packets are discarded up to isLast, and only then the next GET_MESSAGES may be sent on the link.
 */
class GetMessagesRelay
{
public:
    /** @brief Construct an idle relay without a link. */
    GetMessagesRelay();
    GetMessagesRelay(const GetMessagesRelay&) = delete;
    GetMessagesRelay& operator=(const GetMessagesRelay&) = delete;

    /**
     * @brief Register a request; waits while another transfer is active. Device worker only.
     * After RELAY_OK the caller wakes the sender thread.
     * @return RELAY_PEER_UNAVAILABLE if the Copy is not connected.
     */
    RelayStatus Request(RelayRequest* request);
    /** @brief Wait for the next packet or a failure. After RELAY_OK call Release. Device worker only. */
    RelayStatus Next(RelayRequest* request);
    /** @brief The worker has sent the packet from Next; its buffer may take the next one. Device worker only. */
    void Release(RelayRequest* request);
    /** @brief Detach the request (no effect if it has ended); it may be freed afterwards. Device worker only. */
    void Cancel(RelayRequest* request);

    /**
     * @brief Shutdown: the current request, every waiting one and all later ones end with RELAY_STOPPED.
     * The packets of an active transfer are still read and discarded, so ACKs behind them arrive. Main thread.
     */
    void Stop();

    /** @brief Return true if GET_MESSAGES must be sent now; the transfer is active from here on. Sender only. */
    bool TakeRequest();
    /** @brief The link is ready for GET_MESSAGES (paired and synchronized). Sender only. */
    void LinkUp();
    /** @brief The link is closed: fail the current request and every waiting one. Sender only. */
    void LinkDown();
    /**
     * @brief Return true while a transfer is active on the Copy link.
     * @param lastActivityTick Receives the tick of the request or of the last delivered packet (may be NULL).
     */
    bool IsActive(ULONGLONG* lastActivityTick) const;

    /**
     * @brief Hand one valid RESPONSE body to the device worker, or discard it if the device is gone.
     * Waits at most RELAY_DEVICE_TIMEOUT_MS. ACK thread only.
     * @return false if no transfer is active: the Copy sent a RESPONSE nobody asked for.
     */
    bool Deliver(const uint8_t* body, uint32_t length, bool isLast);

private:
    enum TransferState { TRANSFER_IDLE, TRANSFER_REQUESTED, TRANSFER_ACTIVE };

    /** @brief Change the state and idle_ together. Caller holds lock_. */
    void SetStateLocked(TransferState state);
    /** @brief Detach the current request with a failure and wake its worker. Caller holds lock_. */
    void FailRequestLocked(RelayStatus failure);

    TransferState state_;
    bool linkUp_;
    bool stopped_;
    RelayRequest* request_;         // not owned; NULL when detached
    ULONGLONG lastActivity_;
    Event idle_;                    // manual reset: set while state_ is TRANSFER_IDLE, and after Stop
    Event slotFree_;                // auto reset: the worker released its packet, or detached
    mutable CriticalSection lock_;  // protects everything above and the fields of the request
};
