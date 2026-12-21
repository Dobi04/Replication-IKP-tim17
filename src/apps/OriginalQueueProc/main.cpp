#include "Common/Constants.h"
#include "Common/ReadyPipe.h"
#include "Net/SocketInit.h"
#include "Net/TcpListener.h"

#include "AcceptThread.h"
#include "AckThread.h"
#include "LocalLog.h"
#include "QueueProcContext.h"
#include "SenderThread.h"

#include <stdio.h>

/**
 * @brief Open the queue's LocalLog, read it back and put the pending messages into the queue.
 * Pending messages keep their IDs and are sent first after pairing; the next ID is maxIdLocal + 1
 * until the integrity update raises it. Also prepares the path of the integrity staging file.
 * @return false if the log cannot be opened or read; the process must not accept devices then.
 */
static bool RecoverLocalLog(QueueProcContext* context)
{
    wchar_t path[LOCAL_LOG_PATH_CAPACITY];
    if (!LocalLog::BuildPath(context->queueName, path, LOCAL_LOG_PATH_CAPACITY) || !context->log.Open(path))
    {
        fprintf(stderr, "[OriginalQueueProc %s] cannot open the local log: %lu\n",
            context->queueName, GetLastError());
        return false;
    }

    // Static: 24 KB, used once at startup; the queue copies the entries.
    static DataBody recovered[PENDING_QUEUE_CAPACITY];
    uint32_t pendingCount = 0;
    uint64_t maxIdLocal = 0;
    uint64_t discarded = 0;
    if (!context->log.Recover(recovered, PENDING_QUEUE_CAPACITY, &pendingCount, &maxIdLocal, &discarded))
    {
        fprintf(stderr, "[OriginalQueueProc %s] cannot recover the local log\n", context->queueName);
        return false;
    }

    // Only the local log is known here. The integrity update (SenderThread) raises the next ID to
    // max(maxIdCopy, maxIdLocal) + 1 before any device is served (contract section 9).
    uint64_t nextMessageId = maxIdLocal + 1;
    if (!context->pending.Restore(recovered, pendingCount, nextMessageId))
    {
        fprintf(stderr, "[OriginalQueueProc %s] cannot restore the pending messages\n", context->queueName);
        return false;
    }
    context->pending.AttachLog(&context->log);

    if (!LocalLog::BuildDataFilePath(context->queueName, STAGING_FILE_EXTENSION, path, LOCAL_LOG_PATH_CAPACITY) ||
        !context->integrity.SetStagingPath(path))
    {
        fprintf(stderr, "[OriginalQueueProc %s] cannot build the staging file path\n", context->queueName);
        return false;
    }

    if (maxIdLocal > 0 || discarded > 0)
    {
        printf("[OriginalQueueProc %s] local log: %u pending message(s), next messageId %llu, "
            "%llu invalid byte(s) cut off\n", context->queueName, (unsigned int)pendingCount,
            (unsigned long long)nextMessageId, (unsigned long long)discarded);
    }
    return true;
}

/**
 * @brief Original-QueueProc entry point (Step 5 version), started by OriginalMaster as
 * "OriginalQueueProc --queue <name> --ready-pipe <handle>".
 *
 * Reads its LocalLog back (pending messages and the next messageId), listens on port 0, starts the
 * sender and ACK threads, reports the assigned port through the ready pipe, and then the main thread
 * becomes the accept thread (one DeviceWorker per device). Devices get BUSY until the sender and ACK
 * threads have finished the integrity update with the Copy.
 * With N connected devices the process has N + 3 threads: N workers, accept (main), sender, ACK.
 * @return 1 on bad arguments or if it cannot recover its log, listen, start its threads or report its port;
 *         otherwise runs until terminated (graceful shutdown is Step 6).
 */
int main(int argc, char* argv[])
{
    // Static: detached device workers and the service threads use it until the process ends.
    static QueueProcContext context;
    HANDLE readyPipe = NULL;
    if (!ParseQueueProcArgs(argc, argv, context.queueName, sizeof(context.queueName), &readyPipe))
    {
        fprintf(stderr, "usage: OriginalQueueProc %s <name> %s <handle>\n",
            QUEUE_PROC_ARG_QUEUE, QUEUE_PROC_ARG_READY_PIPE);
        return 1;
    }

    // The log is read first: the integrity update and the devices need the recovered state.
    if (!RecoverLocalLog(&context))
    {
        (void)ReportReadyPort(readyPipe, 0);   // only closes the pipe: the master sees the failure at once
        return 1;
    }

    // BUSY decision (a): the process listens from startup and answers devices with BUSY until
    // the integrity update is finished (contract section 13.5).
    SocketInit sockets;
    TcpListener listener;
    if (!sockets.IsInitialized() || !listener.Listen(0))
    {
        (void)ReportReadyPort(readyPipe, 0);   // only closes the pipe: the master sees the failure at once
        fprintf(stderr, "[OriginalQueueProc %s] cannot listen\n", context.queueName);
        return 1;
    }

    // Start the service threads before reporting ready, so the master never hands out the port
    // of a process that cannot forward messages. Pairing with the Copy side runs in the sender thread.
    SenderThread sender;
    AckThread ackReader;
    if (!ackReader.Start(&context) || !sender.Start(&context))
    {
        (void)ReportReadyPort(readyPipe, 0);
        fprintf(stderr, "[OriginalQueueProc %s] cannot start service threads: %lu\n",
            context.queueName, GetLastError());
        return 1;
    }

    uint16_t port = listener.GetPort();   // the port the OS assigned to the port-0 listener
    context.devicePort = port;            // before the first Accept, so every worker sees it
    if (!ReportReadyPort(readyPipe, port))
    {
        fprintf(stderr, "[OriginalQueueProc %s] cannot report port to the master\n", context.queueName);
        return 1;
    }
    printf("[OriginalQueueProc %s] listening on port %u\n", context.queueName, (unsigned int)port);

    AcceptThread acceptor;
    acceptor.Run(&listener, &context);   // the main thread is the accept thread; does not return before Step 6
    return 0;
}
