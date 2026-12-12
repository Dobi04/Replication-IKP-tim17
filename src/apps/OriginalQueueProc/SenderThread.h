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
 * @brief Sender thread: pairs with the Copy side, sends pending messages as DATA with a send window,
 * and re-establishes the connection when it breaks.
 *
 * Per session: send the oldest UNSENT messages in messageId order while fewer than SEND_WINDOW_SIZE
 * (64) are IN_FLIGHT; wait for a wake-up (new message, ACK, broken link) or the poll interval.
 * The session ends when the ACK thread reports a broken link (closed, invalid frame, ERROR_MSG),
 * a send fails, or the oldest IN_FLIGHT message has waited ACK_TIMEOUT_MS for its ACK. Then the
 * sender closes the connection (CopyLink::Disconnect), makes every IN_FLIGHT message UNSENT again,
 * waits PAIR_RETRY_DELAY_MS and pairs again (PAIR_HELLO every PAIR_RETRY_DELAY_MS until it works).
 * The same thread serves every session, so the thread count stays N + 3.
 */
class SenderThread
{
public:
    /**
     * @brief Start the thread. The context must outlive the thread (it is never stopped before Step 6).
     * @return false if context is NULL or the thread cannot be created.
     */
    bool Start(QueueProcContext* context);

private:
    static DWORD WINAPI ThreadMain(LPVOID parameter);

    Thread thread_;
};
