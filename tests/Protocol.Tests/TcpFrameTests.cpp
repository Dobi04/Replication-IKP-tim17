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
