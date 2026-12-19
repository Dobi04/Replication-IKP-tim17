#include "ProcessLauncher.h"
#include "QueueRegistry.h"

#include "Common/Constants.h"
#include "Common/MessageTypes.h"
#include "Common/Protocol.h"
#include "Common/QueueName.h"
#include "Common/Sync.h"
#include "Net/FrameIO.h"
#include "Net/SocketInit.h"
#include "Net/TcpConnection.h"
#include "Net/TcpListener.h"

#include <crtdbg.h>
#include <stdio.h>
#include <string.h>

/** @brief File name of the queue process; it is expected in the same folder as OriginalMaster.exe. */
#define QUEUE_PROC_EXECUTABLE "OriginalQueueProc.exe"

/** @brief Time for a client to send its whole CONNECT, and again for taking the reply. */
#define CLIENT_REQUEST_TIMEOUT_MS 5000
/** @brief Pause after a failed accept, so a persistent error does not make the loop spin. */
#define ACCEPT_RETRY_DELAY_MS 100
/**
 * @brief All queue processes together must have exited this long after the stop signal. They need at most
 * about 3 s (Original-QueueProc's drain); the whole shutdown must stay below 5 s.
 */
#define QUEUE_PROC_STOP_TIMEOUT_MS 4000
/** @brief Wait for a terminated process to be really gone. */
#define TERMINATE_WAIT_MS 500
/** @brief Exit code of the Debug build if the CRT heap still holds allocations at the end. */
#define EXIT_CODE_LEAK 3

/** @brief State shared by all client threads. The lock guards registry lookups and launches. */
struct MasterState
{
    QueueRegistry registry;
    ProcessLauncher launcher;
    CriticalSection lock;
    HANDLE stopEvent;   // manual reset, set by the console handler; not owned
    char queueProcPath[MAX_PATH];
};

/**
 * @brief Build the path of OriginalQueueProc.exe next to this executable into the caller's buffer.
 * @return false if the module path does not fit or has no folder part.
 */
static bool BuildQueueProcPath(char* path, DWORD capacity)
{
    DWORD length = GetModuleFileNameA(NULL, path, capacity);
    if (length == 0 || length >= capacity)
    {
        return false;   // error, or the path was truncated
    }
    char* lastSlash = strrchr(path, '\\');
    if (lastSlash == NULL)
    {
        return false;
    }
    lastSlash[1] = '\0';   // keep the folder, drop "OriginalMaster.exe"
    return strcat_s(path, capacity, QUEUE_PROC_EXECUTABLE) == 0;
}

/** @brief Return true once the master is shutting down. */
static bool IsStopping(const MasterState* master)
{
    return WaitForSingleObject(master->stopEvent, 0) == WAIT_OBJECT_0;
}

/** @brief Terminate a process and wait until it is gone, so its files and sockets are free. */
static void TerminateQueueProcess(const LaunchedProcess& process)
{
    if (!TerminateProcess(process.process, 1) ||
        WaitForSingleObject(process.process, TERMINATE_WAIT_MS) != WAIT_OBJECT_0)
    {
        printf("[OriginalMaster] could not terminate process %u: %lu\n",
            (unsigned int)process.processId, GetLastError());
    }
}

/**
 * @brief Return the port of a running queue process for queueName, launching it if needed.
 * The whole find-or-launch runs under one lock, so two CONNECTs for one queue never start two processes.
 * A registered process that has exited is launched again and its entry is updated.
 * Known limitation: a slow launch (up to QUEUE_PROC_READY_TIMEOUT_MS) also delays CONNECTs for other queues.
 * The shutdown ends a running launch, so a thread waiting for the lock gets it soon and then returns false.
 * @return false if the registry is full, the queue process cannot be started, or the master is stopping.
 */
static bool FindOrLaunchQueue(MasterState* master, const char* queueName, uint16_t* port)
{
    ScopedLock<CriticalSection> guard(master->lock);

    if (IsStopping(master))
    {
        return false;
    }
    const QueueRegistryEntry* entry = master->registry.Find(queueName);
    if (QueueRegistry::IsAlive(entry))
    {
        *port = entry->process.port;
        return true;
    }
    // Check before launching: a new name in a full registry would only start a process we must kill again.
    if (entry == NULL && master->registry.Size() >= MAX_REGISTERED_QUEUES)
    {
        printf("[OriginalMaster] registry full, refusing '%s'\n", queueName);
        return false;
    }

    LaunchedProcess launched = {};
    if (!master->launcher.Launch(master->queueProcPath, queueName, QUEUE_PROC_READY_TIMEOUT_MS,
            master->stopEvent, &launched))
    {
        printf("[OriginalMaster] failed to start queue process for '%s'\n", queueName);
        return false;
    }
    if (!master->registry.Register(queueName, launched))
    {
        // Register did not take the handles. Never leave an unregistered process running.
        TerminateQueueProcess(launched);
        CloseHandle(launched.process);
        CloseHandle(launched.stopEvent);
        return false;
    }

    printf("[OriginalMaster] queue '%s' -> process %u, port %u\n",
        queueName, (unsigned int)launched.processId, (unsigned int)launched.port);
    *port = launched.port;
    return true;
}

/** @brief Send ERROR_MSG with the given code. @return false if serialization or sending fails. */
static bool SendError(TcpConnection* connection, uint16_t errorCode)
{
    ErrorBody body;
    body.errorCode = errorCode;
    uint8_t bytes[ERROR_BODY_SIZE];
    return SerializeErrorBody(&body, bytes) &&
           WriteFrame(connection, (uint8_t)MessageType::ERROR_MSG, bytes, sizeof(bytes));
}

/** @brief Send CONNECT_REPLY with the queue process port. @return false if serialization or sending fails. */
static bool SendPort(TcpConnection* connection, uint16_t port)
{
    PortBody body;
    body.port = port;
    uint8_t bytes[CONNECT_REPLY_BODY_SIZE];
    return SerializePortBody(&body, bytes) &&
           WriteFrame(connection, (uint8_t)MessageType::CONNECT_REPLY, bytes, sizeof(bytes));
}

/**
 * @brief Serve one CONNECT request: read it, find or launch the queue, reply, return (caller closes).
 * A wrong message type or an invalid name gets ERROR_MSG(ERR_BAD_FRAME); a failed launch gets
 * ERROR_MSG(ERR_QUEUE_LAUNCH_FAILED). A client that does not send its request in time is dropped without a reply.
 */
static void HandleClient(MasterState* master, TcpConnection* connection)
{
    FrameHeader header;
    uint8_t body[CONNECT_BODY_SIZE];
    if (!connection->SetCancelEvent(master->stopEvent) || !connection->SetTimeout(CLIENT_REQUEST_TIMEOUT_MS) ||
        !ReadFrame(connection, &header, body, sizeof(body)))
    {
        return;   // broken or invalid frame, timeout or shutdown: the stream is out of sync, just close
    }

    QueueNameBody request;
    if (header.type != (uint8_t)MessageType::CONNECT || header.bodyLength != CONNECT_BODY_SIZE ||
        !DeserializeQueueNameBody(body, &request) || !IsValidQueueName(request.queueName))
    {
        if (!SendError(connection, ERR_BAD_FRAME) && !IsStopping(master))
        {
            printf("[OriginalMaster] failed to send ERROR_MSG\n");
        }
        return;
    }

    uint16_t port = 0;
    bool found = FindOrLaunchQueue(master, request.queueName, &port);
    // The launch may have taken longer than the request timeout, so the reply gets its own.
    bool ok = connection->SetTimeout(CLIENT_REQUEST_TIMEOUT_MS) &&
        (found ? SendPort(connection, port) : SendError(connection, ERR_QUEUE_LAUNCH_FAILED));
    if (!ok && !IsStopping(master))
    {
        printf("[OriginalMaster] failed to reply to CONNECT '%s'\n", request.queueName);
    }
}

/** @brief One accepted client and its thread; owned, joined and deleted by the accept loop's WorkerList. */
class ClientWorker : public JoinableWorker
{
public:
    explicit ClientWorker(MasterState* master) : master_(master) {}

    /** @brief Return the connection object to accept the client into; owned by the worker. */
    TcpConnection* Connection() { return &connection_; }

protected:
    void Run() override
    {
        HandleClient(master_, &connection_);
        connection_.Close();   // now, not when the accept loop gets to deleting the worker
    }

private:
    MasterState* master_;
    TcpConnection connection_;
};

/** @brief Accept one client and start its thread; false if accepting failed (not if none was waiting). */
static bool AcceptClient(MasterState* master, TcpListener* listener, WorkerList* clients)
{
    ClientWorker* client = new ClientWorker(master);
    AcceptResult result = listener->TryAccept(client->Connection());
    if (result != ACCEPT_OK)
    {
        delete client;
        return result == ACCEPT_NONE;
    }
    if (!clients->Start(client))
    {
        printf("[OriginalMaster] CreateThread failed: %lu\n", GetLastError());
        delete client;   // the thread never started, so the client is still ours
    }
    return true;
}

/**
 * @brief Accept clients until the stop event is set. One short-lived thread per CONNECT, so a slow client
 * cannot block the loop; finished threads are joined as soon as they end.
 * @return false if the loop cannot wait for clients.
 */
static bool AcceptClients(MasterState* master, TcpListener* listener, WorkerList* clients)
{
    // The wait reports the first signaled handle, so the stop event wins over waiting clients.
    HANDLE handles[3] = { master->stopEvent, clients->FinishedEvent(), listener->AcceptEvent() };
    if (handles[2] == NULL)
    {
        return false;
    }
    bool failing = false;
    for (;;)
    {
        // After a failure accept is tried again in any case: the event may not be set for that connection again.
        DWORD signaled = WaitForMultipleObjects(3, handles, FALSE, failing ? 0 : INFINITE);
        if (signaled == WAIT_FAILED)
        {
            return false;
        }
        if (signaled == WAIT_OBJECT_0)
        {
            return true;
        }
        if (signaled == WAIT_OBJECT_0 + 1)
        {
            clients->ReleaseFinished();
            continue;
        }

        if (AcceptClient(master, listener, clients))
        {
            failing = false;
            continue;
        }
        if (!failing)
        {
            printf("[OriginalMaster] accept failed; retrying every %u ms\n", (unsigned int)ACCEPT_RETRY_DELAY_MS);
            failing = true;   // log once, not on every attempt
        }
        (void)WaitForSingleObject(master->stopEvent, ACCEPT_RETRY_DELAY_MS);
    }
}

/**
 * @brief Ask every queue process to stop and wait for all of them with one common deadline.
 * A process that misses it is terminated. Called after every client thread was joined.
 */
static void StopQueueProcesses(QueueRegistry* registry, ULONGLONG deadline)
{
    for (uint32_t i = 0; i < registry->Size(); ++i)
    {
        const QueueRegistryEntry* entry = registry->At(i);
        if (!SetEvent(entry->process.stopEvent))
        {
            printf("[OriginalMaster] cannot signal the stop event of '%s': %lu\n", entry->name, GetLastError());
        }
    }
    for (uint32_t i = 0; i < registry->Size(); ++i)
    {
        const QueueRegistryEntry* entry = registry->At(i);
        ULONGLONG now = GetTickCount64();
        DWORD remaining = now < deadline ? (DWORD)(deadline - now) : 0;
        if (WaitForSingleObject(entry->process.process, remaining) != WAIT_OBJECT_0)
        {
            printf("[OriginalMaster] ERROR: queue '%s' (process %u) did not stop in time; terminating it\n",
                entry->name, (unsigned int)entry->process.processId);
            TerminateQueueProcess(entry->process);
            continue;
        }
        DWORD exitCode = 0;
        if (GetExitCodeProcess(entry->process.process, &exitCode))
        {
            printf("[OriginalMaster] queue '%s' (process %u) stopped, exit code %lu\n",
                entry->name, (unsigned int)entry->process.processId, exitCode);
        }
    }
}

/** @brief Create everything the master owns, serve clients, release everything. @return the exit code. */
static int RunMaster()
{
    MasterState master;
    master.stopEvent = ConsoleStop::Install();
    SocketInit sockets;   // declared before the listener and the clients, so WSACleanup comes after them
    if (master.stopEvent == NULL || !sockets.IsInitialized())
    {
        printf("[OriginalMaster] cannot install the console handler or start Winsock\n");
        return 1;
    }
    if (!BuildQueueProcPath(master.queueProcPath, MAX_PATH))
    {
        printf("[OriginalMaster] cannot build the queue process path\n");
        return 1;
    }

    TcpListener listener;
    if (!listener.Listen(ORIGINAL_MASTER_PORT))
    {
        printf("[OriginalMaster] cannot listen on port %u\n", (unsigned int)ORIGINAL_MASTER_PORT);
        return 1;
    }
    printf("[OriginalMaster] listening on port %u, queue process: %s\n",
        (unsigned int)ORIGINAL_MASTER_PORT, master.queueProcPath);

    WorkerList clients;
    bool ok = AcceptClients(&master, &listener, &clients);
    if (!ok)
    {
        printf("[OriginalMaster] the accept loop failed: %lu\n", GetLastError());
        (void)SetEvent(master.stopEvent);   // end the client threads the same way
    }

    ULONGLONG stopTick = GetTickCount64();
    printf("[OriginalMaster] shutting down\n");
    listener.Close();
    clients.JoinAll();   // the stop event ends their receives, sends and a launch in progress
    StopQueueProcesses(&master.registry, stopTick + QUEUE_PROC_STOP_TIMEOUT_MS);
    master.registry.Clear();
    printf("[OriginalMaster] stopped in %u ms\n", (unsigned int)(GetTickCount64() - stopTick));
    return ok ? 0 : 1;
}

/**
 * @brief OriginalMaster entry point: listen on ORIGINAL_MASTER_PORT and answer CONNECT requests until Ctrl+C,
 * Ctrl+Break or closing the console; then stop the queue processes and clean up.
 * @return 0 after a graceful stop; 1 if the console handler, Winsock, the queue process path or the listener
 *         cannot be set up; EXIT_CODE_LEAK (Debug build only) if CRT heap memory was not released.
 */
int main()
{
    int exitCode = RunMaster();

#ifdef _DEBUG
    // Every thread has been joined and everything allocated with new or malloc released. The static objects of
    // this process allocate nothing on the CRT heap, so each block listed here is a leak.
    (void)_CrtSetReportMode(_CRT_WARN, _CRTDBG_MODE_FILE | _CRTDBG_MODE_DEBUG);
    (void)_CrtSetReportFile(_CRT_WARN, _CRTDBG_FILE_STDERR);
    if (_CrtDumpMemoryLeaks())
    {
        fprintf(stderr, "[OriginalMaster] CRT leak check: memory was not released\n");
        return EXIT_CODE_LEAK;
    }
#endif
    return exitCode;
}
