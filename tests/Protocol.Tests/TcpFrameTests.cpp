#include <winsock2.h>

#include "Common/Sync.h"
#include "Common/ByteOrder.h"
#include "Common/MessageTypes.h"
#include "Common/Protocol.h"
#include "Net/FrameIO.h"
#include "Net/SocketInit.h"
#include "Net/TcpListener.h"

#include "../TestFramework.h"

#include <string.h>

struct FrameServerState
{
    TcpListener* listener;
    uint8_t expectedType;
    const uint8_t* expectedBody;
    uint32_t expectedLength;
    bool passed;
};

static DWORD WINAPI EchoFrameServer(LPVOID parameter)
{
    FrameServerState* state = static_cast<FrameServerState*>(parameter);
    TcpConnection connection;
    if (!state->listener->Accept(&connection))
    {
        return 1;
    }

    uint8_t body[512];
    FrameHeader header = {};
    if (!ReadFrame(&connection, &header, body, sizeof(body)) ||
        header.type != state->expectedType ||
        header.bodyLength != state->expectedLength ||
        (header.bodyLength > 0 &&
            memcmp(body, state->expectedBody, header.bodyLength) != 0))
    {
        return 2;
    }
    if (!WriteFrame(&connection, header.type, body, header.bodyLength))
    {
        return 3;
    }

    state->passed = true;
    return 0;
}

struct ReadFrameServerState
{
    TcpListener* listener;
    uint32_t capacity;
    bool expectedResult;
    bool passed;
};

static DWORD WINAPI ReadFrameServer(LPVOID parameter)
{
    ReadFrameServerState* state = static_cast<ReadFrameServerState*>(parameter);
    TcpConnection connection;
    if (!state->listener->Accept(&connection))
    {
        return 1;
    }

    uint8_t body[16] = {};
    FrameHeader header = {};
    const bool result = ReadFrame(&connection, &header, body, state->capacity);
    state->passed = result == state->expectedResult;
    return state->passed ? 0 : 2;
}

struct PendingAcceptState
{
    TcpListener* listener;
    Event* started;
    bool returnedFalse;
};

static DWORD WINAPI PendingAcceptThread(LPVOID parameter)
{
    PendingAcceptState* state = static_cast<PendingAcceptState*>(parameter);
    if (!state->started->Set())
    {
        return 1;
    }
    TcpConnection connection;
    state->returnedFalse = !state->listener->Accept(&connection);
    return state->returnedFalse ? 0 : 2;
}

static bool StartServer(TcpListener* listener, Thread* thread,
    LPTHREAD_START_ROUTINE function, void* state, uint16_t* port)
{
    if (!listener->Listen(0))
    {
        return false;
    }
    *port = listener->GetPort();
    if (*port == 0)
    {
        listener->Close();
        return false;
    }
    if (!thread->Start(function, state))
    {
        listener->Close();
        return false;
    }
    return true;
}

static bool ConnectOrStop(TcpConnection* client, uint16_t port,
    TcpListener* listener, Thread* thread)
{
    if (client->Connect("127.0.0.1", port))
    {
        return true;
    }
    listener->Close();
    if (thread->Join() != 0)
    {
        return false;
    }
    return false;
}

TEST(TcpFrameEchoesDataFrame)
{
    SocketInit socketInit;
    ASSERT_TRUE(socketInit.IsInitialized());

    const DataBody data = { 42, 7, 1.25f, 230.4f, 288.0f };
    uint8_t body[DATA_BODY_SIZE] = {};
    ASSERT_TRUE(SerializeDataBody(&data, body));

    TcpListener listener;
    Thread serverThread;
    FrameServerState server = {
        &listener, static_cast<uint8_t>(MessageType::DATA), body, sizeof(body), false
    };
    uint16_t port = 0;
    ASSERT_TRUE(StartServer(&listener, &serverThread, EchoFrameServer, &server, &port));

    TcpConnection client;
    ASSERT_TRUE(ConnectOrStop(&client, port, &listener, &serverThread));
    ASSERT_TRUE(WriteFrame(&client, static_cast<uint8_t>(MessageType::DATA), body, sizeof(body)));
    uint8_t echoed[DATA_BODY_SIZE] = {};
    FrameHeader header = {};
    ASSERT_TRUE(ReadFrame(&client, &header, echoed, sizeof(echoed)));
    ASSERT_EQ(header.type, static_cast<uint8_t>(MessageType::DATA));
    ASSERT_EQ(header.bodyLength, DATA_BODY_SIZE);
    ASSERT_EQ(memcmp(echoed, body, sizeof(body)), 0);
    ASSERT_EQ(serverThread.Join(), 0);
    ASSERT_TRUE(server.passed);
    return true;
}

TEST(TcpFrameEchoesEmptyBusyFrame)
{
    SocketInit socketInit;
    ASSERT_TRUE(socketInit.IsInitialized());

    TcpListener listener;
    Thread serverThread;
    FrameServerState server = {
        &listener, static_cast<uint8_t>(MessageType::BUSY), NULL, 0, false
    };
    uint16_t port = 0;
    ASSERT_TRUE(StartServer(&listener, &serverThread, EchoFrameServer, &server, &port));

    TcpConnection client;
    ASSERT_TRUE(ConnectOrStop(&client, port, &listener, &serverThread));
    ASSERT_TRUE(WriteFrame(&client, static_cast<uint8_t>(MessageType::BUSY), NULL, 0));
    FrameHeader header = {};
    ASSERT_TRUE(ReadFrame(&client, &header, NULL, 0));
    ASSERT_EQ(header.type, static_cast<uint8_t>(MessageType::BUSY));
    ASSERT_EQ(header.bodyLength, 0);
    ASSERT_EQ(serverThread.Join(), 0);
    ASSERT_TRUE(server.passed);
    return true;
}

TEST(TcpFrameReassemblesFragmentedHeaderAndBody)
{
    SocketInit socketInit;
    ASSERT_TRUE(socketInit.IsInitialized());

    const uint8_t body[12] = { 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12 };
    TcpListener listener;
    Thread serverThread;
    FrameServerState server = {
        &listener, static_cast<uint8_t>(MessageType::DATA), body, sizeof(body), false
    };
    uint16_t port = 0;
    ASSERT_TRUE(StartServer(&listener, &serverThread, EchoFrameServer, &server, &port));

    TcpConnection client;
    ASSERT_TRUE(ConnectOrStop(&client, port, &listener, &serverThread));
    const FrameHeader frameHeader = {
        PROTOCOL_VERSION, static_cast<uint8_t>(MessageType::DATA), sizeof(body)
    };
    uint8_t serializedHeader[FRAME_HEADER_SIZE] = {};
    ASSERT_TRUE(SerializeFrameHeader(&frameHeader, serializedHeader));
    ASSERT_TRUE(client.SendAll(serializedHeader, 3));
    Sleep(20);
    ASSERT_TRUE(client.SendAll(serializedHeader + 3, FRAME_HEADER_SIZE - 3));
    Sleep(20);
    ASSERT_TRUE(client.SendAll(body, 5));
    Sleep(20);
    ASSERT_TRUE(client.SendAll(body + 5, sizeof(body) - 5));

    uint8_t echoed[sizeof(body)] = {};
    FrameHeader receivedHeader = {};
    ASSERT_TRUE(ReadFrame(&client, &receivedHeader, echoed, sizeof(echoed)));
    ASSERT_EQ(receivedHeader.bodyLength, sizeof(body));
    ASSERT_EQ(memcmp(echoed, body, sizeof(body)), 0);
    ASSERT_EQ(serverThread.Join(), 0);
    ASSERT_TRUE(server.passed);
    return true;
}

TEST(TcpFrameRejectsConnectionClosedMidBody)
{
    SocketInit socketInit;
    ASSERT_TRUE(socketInit.IsInitialized());

    TcpListener listener;
    Thread serverThread;
    ReadFrameServerState server = { &listener, 16, false, false };
    uint16_t port = 0;
    ASSERT_TRUE(StartServer(&listener, &serverThread, ReadFrameServer, &server, &port));

    TcpConnection client;
    ASSERT_TRUE(ConnectOrStop(&client, port, &listener, &serverThread));
    const FrameHeader header = { PROTOCOL_VERSION, 7, 8 };
    uint8_t serializedHeader[FRAME_HEADER_SIZE] = {};
    ASSERT_TRUE(SerializeFrameHeader(&header, serializedHeader));
    ASSERT_TRUE(client.SendAll(serializedHeader, sizeof(serializedHeader)));
    const uint8_t partialBody[3] = { 1, 2, 3 };
    ASSERT_TRUE(client.SendAll(partialBody, sizeof(partialBody)));
    client.Close();
    ASSERT_EQ(serverThread.Join(), 0);
    ASSERT_TRUE(server.passed);
    return true;
}

TEST(TcpFrameRejectsConnectionClosedMidHeader)
{
    SocketInit socketInit;
    ASSERT_TRUE(socketInit.IsInitialized());

    TcpListener listener;
    Thread serverThread;
    ReadFrameServerState server = { &listener, 16, false, false };
    uint16_t port = 0;
    ASSERT_TRUE(StartServer(&listener, &serverThread, ReadFrameServer, &server, &port));

    TcpConnection client;
    ASSERT_TRUE(ConnectOrStop(&client, port, &listener, &serverThread));
    const uint8_t partialHeader[2] = { PROTOCOL_VERSION, 7 };
    ASSERT_TRUE(client.SendAll(partialHeader, sizeof(partialHeader)));
    client.Close();
    ASSERT_EQ(serverThread.Join(), 0);
    ASSERT_TRUE(server.passed);
    return true;
}

TEST(TcpFrameRejectsOversizedHeaderWithoutWaitingForBody)
{
    SocketInit socketInit;
    ASSERT_TRUE(socketInit.IsInitialized());

    TcpListener listener;
    Thread serverThread;
    ReadFrameServerState server = { &listener, 16, false, false };
    uint16_t port = 0;
    ASSERT_TRUE(StartServer(&listener, &serverThread, ReadFrameServer, &server, &port));

    TcpConnection client;
    ASSERT_TRUE(ConnectOrStop(&client, port, &listener, &serverThread));
    uint8_t header[FRAME_HEADER_SIZE] = { PROTOCOL_VERSION, 7, 0, 0, 0, 0 };
    WriteUint32Be(header + 2, MAX_FRAME_SIZE + 1u);
    ASSERT_TRUE(client.SendAll(header, sizeof(header)));
    ASSERT_EQ(serverThread.Join(), 0);
    ASSERT_TRUE(server.passed);
    client.Close();
    return true;
}

TEST(TcpFrameRejectsBodyLargerThanReceiverBuffer)
{
    SocketInit socketInit;
    ASSERT_TRUE(socketInit.IsInitialized());

    TcpListener listener;
    Thread serverThread;
    ReadFrameServerState server = { &listener, 4, false, false };
    uint16_t port = 0;
    ASSERT_TRUE(StartServer(&listener, &serverThread, ReadFrameServer, &server, &port));

    TcpConnection client;
    ASSERT_TRUE(ConnectOrStop(&client, port, &listener, &serverThread));
    const FrameHeader header = { PROTOCOL_VERSION, 7, 8 };
    uint8_t serializedHeader[FRAME_HEADER_SIZE] = {};
    ASSERT_TRUE(SerializeFrameHeader(&header, serializedHeader));
    ASSERT_TRUE(client.SendAll(serializedHeader, sizeof(serializedHeader)));
    ASSERT_EQ(serverThread.Join(), 0);
    ASSERT_TRUE(server.passed);
    client.Close();
    return true;
}

TEST(TcpFrameWriteRejectsInvalidArguments)
{
    SocketInit socketInit;
    ASSERT_TRUE(socketInit.IsInitialized());

    TcpConnection closedConnection;
    const uint8_t body = 1;
    ASSERT_TRUE(!WriteFrame(&closedConnection, 7, &body, 1));
    ASSERT_TRUE(!WriteFrame(NULL, 7, &body, 1));

    TcpListener listener;
    ASSERT_TRUE(listener.Listen(0));
    TcpConnection connected;
    ASSERT_TRUE(connected.Connect("127.0.0.1", listener.GetPort()));
    ASSERT_TRUE(!WriteFrame(&connected, 7, NULL, 1));
    ASSERT_TRUE(!WriteFrame(&connected, 7, &body, MAX_FRAME_SIZE + 1u));
    return true;
}

TEST(TcpListenerCloseUnblocksPendingAccept)
{
    SocketInit socketInit;
    ASSERT_TRUE(socketInit.IsInitialized());

    TcpListener listener;
    ASSERT_TRUE(listener.Listen(0));
    ASSERT_TRUE(listener.GetPort() != 0);

    Event started(false, false);
    PendingAcceptState state = { &listener, &started, false };
    Thread acceptThread;
    ASSERT_TRUE(acceptThread.Start(PendingAcceptThread, &state));
    ASSERT_EQ(started.Wait(1000), WAIT_OBJECT_0);
    Sleep(20);
    listener.Close();
    ASSERT_EQ(acceptThread.Join(), 0);
    ASSERT_TRUE(state.returnedFalse);
    ASSERT_TRUE(!listener.Accept(NULL));
    return true;
}

// ---------------------------------------------------------------------------------------------
// Step 6: time limits, cancel event and the event mode of TcpListener
// ---------------------------------------------------------------------------------------------

/** @brief Address that never answers (TEST-NET-1, reserved for documentation). */
#define SILENT_HOST "192.0.2.1"

/** @brief Connect a client and accept it: two ends of one loopback connection. */
static bool ConnectPair(TcpConnection* client, TcpConnection* server)
{
    TcpListener listener;
    return listener.Listen(0) && client->Connect("127.0.0.1", listener.GetPort()) && listener.Accept(server);
}

/** @brief Thread entry: set the event after 200 ms. */
static DWORD WINAPI CancelLater(LPVOID parameter)
{
    Sleep(200);
    return static_cast<Event*>(parameter)->Set() ? 0 : 1;
}

TEST(TcpConnectionTimeoutEndsReceive)
{
    SocketInit sockets;
    TcpConnection client;
    TcpConnection server;
    ASSERT_TRUE(ConnectPair(&client, &server));

    uint8_t bytes[4] = { 1, 2, 3, 4 };
    uint8_t received[4] = {};
    ASSERT_TRUE(server.SetTimeout(300));
    ASSERT_TRUE(client.SendAll(bytes, 2));   // a part of the data does not extend the limit
    ULONGLONG start = GetTickCount64();
    ASSERT_TRUE(!server.RecvAll(received, 4));
    ULONGLONG elapsed = GetTickCount64() - start;
    ASSERT_TRUE(elapsed >= 250 && elapsed < 1500);
    ASSERT_TRUE(!server.RecvAll(received, 1));   // the time is used up for later calls too

    // INFINITE removes the limit: a late message still arrives on the idle connection.
    ASSERT_TRUE(server.SetTimeout(INFINITE));
    ASSERT_TRUE(client.SendAll(bytes, 4));
    ASSERT_TRUE(server.RecvAll(received, 4));
    ASSERT_EQ(memcmp(received, bytes, 4), 0);
    return true;
}

TEST(TcpConnectionCancelEndsBlockedReceiveAndSend)
{
    SocketInit sockets;
    {
        TcpConnection client;
        TcpConnection server;
        ASSERT_TRUE(ConnectPair(&client, &server));
        Event cancel(true, false);
        ASSERT_TRUE(server.SetCancelEvent(cancel.Handle()));
        Thread thread;
        ASSERT_TRUE(thread.Start(CancelLater, &cancel));
        uint8_t byte = 0;
        ULONGLONG start = GetTickCount64();
        bool ok = server.RecvAll(&byte, 1);
        ULONGLONG elapsed = GetTickCount64() - start;
        ASSERT_EQ(thread.Join(), 0u);
        ASSERT_TRUE(!ok);
        ASSERT_TRUE(elapsed >= 150 && elapsed < 1500);
        ASSERT_TRUE(client.SendAll(&byte, 1));
        ASSERT_TRUE(!server.RecvAll(&byte, 1));   // data that is already waiting does not hide the stop signal
    }
    {
        TcpConnection client;
        TcpConnection server;
        ASSERT_TRUE(ConnectPair(&client, &server));
        Event cancel(true, false);
        ASSERT_TRUE(server.SetCancelEvent(cancel.Handle()));
        Thread thread;
        ASSERT_TRUE(thread.Start(CancelLater, &cancel));
        // The client never reads, so the socket buffers fill up and the send blocks.
        static uint8_t block[1024 * 1024];
        ULONGLONG start = GetTickCount64();
        bool ok = true;
        for (int i = 0; ok && i < 1000; ++i)
        {
            ok = server.SendAll(block, sizeof(block));
        }
        ULONGLONG elapsed = GetTickCount64() - start;
        ASSERT_EQ(thread.Join(), 0u);
        ASSERT_TRUE(!ok);
        ASSERT_TRUE(elapsed >= 150 && elapsed < 1500);
    }
    return true;
}

TEST(TcpConnectionLimitedConnect)
{
    SocketInit sockets;
    TcpListener listener;
    ASSERT_TRUE(listener.Listen(0));

    // Host names and addresses work with a limit, and the connection is an ordinary blocking one afterwards.
    const char* hosts[] = { "127.0.0.1", "localhost" };
    for (int i = 0; i < 2; ++i)
    {
        TcpConnection client;
        TcpConnection server;
        ASSERT_TRUE(client.SetTimeout(5000));
        ASSERT_TRUE(client.Connect(hosts[i], listener.GetPort()));
        ASSERT_TRUE(client.SetTimeout(INFINITE));
        ASSERT_TRUE(listener.Accept(&server));
        uint8_t byte = 7;
        ASSERT_TRUE(server.SendAll(&byte, 1));
        byte = 0;
        ASSERT_TRUE(client.RecvAll(&byte, 1));
        ASSERT_EQ(byte, 7);
    }

    uint16_t freePort = listener.GetPort();
    listener.Close();
    TcpConnection refused;
    ASSERT_TRUE(refused.SetTimeout(10000));
    ASSERT_TRUE(!refused.Connect("127.0.0.1", freePort));

    // A host that does not answer: the connect ends at the time limit, or at once when it is cancelled.
    TcpConnection silent;
    ASSERT_TRUE(silent.SetTimeout(400));
    ULONGLONG start = GetTickCount64();
    ASSERT_TRUE(!silent.Connect(SILENT_HOST, 6000));
    ASSERT_TRUE(GetTickCount64() - start < 1500);

    Event cancel(true, false);
    Thread thread;
    ASSERT_TRUE(silent.SetTimeout(INFINITE));
    ASSERT_TRUE(silent.SetCancelEvent(cancel.Handle()));
    ASSERT_TRUE(thread.Start(CancelLater, &cancel));
    start = GetTickCount64();
    bool connected = silent.Connect(SILENT_HOST, 6000);
    ULONGLONG elapsed = GetTickCount64() - start;
    ASSERT_EQ(thread.Join(), 0u);
    ASSERT_TRUE(!connected);
    ASSERT_TRUE(elapsed < 1500);

    // The name query is cancellable too ("invalid" is a reserved top-level domain).
    start = GetTickCount64();
    ASSERT_TRUE(!silent.Connect("no-such-host.invalid", 6000));   // the event is still set
    ASSERT_TRUE(GetTickCount64() - start < 1500);
    return true;
}

TEST(TcpListenerTryAcceptReturnsBlockingSockets)
{
    SocketInit sockets;
    TcpListener listener;
    TcpConnection none;
    ASSERT_TRUE(listener.AcceptEvent() == NULL);               // not listening
    ASSERT_EQ(listener.TryAccept(&none), ACCEPT_FAILED);
    ASSERT_TRUE(listener.Listen(0));
    ASSERT_EQ(listener.TryAccept(&none), ACCEPT_FAILED);       // not in event mode
    HANDLE accepted = listener.AcceptEvent();
    ASSERT_TRUE(accepted != NULL);
    ASSERT_TRUE(listener.AcceptEvent() == accepted);
    ASSERT_EQ(listener.TryAccept(&none), ACCEPT_NONE);
    ASSERT_EQ(WaitForSingleObject(accepted, 50), (DWORD)WAIT_TIMEOUT);

    // Three connections waiting at once: one wake-up and one TryAccept each, none is lost.
    TcpConnection clients[3];
    TcpConnection servers[3];
    for (int i = 0; i < 3; ++i)
    {
        ASSERT_TRUE(clients[i].Connect("127.0.0.1", listener.GetPort()));
    }
    for (int i = 0; i < 3; ++i)
    {
        ASSERT_EQ(WaitForSingleObject(accepted, 2000), (DWORD)WAIT_OBJECT_0);
        ASSERT_EQ(listener.TryAccept(&servers[i]), ACCEPT_OK);
    }
    ASSERT_EQ(listener.TryAccept(&none), ACCEPT_NONE);

    // A socket that was still non-blocking would fail at once with WSAEWOULDBLOCK instead of waiting.
    uint8_t byte = 9;
    struct Receiver
    {
        TcpConnection* connection;
        bool ok;
        static DWORD WINAPI Main(LPVOID parameter)
        {
            Receiver* receiver = static_cast<Receiver*>(parameter);
            uint8_t received = 0;
            receiver->ok = receiver->connection->RecvAll(&received, 1) && received == 9;
            return 0;
        }
    } receiver = { &servers[0], false };
    Thread receiving;
    ASSERT_TRUE(receiving.Start(Receiver::Main, &receiver));
    Sleep(150);   // the receive starts before there is any data
    bool sent = clients[0].SendAll(&byte, 1);
    ASSERT_EQ(receiving.Join(), 0u);
    ASSERT_TRUE(sent);
    ASSERT_TRUE(receiver.ok);
    return true;
}
