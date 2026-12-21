# Step 1 - Repository Status (Member A: Common / Net)

Status date: 2026-12-03
Branch: `a/step-1-common-net` (based on `development`)

## 1. Scope

Step 1 for Member A covers the core libraries `Common` and `Net` and their real tests in `Protocol.Tests`:

- big-endian byte order serialization (`ByteOrder`);
- CRC-32 (IEEE 802.3) for the log record format (`Crc32`);
- serialization and validation of the frame header and all message bodies (`Protocol`);
- WinSock TCP connection and listener wrappers (`SocketInit`, `TcpConnection`, `TcpListener`);
- complete-frame read/write over TCP (`FrameIO`).

Member B's Step 1 work (`DataStructures`, `Storage`) is not part of this branch.

## 2. Commits

| Commit | Description |
|---|---|
| `792156f` | `fix(common): implement big-endian byte order serialization` |
| `e92882a` | `feat(common): add CRC-32 IEEE implementation` |
| `379e4e6` | `feat(protocol): serialize and validate protocol headers and bodies` |
| `b996b3e` | `feat(net): implement WinSock TCP connections and listeners` |
| `8b3eb30` | `feat(net): add framed TCP read and write operations` |
| `15336df` | `test(protocol): cover serialization and loopback TCP framing` |
| `89d384a` | `docs(common): restore big-endian wording in ByteOrder comments` |
| `5bb675d` | `fix(net): stop logging expected shutdown failures on close` |
| `36f85cc` | `test(protocol): document provisional empty queue name behavior` |

## 3. Implemented Components

### 3.1 `Common`

| File | Content |
|---|---|
| `ByteOrder.h/.cpp` | `Write/ReadUint16Be`, `Write/ReadUint32Be`, `Write/ReadUint64Be`, `Write/ReadFloat32Be` (IEEE-754 bits, big-endian). Caller-owned buffers, no allocation. |
| `Crc32.cpp` | `Crc32(data, length)`: CRC-32 (IEEE 802.3), declared in `LogFormat.h`. |
| `Protocol.cpp` | `Serialize/Deserialize` for `FrameHeader`, `DataBody`, `AckBody`, `QueueNameBody`, `PortBody`, `ResponseHeader`, `ErrorBody`. All functions return `false` on `NULL` arguments or invalid values and leave outputs unchanged on failure. |

Validation rules in `Protocol`:

- `FrameHeader`: version must be `1`, type must be a known message type, body length at most 1 MiB;
- `QueueNameBody`: exactly 128 B, zero-padded, must contain a null terminator (name at most 127 bytes);
- `ResponseHeader`: `count` at most the integrity batch size (500), `isLast` is `0` or `1`.

### 3.2 `Net`

| File | Content |
|---|---|
| `SocketInit.h/.cpp` | RAII wrapper for `WSAStartup`/`WSACleanup`; `IsInitialized()` reports the result. |
| `TcpConnection.h/.cpp` | Owns one socket: `Connect(host, port)`, `Attach(socket)`, `SendAll`, `RecvAll` (exact length, `false` on close or error), `Close()`. Non-copyable. |
| `TcpListener.h/.cpp` | `Listen(port)` (port `0` lets the OS choose), `GetPort()`, `Accept(outConnection)`, `Close()` (unblocks a pending `Accept`). Non-copyable. |
| `FrameIO.h/.cpp` | `WriteFrame(connection, type, body, length)` and `ReadFrame(connection, header, buffer, capacity)`. After `ReadFrame` returns `false` the stream is out of sync and the caller must close the connection. Concurrent writes on one connection require external locking. |

`Close()` behavior:

- `TcpListener::Close()` calls only `closesocket` (a listening socket is never connected, so `shutdown` would only fail with `WSAENOTCONN`);
- `TcpConnection::Close()` calls `shutdown(SD_BOTH)` to wake a thread blocked in `recv`, then `closesocket`; `WSAENOTCONN` from `shutdown` is not logged.

### 3.3 Project Changes

| Project | Change |
|---|---|
| `Common.vcxproj` (+ `.filters`) | Added `Crc32.cpp` and registered the existing `LogFormat.h`. |
| `Protocol.Tests.vcxproj` (+ `.filters`) | Added `TcpFrameTests.cpp` and a `ProjectReference` to `Net`. |

No `.sln` changes. No files owned by Member B were modified.

## 4. x64 Debug Build

Command run:

```powershell
& "C:\Program Files\Microsoft Visual Studio\18\MSBuild\Current\Bin\MSBuild.exe" Replication.sln /m /t:Rebuild /p:Configuration=Debug /p:Platform=x64
```

Result: **Build succeeded**, **0 errors**, **0 warnings**.

The 12 C4100 warnings from stub parameters in `Protocol.cpp` reported in Step 0 are resolved by the Protocol implementation.

## 5. Tests

`bin\x64\Debug\Protocol.Tests.exe` was run with a 60-second timeout: exit code `0`, **34 PASS, 0 FAIL**.

The Step 0 placeholder tests in `ByteOrderTests.cpp` and `FrameTests.cpp` (`ASSERT_TRUE(true)`) were replaced by real tests.

| File | Count | Tests |
|---|---|---|
| `ByteOrderTests.cpp` | 7 | `Uint16BigEndianAndBoundaries`, `Uint32BigEndianAndBoundaries`, `Uint64BigEndianAndBoundaries`, `Float32ExactBigEndianBytes`, `Float32BitExactRoundTrip`, `Crc32KnownVectors`, `Crc32ChangesAfterSingleBitFlip` |
| `FrameTests.cpp` | 15 | `FrameHeaderExactBytesAndRoundTrip`, `FrameHeaderRejectsInvalidValuesWithoutChangingOutputs`, `FrameHeaderAcceptsMaximumLengthAndRejectsNull`, `DataBodyExactBytesAndRoundTrip`, `DataBodyRejectsNull`, `AckBodyRoundTrip`, `AckBodyRejectsNull`, `QueueNameBodyRoundTripAndZeroPadding`, `QueueNameBodyAcceptsLongestAndEmptyNames`, `QueueNameBodyRejectsMissingTerminatorWithoutChangingOutputs`, `PortBodyBigEndianRoundTrip`, `PortBodyRejectsNull`, `ResponseHeaderAcceptsMaximumAndEmptyLastBatch`, `ResponseHeaderRejectsInvalidValuesWithoutChangingOutputs`, `ErrorBodyBigEndianRoundTrip` |
| `TcpFrameTests.cpp` | 9 | `TcpFrameEchoesDataFrame`, `TcpFrameEchoesEmptyBusyFrame`, `TcpFrameReassemblesFragmentedHeaderAndBody`, `TcpFrameRejectsConnectionClosedMidBody`, `TcpFrameRejectsConnectionClosedMidHeader`, `TcpFrameRejectsOversizedHeaderWithoutWaitingForBody`, `TcpFrameRejectsBodyLargerThanReceiverBuffer`, `TcpFrameWriteRejectsInvalidArguments`, `TcpListenerCloseUnblocksPendingAccept` |
| `SyncTests.cpp` | 3 | `SyncTwoThreadsIncrementCounter`, `SyncEventTimeoutAndSignal`, `SyncThreadJoinWaitsForCompletion` (unchanged from Step 0) |

TCP tests run on loopback with a listener on port `0`.

## 6. Items for Member B to Review

| Item | Reason |
|---|---|
| `Crc32` in `Common` | Implements the function declared in the shared `LogFormat.h`; `Storage` will use it for log records. Answers contract open question 6: B should confirm that it matches the log format (CRC-32 IEEE 802.3, stored big-endian, over the type byte and the payload). |
| `LogFormat.h` registered in `Common.vcxproj` | Project file only; the header content is unchanged. |
| `Protocol` validation rules | Shared protocol behavior (Section 3.1); no changes to `Protocol.h`, `Constants.h` or `MessageTypes.h`. |

## 7. Open Questions and Known Limitations

| Item | Owner | Plan |
|---|---|---|
| Empty queue name is accepted by `Serialize/DeserializeQueueNameBody` | A and B | Provisional; the contract decision is open. `ClientLib.Connect` is expected to validate names in Step 2. Only the assertion block in `QueueNameBodyAcceptsLongestAndEmptyNames` needs updating if the decision changes. |
| Contract open questions 1-5 and 7 (`PROTOCOL_CONTRACT.md`, Section 12) | A and B | Not changed in Step 1; approvals table still empty. |
| TCP tests have no RAII cleanup guards | A | A failing assertion can leave a socket or thread open until process exit; acceptable for now, not in scope of Step 1. |
| `tests/Protocol.Tests/main.cpp` still contains a stale `// TODO: Run the test suite.` comment | A | The runner works; cosmetic cleanup only. |
| Remaining `ASSERT_TRUE(true)` placeholders: 7 in `DataStructures.Tests`/`Storage.Tests` (B, Step 1), 2 in `StressTests` (A, Step 7) | A and B | Replaced in the planned steps. |

## 8. Next Step

Step 2: master processes and pairing (`OriginalMaster`, `ClientLib.Connect`, queue name validation).
