#include "Common/Constants.h"
#include "Common/ReadyPipe.h"
#include "Net/SocketInit.h"
#include "Net/TcpListener.h"

#include "AcceptThread.h"
#include "AckThread.h"
#include "QueueProcContext.h"
#include "SenderThread.h"

#include <stdio.h>

/**
 * @brief Original-QueueProc entry point (Step 3 version), started by OriginalMaster as
 * "OriginalQueueProc --queue <name> --ready-pipe <handle>".
 *
 * Listens on port 0, starts the sender and ACK threads, reports the assigned port through the
 * ready pipe, and then the main thread becomes the accept thread (one DeviceWorker per device).
 * With N connected devices the process has N + 3 threads: N workers, accept (main), sender, ACK.
 * @return 1 on bad arguments or if it cannot listen, start its threads or report its port;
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

    // BUSY decision (a): the process listens from startup. In Step 5 it will answer devices
    // with BUSY until the integrity update is finished.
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
    if (!ReportReadyPort(readyPipe, port))
    {
        fprintf(stderr, "[OriginalQueueProc %s] cannot report port to the master\n", context.queueName);
        return 1;
    }
    printf("[OriginalQueueProc %s] listening on port %u\n", context.queueName, (unsigned int)port);

    AcceptThread acceptor;
    acceptor.Run(&listener, &context);   // the main thread is the accept thread; does not return in Step 3
    return 0;
}
