#include "Common/Constants.h"
#include "Common/ReadyPipe.h"
#include "Common/Sync.h"
#include "Net/SocketInit.h"
#include "Net/TcpListener.h"

#include "AcceptThread.h"
#include "AckThread.h"
#include "LocalLog.h"
#include "QueueProcContext.h"
#include "SenderThread.h"

#include <crtdbg.h>
#include <stdio.h>
#include <string.h>

/** @brief Longest time the pending queue may still be sent to the Copy after the devices were stopped. */
#define SHUTDOWN_DRAIN_MS 2000
/** @brief The drain also ends this long after the stop signal, so a slow disk cannot use up the 5 s limit. */
#define SHUTDOWN_DRAIN_END_MS 3000
/** @brief How often the drain is checked. */
#define SHUTDOWN_DRAIN_POLL_MS 10
/**
 * @brief How long a new process waits for the log of the same queue while an earlier process still has it open
 * (its master was killed and it is shutting down). Must stay below QUEUE_PROC_READY_TIMEOUT_MS.
 */
#define LOG_OPEN_TIMEOUT_MS 3500
/** @brief Pause between two attempts to open the log. */
#define LOG_OPEN_RETRY_MS 50
/** @brief Exit code of the Debug build if the CRT heap still holds allocations at the end. */
#define EXIT_CODE_LEAK 3

/** @brief Handles that tell the process to stop: the master's event, the master process, the console. */
struct StopHandles
{
    HANDLE handles[MAX_STOP_HANDLES];
    uint32_t count;

    /** @brief Add a handle; NULL (an option that was not passed) is skipped. */
    void Add(HANDLE handle)
    {
        if (handle != NULL)
        {
            handles[count++] = handle;
        }
    }
};

/** @brief Open the log; wait up to LOG_OPEN_TIMEOUT_MS if another process of this queue still uses it. */
static bool OpenLocalLog(QueueProcContext* context, const wchar_t* path, const StopHandles& stop)
{
    ULONGLONG start = GetTickCount64();
    while (!context->log.Open(path))
    {
        if (GetLastError() != ERROR_SHARING_VIOLATION || GetTickCount64() - start >= LOG_OPEN_TIMEOUT_MS ||
            WaitForMultipleObjects(stop.count, stop.handles, FALSE, LOG_OPEN_RETRY_MS) != WAIT_TIMEOUT)
        {
            return false;
        }
    }
    return true;
}

/**
 * @brief Open the queue's LocalLog, read it back and put the pending messages into the queue.
 * Pending messages keep their IDs and are sent first after pairing; the next ID is maxIdLocal + 1
 * until the integrity update raises it. Also prepares the path of the integrity staging file.
 * @return false if the log cannot be opened or read; the process must not accept devices then.
 */
static bool RecoverLocalLog(QueueProcContext* context, const StopHandles& stop)
{
    wchar_t path[LOCAL_LOG_PATH_CAPACITY];
    if (!LocalLog::BuildPath(context->queueName, path, LOCAL_LOG_PATH_CAPACITY) ||
        !OpenLocalLog(context, path, stop))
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
 * @brief Give the sender and the ACK thread time to deliver the pending messages. Waits only while the Copy
 * link is up and synchronized; what is left stays in the LocalLog and is sent after the next start.
 */
static void DrainPending(QueueProcContext* context, ULONGLONG stopTick)
{
    ULONGLONG end = GetTickCount64() + SHUTDOWN_DRAIN_MS;
    if (end > stopTick + SHUTDOWN_DRAIN_END_MS)
    {
        end = stopTick + SHUTDOWN_DRAIN_END_MS;
    }
    while (context->pending.Size() > 0 && context->integrity.IsSynchronized() && !context->copy.IsBroken() &&
           GetTickCount64() < end)
    {
        Sleep(SHUTDOWN_DRAIN_POLL_MS);
    }
}

/**
 * @brief Stop the sender, then the ACK thread, and join both.
 * The order matters: the sender ends its session with CopyLink::Disconnect, which waits for the ACK thread.
 */
static void StopServiceThreads(QueueProcContext* context, SenderThread* sender, AckThread* ackReader)
{
    (void)context->senderStop.Set();
    (void)context->senderWake.Set();
    sender->Join();
    (void)context->ackStop.Set();
    ackReader->Join();
}

/**
 * @brief Run the queue until a stop signal arrives, then shut down: devices, drain, sender, ACK thread.
 * On return no other thread uses context any more.
 * @param readyPipe Closed in every case.
 * @return the process exit code.
 */
static int ServeQueue(QueueProcContext* context, HANDLE readyPipe, const StopHandles& stop)
{
    // The log is read first: the integrity update and the devices need the recovered state.
    if (!RecoverLocalLog(context, stop))
    {
        (void)ReportReadyPort(readyPipe, 0);   // only closes the pipe: the master sees the failure at once
        return 1;
    }

    // BUSY decision (a): the process listens from startup and answers devices with BUSY until
    // the integrity update is finished (contract section 13.5).
    TcpListener listener;
    if (!listener.Listen(0) || !context->copy.SetStopEvent(context->senderStop.Handle()))
    {
        (void)ReportReadyPort(readyPipe, 0);   // only closes the pipe: the master sees the failure at once
        fprintf(stderr, "[OriginalQueueProc %s] cannot listen\n", context->queueName);
        return 1;
    }
    uint16_t port = listener.GetPort();   // the port the OS assigned to the port-0 listener
    context->devicePort = port;           // before the first accept, so every worker sees it

    // Start the service threads before reporting ready, so the master never hands out the port
    // of a process that cannot forward messages. Pairing with the Copy side runs in the sender thread.
    SenderThread sender;
    AckThread ackReader;
    if (!ackReader.Start(context) || !sender.Start(context))
    {
        fprintf(stderr, "[OriginalQueueProc %s] cannot start service threads: %lu\n",
            context->queueName, GetLastError());
        (void)ReportReadyPort(readyPipe, 0);
        StopServiceThreads(context, &sender, &ackReader);
        return 1;
    }
    if (!ReportReadyPort(readyPipe, port))
    {
        fprintf(stderr, "[OriginalQueueProc %s] cannot report port to the master\n", context->queueName);
        StopServiceThreads(context, &sender, &ackReader);
        return 1;
    }
    printf("[OriginalQueueProc %s] listening on port %u\n", context->queueName, (unsigned int)port);

    AcceptThread acceptor;   // the main thread is the accept thread
    bool ok = acceptor.Run(&listener, context, stop.handles, stop.count);
    if (!ok)
    {
        fprintf(stderr, "[OriginalQueueProc %s] the accept loop failed: %lu\n", context->queueName, GetLastError());
    }

    ULONGLONG stopTick = GetTickCount64();
    printf("[OriginalQueueProc %s] shutting down\n", context->queueName);
    listener.Close();
    uint32_t devices = acceptor.StopDevices(context);
    DrainPending(context, stopTick);
    StopServiceThreads(context, &sender, &ackReader);
    printf("[OriginalQueueProc %s] stopped in %u ms: %u device(s) disconnected, %u pending message(s) kept in "
        "the local log\n", context->queueName, (unsigned int)(GetTickCount64() - stopTick),
        (unsigned int)devices, (unsigned int)context->pending.Size());
    return ok ? 0 : 1;
}

/** @brief Create everything the process owns, serve the queue, release everything. @return the exit code. */
static int RunQueueProc(int argc, char* argv[])
{
    char queueName[QUEUE_NAME_MAX];
    HANDLE readyPipe = NULL;
    HANDLE stopEvent = NULL;
    HANDLE parentProcess = NULL;
    if (!ParseQueueProcArgs(argc, argv, queueName, sizeof(queueName), &readyPipe, &stopEvent, &parentProcess))
    {
        fprintf(stderr, "usage: OriginalQueueProc %s <name> %s <handle> [%s <handle>] [%s <handle>]\n",
            QUEUE_PROC_ARG_QUEUE, QUEUE_PROC_ARG_READY_PIPE, QUEUE_PROC_ARG_STOP_EVENT,
            QUEUE_PROC_ARG_PARENT_PROCESS);
        return 1;
    }
    ScopedHandle ownedStopEvent(stopEvent);
    ScopedHandle ownedParentProcess(parentProcess);

    StopHandles stop = {};
    stop.Add(stopEvent);
    stop.Add(parentProcess);
    HANDLE consoleStop = ConsoleStop::Install();
    stop.Add(consoleStop);

    SocketInit sockets;   // destroyed last: every socket is closed before WSACleanup
    if (consoleStop == NULL || !sockets.IsInitialized())
    {
        (void)ReportReadyPort(readyPipe, 0);
        fprintf(stderr, "[OriginalQueueProc %s] cannot initialize\n", queueName);
        return 1;
    }

    QueueProcContext* context = new QueueProcContext();   // deleted below, after all threads were joined
    strcpy_s(context->queueName, sizeof(context->queueName), queueName);
    int exitCode = ServeQueue(context, readyPipe, stop);
    delete context;   // closes the Copy connection, the LocalLog and the staging file
    return exitCode;
}

/**
 * @brief Original-QueueProc entry point, started by OriginalMaster as
 * "OriginalQueueProc --queue <name> --ready-pipe <handle> --stop-event <handle> --parent-process <handle>"
 * (the last two are optional).
 *
 * Reads its LocalLog back (pending messages and the next messageId), listens on port 0, starts the
 * sender and ACK threads, reports the assigned port through the ready pipe, and then the main thread
 * becomes the accept thread (one DeviceWorker per device). Devices get BUSY until the sender and ACK
 * threads have finished the integrity update with the Copy.
 * With N connected devices the process has N + 3 threads: N workers, accept (main), sender, ACK.
 * It stops gracefully when the stop event is set, the master process exits, or on Ctrl+C, Ctrl+Break or
 * closing the console.
 * @return 0 after a graceful stop; 1 on bad arguments or if it cannot recover its log, listen, start its threads
 *         or report its port; EXIT_CODE_LEAK (Debug build only) if CRT heap memory was not released.
 */
int main(int argc, char* argv[])
{
    int exitCode = RunQueueProc(argc, argv);

#ifdef _DEBUG
    // Every thread has been joined and everything allocated with new or malloc released. The static objects of
    // this process allocate nothing on the CRT heap, so each block listed here is a leak.
    (void)_CrtSetReportMode(_CRT_WARN, _CRTDBG_MODE_FILE | _CRTDBG_MODE_DEBUG);
    (void)_CrtSetReportFile(_CRT_WARN, _CRTDBG_FILE_STDERR);
    if (_CrtDumpMemoryLeaks())
    {
        fprintf(stderr, "[OriginalQueueProc] CRT leak check: memory was not released\n");
        return EXIT_CODE_LEAK;
    }
#endif
    return exitCode;
}
