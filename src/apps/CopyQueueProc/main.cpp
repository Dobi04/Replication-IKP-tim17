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
/** @brief Pause after a failed accept, so that a lasting error does not make a tight loop. */
#define ACCEPT_RETRY_DELAY_MS 100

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
 * the ready pipe, and serves the direct connections from Original-QueueProc one after another, each with its own
 * receiver and writer. The process runs until it is terminated.
 * @return 1 on bad arguments or if it cannot open the log, listen, report its port or start its threads.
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

    // Shared by both threads. The process never stops by itself, so it is deleted only on the error paths below.
    CopyQueueProcContext* context = new CopyQueueProcContext();
    strcpy_s(context->queueName, sizeof(context->queueName), queueName);

    // The index is rebuilt from the log before the log is opened for appending (LogIndex.h).
    if (!BuildLogPath(queueName, context->logPath, sizeof(context->logPath)) || !context->OpenLog())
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

    // One connection at a time. After a break Original-QueueProc pairs again and connects to the same port.
    for (;;)
    {
        if (!listener.Accept(&context->connection))
        {
            fprintf(stderr, "[CopyQueueProc %s] accept failed\n", queueName);
            Sleep(ACCEPT_RETRY_DELAY_MS);
            continue;
        }
        printf("[CopyQueueProc %s] Original-QueueProc connected\n", queueName);

        context->receiving = true;   // no thread is running yet, so no lock is needed
        WriterThread writer;
        ReceiverThread receiver;
        if (!writer.Start(context) || !receiver.Start(context))
        {
            fprintf(stderr, "[CopyQueueProc %s] cannot start the threads: %lu\n", queueName, GetLastError());
            return 1;   // a thread may already use the context, so it is not deleted; the process ends
        }

        // Both threads end before the next Accept, so an old ACK can never go to a new connection.
        receiver.Join();
        writer.Join();
        context->connection.Close();
    }
}