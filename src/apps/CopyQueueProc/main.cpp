#include "Common/Constants.h"
#include "Common/ReadyPipe.h"
#include "Net/SocketInit.h"
#include "Net/TcpListener.h"

#include "CopyQueueProcContext.h"
#include "ReceiverThread.h"
#include "WriterThread.h"

#include <stdio.h>
#include <string.h>

/** @brief Folder next to CopyQueueProc.exe that holds the queue logs. */
#define COPY_DATA_DIR "copy-data"
/** @brief File name extension of a queue log. */
#define COPY_LOG_EXTENSION ".log"

/**
 * @brief Build "<folder of this exe>\copy-data\<queue>.log" into the caller's path; create the folder if needed.
 * @return false if the path does not fit or the folder cannot be created.
 */
static bool BuildLogPath(const char* queueName, char* path, DWORD capacity)
{
    DWORD length = GetModuleFileNameA(NULL, path, capacity);
    if (length == 0 || length >= capacity)
    {
        return false;
    }
    char* lastSlash = strrchr(path, '\\');
    if (lastSlash == NULL)
    {
        return false;
    }
    lastSlash[1] = '\0';   // keep the folder and its trailing backslash
    if (strcat_s(path, capacity, COPY_DATA_DIR) != 0)
    {
        return false;
    }
    if (!CreateDirectoryA(path, NULL) && GetLastError() != ERROR_ALREADY_EXISTS)
    {
        return false;
    }
    return strcat_s(path, capacity, "\\") == 0 && strcat_s(path, capacity, queueName) == 0 &&
        strcat_s(path, capacity, COPY_LOG_EXTENSION) == 0;
}

/**
 * @brief Copy-QueueProc entry point, started by CopyMaster as "CopyQueueProc --queue <name> --ready-pipe <handle>".
 *
 * Rebuilds the index from the queue's log and opens the log, listens on port 0 and reports the port through
 * the ready pipe, accepts the direct connection from Original-QueueProc and starts the receiver and the writer.
 * Step 3: one connection; the threads never stop, so the process runs until it is terminated.
 * @return 1 on bad arguments or if it cannot open the log, listen, report its port, accept or start its threads.
 */
int main(int argc, char* argv[])
{
    char queueName[QUEUE_NAME_MAX];
    HANDLE readyPipe = NULL;
    if (!ParseQueueProcArgs(argc, argv, queueName, sizeof(queueName), &readyPipe))
    {
        fprintf(stderr, "usage: CopyQueueProc %s <name> %s <handle>\n",
            QUEUE_PROC_ARG_QUEUE, QUEUE_PROC_ARG_READY_PIPE);
        return 1;
    }

    // Shared by both threads. In Step 3 they never stop, so it is deleted only on the error paths below.
    CopyQueueProcContext* context = new CopyQueueProcContext();
    strcpy_s(context->queueName, sizeof(context->queueName), queueName);

    // The index is rebuilt from the log before the log is opened for appending (LogIndex.h).
    char logPath[MAX_PATH];
    if (!BuildLogPath(queueName, logPath, sizeof(logPath)) || !context->index.Rebuild(logPath) ||
        !context->log.Open(logPath))
    {
        (void)ReportReadyPort(readyPipe, 0);   // only closes the pipe: the master sees the failure at once
        fprintf(stderr, "[CopyQueueProc %s] cannot open the log\n", queueName);
        delete context;
        return 1;
    }

    SocketInit sockets;
    TcpListener listener;
    if (!sockets.IsInitialized() || !listener.Listen(0))
    {
        (void)ReportReadyPort(readyPipe, 0);
        fprintf(stderr, "[CopyQueueProc %s] cannot listen\n", queueName);
        delete context;
        return 1;
    }

    uint16_t port = listener.GetPort();   // the port the OS assigned to the port-0 listener
    if (!ReportReadyPort(readyPipe, port))
    {
        fprintf(stderr, "[CopyQueueProc %s] cannot report port to the master\n", queueName);
        delete context;
        return 1;
    }
    printf("[CopyQueueProc %s] listening on port %u\n", queueName, (unsigned int)port);

    // Step 3: one connection from Original-QueueProc. A new connection after it closes is a later step.
    if (!listener.Accept(&context->connection))
    {
        fprintf(stderr, "[CopyQueueProc %s] accept failed\n", queueName);
        delete context;
        return 1;
    }
    printf("[CopyQueueProc %s] Original-QueueProc connected\n", queueName);

    WriterThread writer;
    ReceiverThread receiver;
    if (!writer.Start(context) || !receiver.Start(context))
    {
        fprintf(stderr, "[CopyQueueProc %s] cannot start the threads: %lu\n", queueName, GetLastError());
        return 1;   // a thread may already use the context, so it is not deleted; the process ends
    }

    // The receiver and the writer do the work; main only keeps the process alive.
    for (;;)
    {
        Sleep(INFINITE);
    }
}