#pragma once

#include "Common/Sync.h"

struct CopyQueueProcContext;

/**
 * @brief Writer thread: takes DATA messages from the queue filled by the receiver thread, writes each one
 * to the log and flushes it, and only then sends the ACK to Original-QueueProc. A duplicate is not written
 * again; it gets an ACK because it is already durable.
 */
class WriterThread
{
public:
    /**
     * @brief Start the thread. The context must outlive the thread.
     * @return false if context is NULL or the thread cannot be created.
     */
    bool Start(CopyQueueProcContext* context);

private:
    static DWORD WINAPI ThreadMain(LPVOID parameter);

    Thread thread_;
};