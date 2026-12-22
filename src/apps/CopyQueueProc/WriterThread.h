#pragma once

#include "Common/Sync.h"

struct CopyQueueProcContext;

/**
 * @brief Writer thread of one connection: takes up to WRITE_BATCH_MAX DATA messages at a time from the queue
 * filled by the receiver thread, writes the new ones with one append and one flush, and only then sends an ACK
 * for each message. A duplicate is not written again; it gets an ACK because it is already durable.
 * Ends once the receiver has ended and the queue is empty.
 */
class WriterThread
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