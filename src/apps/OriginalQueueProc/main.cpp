#include "Common/Constants.h"
#include "Common/ReadyPipe.h"
#include "Net/SocketInit.h"
#include "Net/TcpConnection.h"
#include "Net/TcpListener.h"

#include <stdio.h>

/**
 * @brief Original-QueueProc entry point (Step 2 version), started by OriginalMaster as
 * "OriginalQueueProc --queue <name> --ready-pipe <handle>".
 * Listens on port 0, reports the assigned port through the ready pipe, then accepts device connections.
 * @return 1 on bad arguments or if it cannot listen or report its port; otherwise runs until terminated.
 */
int main(int argc, char* argv[])
{
    char queueName[QUEUE_NAME_MAX];   // own copy of the name (contract section 11)
    HANDLE readyPipe = NULL;
    if (!ParseQueueProcArgs(argc, argv, queueName, sizeof(queueName), &readyPipe))
    {
        fprintf(stderr, "usage: OriginalQueueProc %s <name> %s <handle>\n",
            QUEUE_PROC_ARG_QUEUE, QUEUE_PROC_ARG_READY_PIPE);
        return 1;
    }

    // BUSY decision (a): the process listens from startup. In Step 5 it will answer devices
    // with BUSY until the integrity update is finished.
    SocketInit sockets;
    TcpListener listener;
    if (!sockets.IsInitialized() || !listener.Listen(0))
    {
        (void)ReportReadyPort(readyPipe, 0);   // only closes the pipe: the master sees the failure at once
        fprintf(stderr, "[OriginalQueueProc %s] cannot listen\n", queueName);
        return 1;
    }

    uint16_t port = listener.GetPort();   // the port the OS assigned to the port-0 listener
    if (!ReportReadyPort(readyPipe, port))
    {
        fprintf(stderr, "[OriginalQueueProc %s] cannot report port to the master\n", queueName);
        return 1;
    }
    printf("[OriginalQueueProc %s] listening on port %u\n", queueName, (unsigned int)port);

    // Step 2 placeholder: accept and close. Step 3 replaces this with AcceptThread + DeviceWorker.
    for (;;)
    {
        TcpConnection device;   // closed at the end of each iteration
        if (listener.Accept(&device))
        {
            printf("[OriginalQueueProc %s] device connected\n", queueName);
        }
    }
}
