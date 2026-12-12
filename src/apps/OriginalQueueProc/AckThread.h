#pragma once

#include "Common/Sync.h"

struct QueueProcContext;

/**
 * @brief ACK thread: reads frames from Copy-QueueProc and removes acknowledged messages.
 *
 * Waits until the sender thread has paired, then reads ACK frames. An ACK removes exactly the
 * message with that messageId from the pending queue and wakes the sender. An ACK for an unknown
 * or already removed ID is logged and ignored. A broken connection or invalid frame marks the link
 * as broken (reconnect is Step 4).
 */
class AckThread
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
