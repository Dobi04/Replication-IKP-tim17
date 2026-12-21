# Step 5 - Repository Status (Member A: integrity update, BUSY, GetMessages)

Status date: 2026-12-18
Branch: `a/step-5-integrity-update` (based on `development` at `c1c1254`, after PR #10 was merged)
State: committed on this branch; pull request to `development` for review by Member B.

## 1. Scope

Step 5 for Member A adds the Original side of the integrity update and message retrieval:

- integrity update at startup: `GET_MESSAGES`, `RESPONSE` packets, staging file, and
  `nextMessageId = max(maxIdCopy, maxIdLocal) + 1`;
- device handshake (`CONNECT` on the queue-process connection) with `BUSY` until the queue is synchronized;
- `ClientLib.Connect` retries on `BUSY`; `ClientLib.GetMessages` returns all messages stored by the Copy;
- contract Sections 7, 12 (item 5) and 13 updated as proposals for Member B;
- tests, including milestone M4, against the test double for the Copy side.

Not included: graceful shutdown and UMDH (Step 6), stress-test reports (Step 7). Member B's files and the
`.sln` were not changed. `HashMap` and `Storage` are not used: nothing in this step needs a lookup by key.

## 2. Components

### 2.1 `Original-QueueProc`

| File | Change |
|---|---|
| `IntegrityUpdate.h/.cpp` (was an empty stub) | One update attempt: `Begin` (truncates the staging file), `ProcessPacket`, `IsComplete`, `Abort`; the "synchronized" flag; `ParseResponsePacket` validates every `RESPONSE`. |
| `GetMessagesRelay.h/.cpp` (new) | Hands `RESPONSE` packets from the ACK thread to the device worker that asked, one packet and one transfer at a time. |
| `SenderThread.h/.cpp` | Runs the integrity update on the first session, then sends `DATA`. Sends `GET_MESSAGES` for devices. `RESPONSE_TIMEOUT_MS` (5000) and `INTEGRITY_SETTLE_MS` (100). |
| `AckThread.h/.cpp` | Reads `ACK` and `RESPONSE` in any mix and routes `RESPONSE` to the update or to the relay. |
| `DeviceWorker.h/.cpp` | Handshake, `DEVICE_DATA`, `GET_MESSAGES`. |
| `CopyLink.h/.cpp` | `SendGetMessages`. |
| `PendingQueue.h/.cpp` | `RaiseNextMessageId`; the next ID never goes down. |
| `LocalLog.h/.cpp` | `BuildDataFilePath`, so the staging file uses the same folder rules as the log. |
| `QueueProcContext.h`, `main.cpp` | New members `devicePort`, `integrity`, `relay`; staging path; the Step 4 TODO is gone. |

### 2.2 `ClientLib`

`Connect` does the handshake and retries while the queue is `BUSY`, for at most `CONNECT_BUSY_TIMEOUT_MS`
(10000 ms, in `ClientLib.h`). `GetMessages` reads and validates the packets into one `malloc` array of
`DataBody`. The public signatures did not change.

## 3. Startup Sequence

```mermaid
sequenceDiagram
    participant D as Device / ClientLib
    participant W as DeviceWorker
    participant S as Sender thread
    participant K as ACK thread
    participant C as Copy-QueueProc
    Note over S: main: read LocalLog, listen, report port
    D->>W: CONNECT(queue)
    W-->>D: BUSY, close
    S->>C: pair, then open the direct connection
    S->>S: Begin (truncate staging file)
    S->>C: GET_MESSAGES
    loop until isLast = 1
        C->>K: RESPONSE (up to 500 records)
        K->>K: validate, write to staging file, update maxIdCopy
    end
    K->>S: senderWake (update complete)
    S->>S: wait 100 ms, link still valid
    S->>S: next ID = max(maxIdCopy, maxIdLocal) + 1, mark synchronized
    S->>C: DATA (recovered pending messages first)
    D->>W: CONNECT(queue), repeated after 200 ms
    W-->>D: CONNECT_REPLY(own port)
```

If the link breaks, a packet is invalid, or no packet arrives for 5 s, the sender closes the connection, drops
the attempt, pairs again every 500 ms and starts from the beginning. Devices keep getting `BUSY`. After one
successful update it is never repeated in the same process; later reconnects use the Step 4 resend.

### 3.1 Staging File

`<data folder>\<queue>.integrity`, next to the `LocalLog`. It holds the 24 B `DataBody` records exactly as
received, in arrival order, without a header or CRC. It is truncated at every attempt and written packet by
packet, so memory use is one 12 KB packet regardless of the number of messages. It is not flushed, is never
read back by the process, and is not a source of truth; it stays on disk until the next start.

## 4. GetMessages Relay

```mermaid
sequenceDiagram
    participant D as Device / ClientLib
    participant W as DeviceWorker
    participant S as Sender thread
    participant K as ACK thread
    participant C as Copy-QueueProc
    D->>W: GET_MESSAGES
    W->>S: Request (waits for its turn), senderWake
    S->>C: GET_MESSAGES
    loop until isLast = 1
        C->>K: RESPONSE
        K->>W: Deliver (one packet buffer)
        W->>D: RESPONSE
    end
    Note over K,W: Link broken: the worker sends ERROR_MSG(ERR_PEER_UNAVAILABLE)
```

- Each socket keeps one reader and one writer: only the sender writes to the Copy, only the ACK thread reads
  from it, and only the device's own worker uses the device socket.
- The ACK thread does not write to the device. It waits at most 2 s (`RELAY_DEVICE_TIMEOUT_MS`) for the worker
  to take the previous packet; after that the device is dropped from the transfer and the remaining packets
  are discarded, so a device that does not read cannot stop replication.
- The ACK timeout is suspended during a transfer, because ACKs can be queued behind `RESPONSE` packets.
  `RESPONSE_TIMEOUT_MS` watches the link instead, and the ACK timeout counts again from the end.

### 4.1 Locks and Events Added in Step 5

| Shared data | Protection |
|---|---|
| Update attempt, counters, staging file | `IntegrityUpdate::lock_` |
| "Synchronized" flag | `Interlocked*`; set once by the sender, read by every device worker |
| Transfer state, attached request | `GetMessagesRelay::lock_`, held only for short in-memory work |
| Turn of the next requester | `GetMessagesRelay::idle_` (manual reset) |
| Packet or failure ready for the worker | `RelayRequest::changed` (auto reset) |
| Packet buffer free for the ACK thread | `GetMessagesRelay::slotFree_` (auto reset) |

The new locks are never held while another lock is taken. The process keeps **N + 3** threads.

## 5. Device Handshake

| First frame from the device | Reply | Connection |
|---|---|---|
| `CONNECT`, right name, synchronized | `CONNECT_REPLY` (own port) | Open |
| `CONNECT`, right name, not synchronized | `BUSY` | Closed |
| `CONNECT` with a wrong name or body, or another type | `ERROR_MSG(ERR_BAD_FRAME)` | Closed |

## 6. Contract and Project Changes

| Item | Change |
|---|---|
| Contract Section 7 | Rewritten: order at startup, packet validation, staging file, option (a), restart rules. |
| Contract Section 12, item 5 | Marked as resolved by option (a), awaiting B's review. |
| Contract Section 13.4 | `GET_MESSAGES` / `RESPONSE` on the direct connection, mixing with `ACK`, timeouts. "Devices are accepted while the Copy is down" now holds only after the first synchronization. |
| Contract Section 13.5 (new) | Device connection: handshake, `DEVICE_DATA`, `GET_MESSAGES`. |
| `OriginalQueueProc.vcxproj` (+ `.filters`) | Added `GetMessagesRelay.h/.cpp`. |
| `Protocol.Tests.vcxproj` (+ `.filters`) | Added `IntegrityUpdateTests.cpp`; compiles `IntegrityUpdate.cpp` directly. |

Sections 2 and 3 of the contract were outside this task and still call the `BUSY` sender undecided; Section
13.5 lists the additions. No approval box was changed.

## 7. x64 Debug Build

```bash
"/c/Program Files/Microsoft Visual Studio/18/MSBuild/Current/Bin/MSBuild.exe" Replication.sln -p:Configuration=Debug -p:Platform=x64 -m -v:minimal
```

Result (full rebuild): **0 errors, 0 warnings**.

## 8. Tests

`bin\x64\Debug\Protocol.Tests.exe`, after checking that no `OriginalMaster.exe` / `OriginalQueueProc.exe` was
running, with a 900 s limit: **96 PASS, 0 FAIL**, exit code 0, in 3 consecutive runs (77 s, 75 s, 76 s).
96 = 76 from Steps 1-4 + 20 new. `DataStructures.Tests.exe`: 33 PASS, 0 FAIL. `Storage.Tests.exe`: 19 PASS,
0 FAIL (one run each). Afterwards no `OriginalMaster.exe` / `OriginalQueueProc.exe` was running and no
`%TEMP%\ikp17-*` folder was left.

### 8.1 Integrity Update Time, 10,000 Messages (M4)

Debug build, loopback, `FakeCopy` answering from memory; 5 starts in each of the 3 final runs. Measured from
the arrival of `GET_MESSAGES` at the fake Copy until the staging file was complete:

| Value (15 starts) | Minimum | Median | Maximum |
|---|---:|---:|---:|
| 10,000 records processed (20 packets) | 2.7 ms | 12.6 ms | 17.1 ms |
| First device accepted (includes the 100 ms wait) | 103.7 ms | 114.4 ms | 133.8 ms |

These numbers do not include reading a real Copy log from disk. The Step 7 stress test has to repeat the
measurement with B's `Copy-QueueProc`. The process also logs the duration, records and packets of each update.

### 8.2 New Tests (`IntegrityUpdateTests.cpp`)

| Test | What it checks |
|---|---|
| `ResponsePacketValidation` | Count, length and `isLast` rules. |
| `IntegrityUpdateStagesPacketsAndRestarts` | Staging file content, truncation on restart, maximum ID, refused IDs 0 and 2^64 - 1. |
| `PendingQueueRaiseNextMessageIdNeverGoesDown` | Next ID only goes up; recovered messages stay in front. |
| `IntegrityUpdateM4TenThousandMessages` | **M4**: 20 packets, all 10,000 records staged in order, `BUSY` until the end, first new ID 10001, time. |
| `IntegrityUpdateEmptyCopyContinuesAfterLocalLog` | One packet with count 0; next ID after `maxIdLocal`. |
| `IntegrityUpdateNextIdUsesTheLargerMaximum` | Local 20 / Copy 10 gives 21 (18-20 resent first); local 5 / Copy 30 gives 31. |
| `IntegrityUpdateRestartsAfterDroppedLink` | Drop after packet 2 of 3: restart from the beginning, no `DATA` and `BUSY` meanwhile; a later reconnect does not repeat the update. |
| `IntegrityUpdateInvalidResponseBreaksLink` | Count 501, wrong length, `isLast` = 2, final packet sent twice: link broken, not synchronized. |
| `IntegrityUpdateTimesOutWithoutResponse` | A silent Copy is dropped after 5 s and asked again. |
| `IntegrityUpdateHandlesAckBetweenResponses` | An `ACK` between two packets is processed; that message is not resent. |
| `DeviceHandshakeRepliesAndRejects` | All handshake replies; `DEVICE_DATA`, `GET_MESSAGES` or a bad `CONNECT` first; a second `CONNECT`. |
| `OriginalQueueProcThreadCountDuringAndAfterUpdate` | N + 3 threads during the update, after it, and during a relay. |
| `GetMessagesRelayServesOneRequestAtATime` | Three requests: one `GET_MESSAGES` at a time, three complete answers; a device that leaves half way. |
| `GetMessagesRelayDoesNotDisturbReplication` | A 6.5 s transfer does not trigger the ACK timeout; ACKs are processed during a transfer. |
| `GetMessagesRelayDropsDeviceThatDoesNotRead` | Replication and other requests continue on the same Copy connection. |
| `GetMessagesRelayReportsUnavailableCopy` | `ERR_PEER_UNAVAILABLE` for the active, the waiting and a new request; the device connection stays usable. |
| `ClientLibConnectRetriesWhileBusy` | `Connect` waits through `BUSY` and succeeds after the update. |
| `ClientLibConnectGivesUpWhenCopyNeverAppears` | `Connect` returns false after about 10 s. |
| `ClientLibGetMessagesReturnsStoredMessages` | 1,250 messages in 3 packets with the right values; CRT heap check: one block allocated, freed by `FreeMessages`. |
| `ClientLibGetMessagesEmptyCopyAndUnreachableCopy` | Empty Copy: `NULL` / 0 / true. Copy gone, or link broken half way: false with the empty output. |

`FakeCopy` now answers `GET_MESSAGES` from its stored messages and can preload messages, delay or hold packets,
drop the connection and send invalid packets. Its earlier modes are unchanged.

### 8.3 Earlier Tests Changed on Purpose

| Test | Change | Reason |
|---|---|---|
| `OriginalQueueProcWaitsForCopyThenDelivers` | While the Copy is down the device now gets `BUSY`; it connects and sends after the Copy starts. | Devices are no longer accepted before the first synchronization. |
| `OriginalQueueProcRejectsInvalidDeviceFrames`, `OriginalQueueProcHasDevicesPlusThreeThreads` | Start a `FakeCopy`; handshake. | Without a Copy every device gets `BUSY`. |
| `OriginalMasterEndToEnd`, `OriginalMasterRelaunchesDeadQueueProc` | Start a `FakeCopy`. | `ClientLib.Connect` now succeeds only after the integrity update. |
| `OriginalQueueProcForwardsHundredMessages`, `OriginalQueueProcSendsWithoutWaitingAndIgnoresUnknownAck`, `OriginalQueueProcManyDevicesNoLossNoDuplicates` | Raw `Connect` replaced by `ConnectDevice` (handshake). | `DEVICE_DATA` needs the handshake. |
| In `OriginalQueueProcReliabilityTests.cpp`: all 9 tests that run the queue process (window, reconnects, ACK timeout, duplicate ACKs, thread count, restart, cut log, M3) | Same handshake change; their checks are unchanged. | Same. |

### 8.4 Checks with the Feature Disabled

Each change was made in the source, built, run and reverted (file hashes compared); the final runs came after.

| Change | Result |
|---|---|
| Synchronization skipped (`SenderThread.cpp` marks the queue synchronized without the update) | 15 FAIL, including `IntegrityUpdateM4TenThousandMessages`, `DeviceHandshakeRepliesAndRejects` and `ClientLibConnectRetriesWhileBusy` |
| `BUSY` never sent (`DeviceWorker.cpp`) | 15 FAIL, including the same three tests and `OriginalQueueProcWaitsForCopyThenDelivers` |
| `maxIdCopy` ignored (`RaiseNextMessageId(1)`) | 6 FAIL, including `IntegrityUpdateM4TenThousandMessages` and `IntegrityUpdateNextIdUsesTheLargerMaximum` |

## 9. Items for Member B to Review

| Item | Detail |
|---|---|
| Contract Sections 7, 12 (item 5), 13.4, 13.5 | All proposals; option (a) for `BUSY` needs B's agreement. |
| `Copy-QueueProc` on `GET_MESSAGES` (issue #9) | Answer with all stored messages in log order, at most 500 per packet, exactly one `isLast = 1`. An empty log gives one packet with count 0. |
| `GET_MESSAGES` is not only a startup message | It also arrives later, while `DATA` and `ACK` are flowing, every time a device calls `GetMessages`. |
| Time limit | The first packet, and each next one, must arrive within 5 s. |
| Finding the last packet | `AppendOnlyLog::ReadAll` does not say which record is the last one. A full packet can be sent when the next record arrives, and the rest with `isLast = 1` after `ReadAll` returns. |
| Two writers | `AppendOnlyLog` is not thread-safe, and `ACK` and `RESPONSE` share one socket. Reads of the log and whole-frame writes need to be serialized. |
| `DeviceSimulator` | Through `ClientLib` nothing changes, but `Connect` can now block for up to 10 s. Raw connections must do the handshake. |

## 10. Assumptions and Interpretations

| Item | Interpretation |
|---|---|
| "The port opens after the update" (design v3) | With option (a) the socket listens earlier, but no device is accepted before the update has finished. |
| Final packet sent twice | The second one can arrive after the update looks complete. The 100 ms wait catches it in practice; a later one still breaks the link, but the queue is then already synchronized. |
| `ERR_PEER_UNAVAILABLE` | Keeps the device connection open, so `SendMessage` still works. |
| Wrong queue name during the update | `ERROR_MSG`, not `BUSY`: retrying would not help. |
| Recovered pending messages that the Copy already returned | Resent anyway; the Copy acknowledges the duplicate. This keeps one rule for removal: only an `ACK`. |
| Staging file cannot be written | Counts as a failed attempt: the queue stays `BUSY` and the update is retried. |

## 11. Known Limitations

| Item | Plan |
|---|---|
| Verified only against `FakeCopy` | Repeat with B's `CopyMaster` / `Copy-QueueProc`. |
| If the Copy is down when `Original-QueueProc` starts, no device can connect | Follows from the assignment and the design. |
| `ClientLib` sockets have no receive timeout, and `GetMessages` blocks other `ClientLib` calls while it runs | Open since the PR #4 review. |
| Waiting `GET_MESSAGES` requests are not served in strict arrival order | Accepted. |
| A device that never reads keeps its own worker thread blocked until it disconnects | Other devices are not affected; shutdown has to handle it in Step 6. |
| `GetMessages` returns everything in one array | Contract Section 11; `outCount` is an `int`. |
| The staging file is written but not used further | Required by design v3; maximum ID is computed while the packets arrive. |
| Threads are detached, no graceful shutdown | Step 6. |

## 12. Next Step

Step 6 (8.1-9.1): graceful shutdown of the Original side and the UMDH report.
