#pragma once

#include "Common/Sync.h"

struct QueueProcContext;

/** @brief Pause between two pairing attempts while the Copy side is not reachable. */
#define PAIR_RETRY_DELAY_MS 500
/** @brief How often the sender re-checks its message while it waits for the ACK. */
#define ACK_WAIT_POLL_MS 100

/**
 * @brief Sender thread: pairs with the Copy side, then sends pending messages as DATA.
 *
 * Step 3 walking skeleton, one message at a time: send the oldest pending message, wait until
 * the ACK thread has removed it from the queue, then send the next one. The send window of 64
 * and resending after a reconnect are Step 4. If the Copy connection breaks, sending stops and
 * the messages stay in the pending queue.
 */
class SenderThread
{
public:
    /**
     * @brief Start the thread. The context must outlive the thread (it is never stopped in Step 3).
     * @return false if context is NULL or the thread cannot be created.
     */
    bool Start(QueueProcContext* context);

private:
    static DWORD WINAPI ThreadMain(LPVOID parameter);

    Thread thread_;
};
