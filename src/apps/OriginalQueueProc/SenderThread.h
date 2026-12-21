#pragma once

#include "Common/Sync.h"

struct QueueProcContext;

/** @brief Pause between two pairing attempts, and before pairing again after a broken connection. */
#define PAIR_RETRY_DELAY_MS 500
/** @brief How often the sender re-checks the window, the link and the ACK timeout without a wake-up. */
#define SENDER_POLL_MS 100
/**
 * @brief The oldest IN_FLIGHT message must be acknowledged within this time, otherwise the connection
 * is treated as broken and every unacknowledged message is resent after pairing again.
 * Local to Original-QueueProc (not a protocol constant).
 */
#define ACK_TIMEOUT_MS 5000
/**
 * @brief After GET_MESSAGES the next RESPONSE packet must arrive within this time, otherwise the connection
 * is treated as broken. Local to Original-QueueProc (not a protocol constant).
 */
#define RESPONSE_TIMEOUT_MS 5000
/**
 * @brief After the last integrity packet the link must stay valid this long before the queue counts as
 * synchronized, so a second "last" packet (a faulty Copy) is noticed before IDs are assigned.
 */
#define INTEGRITY_SETTLE_MS 100

/**
 * @brief Sender thread: pairs with the Copy side, sends pending messages as DATA with a send window,
 * and re-establishes the connection when it breaks.
 *
 * Per session: send the oldest UNSENT messages in messageId order while fewer than SEND_WINDOW_SIZE
 * (64) are IN_FLIGHT; wait for a wake-up (new message, ACK, broken link) or the poll interval.
 * The session ends when the ACK thread reports a broken link (closed, invalid frame, ERROR_MSG),
 * a send fails, or the oldest IN_FLIGHT message has waited ACK_TIMEOUT_MS for its ACK. Then the
 * sender closes the connection (CopyLink::Disconnect), makes every IN_FLIGHT message UNSENT again,
 * waits PAIR_RETRY_DELAY_MS and pairs again (PAIR_HELLO every PAIR_RETRY_DELAY_MS until it works).
 *
 * Startup: the first session begins with the integrity update (GET_MESSAGES, see IntegrityUpdate). DATA is
 * sent only after it has finished and the next messageId is max(maxIdCopy, maxIdLocal) + 1. If the link
 * breaks first, the next session starts the update again; once it has succeeded it is never repeated.
 * Later the thread also sends GET_MESSAGES for devices (GetMessagesRelay). While such a transfer is active
 * the ACK timeout is suspended (RESPONSE_TIMEOUT_MS watches the link instead), because ACKs may be queued
 * behind RESPONSE packets.
 *
 * The same thread serves every session, so the thread count stays N + 3.
 *
 * Shutdown: senderStop ends every wait, connect and send of this thread. It then closes the session
 * (CopyLink::Disconnect, which needs the ACK thread) and returns. Unacknowledged messages stay in the LocalLog.
 */
class SenderThread
{
public:
    /**
     * @brief Start the thread. The context must outlive the thread (see Join).
     * @return false if context is NULL or the thread cannot be created.
     */
    bool Start(QueueProcContext* context);
    /** @brief Wait until the thread has ended; set senderStop first. Returns at once if it was never started. */
    void Join();

private:
    static DWORD WINAPI ThreadMain(LPVOID parameter);

    Thread thread_;
};
