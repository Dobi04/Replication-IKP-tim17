#pragma once

#include "Common/Sync.h"

struct CopyQueueProcContext;

/**
 * @brief Receiver thread: reads DATA frames from Original-QueueProc, creates each message with new,
 * puts it into the queue for the writer thread and wakes the writer. Ends when the connection breaks.
 */
class ReceiverThread
{
public:
    /**
     * @brief Start the thread. The context must outlive the thread.
     * @return false if context is NULL or the thread cannot be created.
     */
    bool Start(CopyQueueProcContext* context);
    /** @brief Wait until the thread has ended. */
    void Join();

private:
    static DWORD WINAPI ThreadMain(LPVOID parameter);

    Thread thread_;
};