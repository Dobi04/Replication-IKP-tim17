#include "Common/Constants.h"
#include "Common/ReadyPipe.h"
#include "Net/FrameIO.h"
#include "Net/SocketInit.h"
#include "Net/TcpConnection.h"
#include "Net/TcpListener.h"

#include <stdio.h>

/**
 * @brief Copy-QueueProc entry point (temporary Step 2 version), started by CopyMaster as
 * "CopyQueueProc --queue <name> --ready-pipe <handle>".
 *
 * Listens on port 0, reports the assigned port through the ready pipe, then accepts the direct
 * connection from Original-QueueProc and keeps it open until the peer closes it.
 * Receiving DATA, the durable write and ACK are Step 3.
 * @return 1 on bad arguments or if it cannot listen or report its port; otherwise runs until terminated.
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

    SocketInit sockets;
    TcpListener listener;
    if (!sockets.IsInitialized() || !listener.Listen(0))
    {
        (void)ReportReadyPort(readyPipe, 0);   // only closes the pipe: the master sees the failure at once
        fprintf(stderr, "[CopyQueueProc %s] cannot listen\n", queueName);
        return 1;
    }

    uint16_t port = listener.GetPort();   // the port the OS assigned to the port-0 listener
    if (!ReportReadyPort(readyPipe, port))
    {
        fprintf(stderr, "[CopyQueueProc %s] cannot report port to the master\n", queueName);
        return 1;
    }
    printf("[CopyQueueProc %s] listening on port %u\n", queueName, (unsigned int)port);

    // Step 2: one connection at a time, kept open until Original-QueueProc closes it.
    // Frames are read and dropped; DATA -> durable write -> ACK is Step 3.
    for (;;)
    {
        TcpConnection connection;
        if (!listener.Accept(&connection))
        {
            continue;
        }
        printf("[CopyQueueProc %s] Original-QueueProc connected\n", queueName);

        FrameHeader header;
        uint8_t body[DATA_BODY_SIZE];
        while (ReadFrame(&connection, &header, body, sizeof(body)))
        {
        }
        printf("[CopyQueueProc %s] connection closed\n", queueName);
    }
}