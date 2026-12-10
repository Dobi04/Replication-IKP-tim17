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

#include <stdio.h>
#include <string.h>

/** @brief File name of the queue process; it is expected in the same folder as OriginalMaster.exe. */
#define QUEUE_PROC_EXECUTABLE "OriginalQueueProc.exe"

/** @brief State shared by all client threads. The lock guards registry lookups and launches. */
struct MasterState
{
    QueueRegistry registry;
    ProcessLauncher launcher;
    CriticalSection lock;
    char queueProcPath[MAX_PATH];
};

/** @brief One accepted client; created by the accept loop, deleted by its own thread. */
struct ClientContext
{
    MasterState* master;
    TcpConnection connection;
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

/** @brief Return true if a process with this ID is still running; false if it exited or cannot be opened. */
static bool IsProcessAlive(uint32_t processId)
{
    HANDLE process = OpenProcess(SYNCHRONIZE, FALSE, processId);
    if (process == NULL)
    {
        return false;
    }
    bool alive = WaitForSingleObject(process, 0) == WAIT_TIMEOUT;   // a process handle is signaled once it exits
    CloseHandle(process);
    return alive;
}

/** @brief Terminate a process we started but cannot register. Failures are only logged. */
static void TerminateQueueProcess(uint32_t processId)
{
    HANDLE process = OpenProcess(PROCESS_TERMINATE, FALSE, processId);
    if (process == NULL || !TerminateProcess(process, 1))
    {
        printf("[OriginalMaster] could not terminate process %u\n", (unsigned int)processId);
    }
    if (process != NULL)
    {
        CloseHandle(process);
    }
}

/**
 * @brief Return the port of a running queue process for queueName, launching it if needed.
 * The whole find-or-launch runs under one lock, so two CONNECTs for one queue never start two processes.
 * A registered process that has exited is launched again and its entry is updated.
 * Known limitation: a slow launch (up to QUEUE_PROC_READY_TIMEOUT_MS) also delays CONNECTs for other queues.
 * @return false if the registry is full or the queue process cannot be started.
 */
static bool FindOrLaunchQueue(MasterState* master, const char* queueName, uint16_t* port)
{
    ScopedLock<CriticalSection> guard(master->lock);

    const QueueRegistryEntry* entry = master->registry.Find(queueName);
    if (entry != NULL && IsProcessAlive(entry->processId))
    {
        *port = entry->port;
        return true;
    }
    // Check before launching: a new name in a full registry would only start a process we must kill again.
    if (entry == NULL && master->registry.Size() >= MAX_REGISTERED_QUEUES)
    {
        printf("[OriginalMaster] registry full, refusing '%s'\n", queueName);
        return false;
    }

    uint32_t processId = 0;
    uint16_t newPort = 0;
    if (!master->launcher.Launch(master->queueProcPath, queueName, QUEUE_PROC_READY_TIMEOUT_MS,
            &processId, &newPort))
    {
        printf("[OriginalMaster] failed to start queue process for '%s'\n", queueName);
        return false;
    }
    if (!master->registry.Register(queueName, newPort, processId))
    {
        TerminateQueueProcess(processId);   // never leave an unregistered process running
        return false;
    }

    printf("[OriginalMaster] queue '%s' -> process %u, port %u\n",
        queueName, (unsigned int)processId, (unsigned int)newPort);
    *port = newPort;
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
 * ERROR_MSG(ERR_QUEUE_LAUNCH_FAILED).
 */
static void HandleClient(MasterState* master, TcpConnection* connection)
{
    FrameHeader header;
    uint8_t body[CONNECT_BODY_SIZE];
    if (!ReadFrame(connection, &header, body, sizeof(body)))
    {
        return;   // broken or invalid frame: the stream is out of sync, just close
    }

    QueueNameBody request;
    if (header.type != (uint8_t)MessageType::CONNECT || header.bodyLength != CONNECT_BODY_SIZE ||
        !DeserializeQueueNameBody(body, &request) || !IsValidQueueName(request.queueName))
    {
        if (!SendError(connection, ERR_BAD_FRAME))
        {
            printf("[OriginalMaster] failed to send ERROR_MSG\n");
        }
        return;
    }

    uint16_t port = 0;
    bool ok = FindOrLaunchQueue(master, request.queueName, &port)
        ? SendPort(connection, port)
        : SendError(connection, ERR_QUEUE_LAUNCH_FAILED);
    if (!ok)
    {
        printf("[OriginalMaster] failed to reply to CONNECT '%s'\n", request.queueName);
    }
}

/** @brief Thread entry for one client. Takes ownership of the ClientContext and deletes it. */
static DWORD WINAPI ClientThread(LPVOID parameter)
{
    ClientContext* client = static_cast<ClientContext*>(parameter);
    HandleClient(client->master, &client->connection);
    delete client;   // also closes the connection
    return 0;
}

/**
 * @brief OriginalMaster entry point: listen on ORIGINAL_MASTER_PORT and answer CONNECT requests.
 * @return 1 if Winsock, the queue process path or the listener cannot be set up; otherwise runs forever.
 */
int main()
{
    SocketInit sockets;
    if (!sockets.IsInitialized())
    {
        printf("[OriginalMaster] WSAStartup failed\n");
        return 1;
    }

    // Static: client threads are detached and may still use it; it must outlive every one of them.
    static MasterState master;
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

    // One short-lived thread per CONNECT, so a slow client cannot block the accept loop.
    // Graceful shutdown is Step 6.
    for (;;)
    {
        ClientContext* client = new ClientContext();
        client->master = &master;
        if (!listener.Accept(&client->connection))
        {
            delete client;
            continue;
        }

        HANDLE thread = CreateThread(NULL, 0, ClientThread, client, 0, NULL);
        if (thread == NULL)
        {
            printf("[OriginalMaster] CreateThread failed: %lu\n", GetLastError());
            delete client;   // the thread never started, so the context is still ours
            continue;
        }
        CloseHandle(thread);   // detached: the thread deletes its own context
    }
}
