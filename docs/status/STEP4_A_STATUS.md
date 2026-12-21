# Step 4 - Repository Status (Member A: send window, reconnect/resend, LocalLog)

Status date: 2026-12-12
Branch: `a/step-4-reliability` (based on `development` at `ed55845`, after PR #5 was merged)
State: all changes are uncommitted in the working tree; Member A reviews and commits them by hand.

## 1. Scope

Step 4 for Member A makes the Original side of the walking skeleton reliable:

- send window of `SEND_WINDOW_SIZE` (64) on the direct connection to `Copy-QueueProc`, ACKs in any order;
- reconnect after any broken connection and resend of every unacknowledged message in `messageId` order;
- `LocalLog`: durable `DATA` / `ACKED` records per queue, and recovery of the pending messages and the
  next `messageId` after a restart of `Original-QueueProc`;
- contract Section 13.4 updated (for Member B to review);
- tests in `Protocol.Tests`, including milestone M3 against the test double for the Copy side.

Not included (later steps): `maxIdCopy`, integrity update, `GET_MESSAGES` / `RESPONSE`, `BUSY`,
`GetMessages` (Step 5); graceful shutdown (Step 6). Member B's `DataStructures`, `Storage`
(`AppendOnlyLog` is still a stub), `CopyMaster`, `CopyQueueProc` and `DeviceSimulator` were not touched
and are not used.

## 2. Components

### 2.1 `Original-QueueProc`

| File | Change |
|---|---|
| `PendingQueue.h/.cpp` (rewritten) | Fixed ring of 1024 entries in `messageId` order; each entry is `UNSENT` or `IN_FLIGHT` (or a hole after its ACK). A send cursor separates the in-flight part from the unsent part. New: `TakeNextUnsent(window)`, `OldestInFlight`, `ResetInFlight`, `Restore`, `AttachLog`, `InFlightCount`, `NextMessageId`. `Enqueue` writes the durable `DATA` record (if a log is attached) before the message is visible to the sender. `WaitOldest` and the `notEmpty` event were removed (the sender no longer blocks on the queue). |
| `LocalLog.h/.cpp` (new, was an empty stub) | One file per queue, record format of contract Section 8 / `LogFormat.h`, `Crc32` from `Common`. `BuildPath`, `Open`, `Recover`, `AppendData` (append + `FlushFileBuffers`), `AppendAcked` (append, no flush), failure latch. Independent of B's `AppendOnlyLog`. |
| `CopyLink.h/.cpp` | One session per direct connection: `Pair` starts a session, `Disconnect` ends it (mark broken, `shutdown`, wait for the ACK thread, close); `WaitSessionStarted` / `ReaderStopped` for the ACK thread. Replaces `WaitConnected`. |
| `SenderThread.h/.cpp` | Window of 64, ACK timeout (`ACK_TIMEOUT_MS` = 5000 ms, defined here, not in `Constants.h`), reconnect loop. |
| `AckThread.h/.cpp` | Serves every session; per ACK: `ACKED` record, then `Remove`, then wakes the sender. |
| `DeviceWorker.h/.cpp` | Wakes the sender after each message; if the `DATA` record cannot be written, sends `ERROR_MSG(ERR_UNKNOWN)` and closes the device connection. |
| `QueueProcContext.h` | Adds `LocalLog log`; `ackReceived` became `senderWake` (set by device workers and the ACK thread). |
| `main.cpp` | Opens and recovers the `LocalLog` before it listens and reports its port; restores the pending messages; one `TODO(Step 5)` where `maxIdCopy` will be combined. |
| `AcceptThread.h` | Comment only. |

### 2.2 `Net` (shared helper, Member A's project)

`TcpConnection::Shutdown()` (new): `shutdown(SD_BOTH)` without closing the socket. It is needed because the
sender must end a `recv` that is blocked in the ACK thread. Closing the socket from the sender while the ACK
thread is inside `recv` is a data race on the `SOCKET` value (and the handle number can be reused by the next
`Connect`). `shutdown` makes the blocked `recv` return while the handle stays valid; the socket is closed
only after the ACK thread has reported that it stopped reading. Nothing else in `Net` or `Common` changed.

## 3. Window and Reconnect

### 3.1 State Machine of the Sender Thread

```mermaid
stateDiagram-v2
    [*] --> Pairing
    Pairing --> Pairing: PAIR_HELLO fails / ERROR_MSG\nretry every 500 ms (logged once)
    Pairing --> Sending: PAIR_HELLO_REPLY + TCP connect\n(new session, ACK thread starts reading)
    Sending --> Sending: TakeNextUnsent while in-flight < 64 -> DATA\nwait for senderWake or 100 ms
    Sending --> Disconnecting: ACK thread: closed / invalid frame / ERROR_MSG
    Sending --> Disconnecting: send fails
    Sending --> Disconnecting: oldest in-flight older than ACK_TIMEOUT_MS
    Disconnecting --> Paused: MarkBroken, shutdown, wait readerStopped, close,\nResetInFlight (in-flight -> unsent), log once
    Paused --> Pairing: after 500 ms
```

The ACK thread runs a matching loop: wait `sessionStarted` -> read frames until one fails or is
`ERROR_MSG` -> `MarkBroken`, set `senderWake`, set `readerStopped` -> wait for the next session.
Both threads are created once in `main` and serve every session, so the process keeps **N + 3** threads
of its own in every state (checked by `OriginalQueueProcThreadCountStaysAfterReconnects`).

The 500 ms pause before the first new `PAIR_HELLO` keeps a Copy that fails on every message (for example a
full disk) from driving both processes into a tight reconnect loop.

### 3.2 Locks and Events

| Shared data | Protection |
|---|---|
| `PendingQueue` ring, cursor, counters, `nextMessageId` | `lock_` (`CriticalSection`), held only for short in-memory work |
| Order of `messageId`, `DATA` record and queue position | `producerLock_` (`CriticalSection`), serializes `Enqueue`; the flush runs under it but outside `lock_`, so the sender and the ACK thread are never blocked by a flush |
| Free slot for a producer | `notFull_` (manual reset, changed only under `lock_`) |
| `LocalLog` file, end offset, failure latch | `LocalLog::lock_` (`CriticalSection`); each record is written as one unit |
| Session start / end | `CopyLink::sessionStarted_`, `readerStopped_` (auto reset, set once per session) |
| Broken flag | `CopyLink::broken_`, `Interlocked*` |
| Sender wake-up | `QueueProcContext::senderWake` (auto reset); the sender also polls every 100 ms |
| Socket of the direct connection | Only the sender writes, only the ACK thread reads; the sender closes it only after `readerStopped` |

Lock order: `producerLock_` -> `PendingQueue::lock_` or `LocalLog::lock_` (never both inner locks at once).

### 3.3 `messageId` Lookup

`Remove` / `Contains` scan the ring linearly from the head and stop at the first larger ID (the ring is in
ID order). ACKs are for in-flight messages, which are always the oldest ones, so the scan normally ends
within the window plus the holes in front of it; it never touches more than 1024 slots. A computed index
(`id - headId`) was not used because recovered pending IDs can have gaps. The design's "map" of states is
this per-entry state in the ring; B's `HashMap` is still a stub and is not needed.

### 3.4 Life of One Message

1. `DeviceWorker` reads `DEVICE_DATA` and calls `Enqueue`: under `producerLock_` it waits for a free slot,
   takes `nextMessageId`, appends the `DATA` record and calls `FlushFileBuffers`, then (under `lock_`) puts
   the message into the ring as `UNSENT` and increments `nextMessageId`. It sets `senderWake`.
2. The sender takes it with `TakeNextUnsent` (now `IN_FLIGHT`, with its send time) and sends `DATA`.
3. The Copy stores it and sends `ACK`. The ACK thread appends the `ACKED` record (no flush), removes the
   message from the ring and sets `senderWake`.
4. Reconnect: if the connection breaks before step 3, `ResetInFlight` makes it `UNSENT` again; after pairing
   again it is sent before every newer message. The Copy sees a duplicate, does not store it again and
   acknowledges it; a second `ACK` for it is ignored.
5. Restart: if the process dies before step 3, the next process finds its `DATA` record without `ACKED`,
   restores it with the same ID and sends it first after pairing; new messages get `maxIdLocal + 1` and up.

## 4. LocalLog

| Item | Value |
|---|---|
| Location | Folder from `REPLICATION_ORIGINAL_DATA_DIR`; if not set or empty, `original-data` next to `OriginalQueueProc.exe`. The folder is created if missing (only the last level; its parent must exist). |
| File | `<folder>\<queue>.log` (queue names are safe file names, contract 13.1). Opened with `FILE_SHARE_READ`: readers allowed, a second writer refused. |
| Records | Contract Section 8: `DATA` 29 B, `ACKED` 13 B, CRC-32 big-endian over type + payload. `*.log` is in `.gitignore`. |
| Write rule | `DATA` is appended and flushed before the message can be sent; `DATA` records are in `messageId` order. `ACKED` is appended without a flush: if it is lost, the message is only sent again after a restart and the Copy deduplicates it. |
| Failure | The first failed append (write, flush or roll back) latches the log: the partial record is rolled back (`SetEndOfFile`), and every later append fails. A device whose message cannot be logged gets `ERROR_MSG(ERR_UNKNOWN)` and its connection is closed. |
| Recovery | At startup, before the port is reported: read from the start; at the first incomplete record, unknown type or wrong CRC, truncate the file there (`SetEndOfFile`) and stop. `DATA` without `ACKED` is pending; pending messages go back into the queue with their IDs, in ID order; `nextMessageId = maxIdLocal + 1` (1 for an empty log). A `DATA` record with a non-increasing ID makes recovery fail (the log was not written by `LocalLog`). |
| Memory | Recovery works in the caller's array of 1024 entries (pending queue capacity) and a 64 KB read buffer. The log never holds more pending messages than the queue: `DATA` is written only into a reserved slot, `ACKED` is written before the slot is freed, and the failure latch stops new `DATA` once an `ACKED` write failed. |

## 5. Project Changes

| Project | Change |
|---|---|
| `OriginalQueueProc` | No project file change (`LocalLog.h/.cpp` were already listed as stubs). |
| `Net` | `TcpConnection::Shutdown` (see 2.2). |
| `Protocol.Tests.vcxproj` (+ `.filters`) | Added `LocalLogTests.cpp`, `OriginalQueueProcReliabilityTests.cpp`, `FakeCopy.h/.cpp`, `QueueProcTestHelpers.h/.cpp`; compiles `src\apps\OriginalQueueProc\LocalLog.cpp` directly (like `PendingQueue.cpp`). |
| `tests/Protocol.Tests/main.cpp` | Runs all tests inside a session `TestDataDir` (Step 2 tests start queue processes without their own folder) and fails if a test data folder could not be deleted. |

No `.sln` change; no Member B file changed; `Protocol.h`, `MessageTypes.h`, `Constants.h`, `LogFormat.h`
unchanged.

## 6. x64 Debug Build

```bash
"/c/Program Files/Microsoft Visual Studio/18/MSBuild/Current/Bin/MSBuild.exe" Replication.sln -p:Configuration=Debug -p:Platform=x64 -m -v:minimal
```

Result: **0 errors, 0 warnings**.

## 7. Tests

`bin\x64\Debug\Protocol.Tests.exe`, after checking that no `OriginalMaster.exe` / `OriginalQueueProc.exe` was
running, with a 600 s limit: **76 PASS, 0 FAIL**, exit code 0, in 3 consecutive runs (31 s, 32 s, 32 s) and
in a 4th run after the feature-disabled checks were reverted and the solution rebuilt (35 s).
76 = 34 Step 1 + 11 Step 2 + 11 Step 3 (13 before; 2 replaced by Step 4 tests, see 7.3) + 20 Step 4.
Afterwards no `OriginalMaster.exe` / `OriginalQueueProc.exe` was running, no `%TEMP%\ikp17-*` folder and
no `original-data` folder were left.

### 7.1 Test Double for the Copy Side

`FakeCopy` moved from `OriginalQueueProcTests.cpp` to `FakeCopy.h/.cpp` and was extended: it accepts a new
connection after each session (reconnect, restart), stores each `messageId` once and acknowledges duplicates
(contract 10), counts duplicates and "bad duplicates" (a resent message the fake had already acknowledged),
can hold ACKs and release them in reverse order, start holding after N stored messages, send every ACK twice,
and inject one-shot faults at the N-th `DATA` frame:

| Fault | Behavior |
|---|---|
| `FAKE_COPY_CLOSE` | Stop acknowledging; close as soon as the Original has a full window (it cannot send more, so nothing is unread and the close is a FIN; every earlier ACK reaches the Original). |
| `FAKE_COPY_ERROR` | `ERROR_MSG(ERR_UNKNOWN)` instead of the ACK; no more ACKs on that connection; read on until the Original closes. |
| `FAKE_COPY_SILENT` | Read on, never acknowledge again on that connection (the Original's ACK timeout). |

Because no fault loses an ACK that was already sent, "bad duplicates = 0" is an exact check that the Original
resends only messages whose ACK it did not process. The helpers for the real queue process (start/stop,
device frames, thread counting, `TestDataDir`, reading/writing log files) moved to `QueueProcTestHelpers.h/.cpp`;
the thread counting code moved unchanged.

### 7.2 New Tests

| Test | What it checks |
|---|---|
| `LocalLogAppendAndRecoverRoundTrip` | Append/recover round trip; pending = `DATA` without `ACKED` (out-of-order, repeated and unknown `ACKED`), full bodies, max ID; appends continue after the recovered records; no append after `Close`. |
| `LocalLogRecoverRequiresOpenAndIsOnce` | No append before `Open`/`Recover`; `Open` and `Recover` only once; bad arguments. |
| `LocalLogCutsTruncatedLastRecord` | `DATA` cut in half and an `ACKED` with only its type byte: cut off, file truncated to the valid length, next record follows directly. |
| `LocalLogCutsRecordWithWrongCrcAndEverythingAfter` | Flipped bit: that record and the valid record after it are cut; unknown record type is cut as well. |
| `LocalLogEmptyFileAndCorruptFirstRecord` | Empty file; garbage from byte 0 is cut to an empty log. |
| `LocalLogRejectsDecreasingIdsAndTooManyPending` | Non-increasing `DATA` IDs refused (nothing cut); a long log (200 messages, 4-5 pending) fits an 8-entry work area through compaction and is refused by a 4-entry one. |
| `LocalLogBuildPathUsesEnvironmentFolder` | Path from `REPLICATION_ORIGINAL_DATA_DIR`; bad arguments; too small buffer. |
| `PendingQueueWritesLogBeforeQueuing` | Records are in the file when `Enqueue` returns; a failed append queues nothing and uses no ID. |
| `PendingQueueWindowTracksUnsentAndInFlight` | Exactly 64 in flight in ID order; out-of-order and reverse ACKs; oldest in-flight; ACK for an unsent message. |
| `PendingQueueResetInFlightResendsInIdOrder` | Reset makes in-flight unsent; resend order 1, 2, 4, 6, 7...; late ACK removed once; reset after the head moved; window of 1. |
| `PendingQueueRestoreKeepsRecoveredIds` | Restore keeps IDs with gaps, next ID continues after them; invalid restores refused. |
| `OriginalQueueProcSendWindowIsSixtyFour` | ACKs held, 100 queued (all in the log): exactly 64 `DATA` (1..64) for 500 ms; ACKs released in reverse order: the other 36 follow, nothing resent, 100 `ACKED` records. |
| `OriginalQueueProcReconnectsWhenCopyCloses` | 200 messages, Copy closes after `DATA` 50: second pairing, 1..200 stored, exactly 64 duplicates (50..113, resent first and in order), 0 bad duplicates, 200 `ACKED` records. |
| `OriginalQueueProcReconnectsAfterCopyError` | `ERROR_MSG` at `DATA` 30: reconnect, resend starts at 30, duplicates = the unacknowledged frames of the first session, 0 bad duplicates. |
| `OriginalQueueProcReconnectsAfterAckTimeout` | Copy silent from `DATA` 10 on, connection open: second session after ~5.5 s (5 s timeout + 0.5 s pause; measured 5516-5578 ms in 4 runs), resend from 10, all 40 stored. |
| `OriginalQueueProcIgnoresDuplicateAndLateAcks` | Every ACK sent twice plus a reconnect: one `ACKED` record per message (150), 1..150 stored. |
| `OriginalQueueProcThreadCountStaysAfterReconnects` | 5 devices, 3 reconnects: 8 own threads before, around each break and after each new pairing. |
| `OriginalQueueProcRestartResendsPendingWithOldIds` | 1..5 acknowledged, 6..10 held, process terminated; the new process (same queue and folder) sends 6..10 first with their old IDs and bodies, then new messages 11..15; 5 duplicates, 0 bad. |
| `OriginalQueueProcRecoversLogWithCutLastRecord` | Hand-written log `DATA` 1-3, `ACKED` 1, half of `DATA` 4: 2 and 3 resent, the next new message gets ID 4, file valid with the expected size. |
| `OriginalQueueProcM3DisconnectAndRestartNoLossNoDuplicates` | Milestone M3 (full size): 10 devices x 1000 messages. Phase 1 (500 per device): forced close at `DATA` 2000, ACKs held from 4500 stored on; once all 5000 are logged, the process is terminated (about 500 pending) and started again; phase 2 (500 per device) to the new process. Result in every run: 10000 distinct IDs 1..10000, every (device, sequence) exactly once, 0 bad duplicates, 128 duplicates (64 per break), 3 sessions, 8.9-12.6 s. |

### 7.3 Step 3 Tests Changed on Purpose

| Test | Change | Reason |
|---|---|---|
| `PendingQueueAssignsIdsInFifoOrder`, `PendingQueueConcurrentProducersGetUniqueIncreasingIds` | `WaitOldest` -> `TakeNextUnsent`; empty-queue check is now non-blocking. | `WaitOldest` was removed; the sender takes the next unsent message instead of waiting for the oldest one. |
| `OriginalQueueProcSendsOneMessageAtATime` -> `OriginalQueueProcSendsWithoutWaitingAndIgnoresUnknownAck` | With ACKs held all 5 `DATA` arrive (was: only `DATA` 1); unknown ACK still ignored; 5 `ACKED` records and no resend after the release. | Window of 64 instead of one message at a time. |
| `OriginalQueueProcStopsWhenCopyClosesConnection` | Removed; replaced by `OriginalQueueProcReconnectsWhenCopyCloses`. | "No second pairing after a broken link" is now wrong: the process pairs again and resends. |
| `OriginalQueueProcTreatsCopyErrorAsBrokenConnection` | Removed; replaced by `OriginalQueueProcReconnectsAfterCopyError`. | Same; `ERROR_MSG` still breaks the link, which now leads to a reconnect. |
| All tests that start `OriginalQueueProc.exe` (also `ClientLibSendMessageEndToEnd`) | Run in their own `TestDataDir`; `FakeCopy` calls renamed (`WaitForFrames`, `Frame`, `FrameCount`). | With a `LocalLog`, a shared folder would carry IDs and pending messages from one test (or run) into the next. |

### 7.4 Checks with the Feature Disabled

Both changes were made in the source, built, run, and then reverted (the 4th run above is after the revert):

| Change | Failing tests |
|---|---|
| Window forced to 1 (`TakeNextUnsent(&message, 1)` in `SenderThread.cpp`) | `OriginalQueueProcSendsWithoutWaitingAndIgnoresUnknownAck`, `OriginalQueueProcSendWindowIsSixtyFour`, `OriginalQueueProcReconnectsWhenCopyCloses` (duplicates != 64), `OriginalQueueProcRestartResendsPendingWithOldIds` (4 FAIL) |
| Recovery skipped (`Restore(recovered, 0, 1)` in `main.cpp`) | `OriginalQueueProcRestartResendsPendingWithOldIds`, `OriginalQueueProcRecoversLogWithCutLastRecord`, `OriginalQueueProcM3DisconnectAndRestartNoLossNoDuplicates` (3 FAIL) |

## 8. Items for Member B to Review

| Item | Reason |
|---|---|
| Contract Section 13.4 (rewritten for Step 4; no approval box ticked) | Window of 64 with ACKs in any order; reconnect with `PAIR_HELLO` every 500 ms after any broken connection (closed, invalid frame, `ERROR_MSG`, send error, ACK timeout); resend of all unacknowledged messages in ID order, also after a restart; `ERROR_MSG(ERR_UNKNOWN)` to a device whose message cannot be logged. |
| `Copy-QueueProc` must tolerate duplicates | A resent `messageId` must not be written again and gets `ACK` only if the earlier record is durable (contract 10). After a reconnect up to 64 duplicates arrive at once, before new messages. |
| Batch flush vs. `ACK_TIMEOUT_MS` | The Original breaks the connection if the oldest in-flight message has no `ACK` after 5 s; B's batch write must acknowledge well within that. |
| `FakeCopy.h` | Describes the exact behavior the Original expects from the Copy side, including the closing behavior. |

## 9. Assumptions and Interpretations

| Item | Interpretation |
|---|---|
| Device port and recovery | Design v3: the device port opens only after the counter is restored. The process recovers its `LocalLog` before it listens and reports its port (BUSY option (a) and the integrity update stay Step 5). |
| Next ID | `maxIdLocal + 1` only; `maxIdCopy` is combined in Step 5 at the `TODO(Step 5)` in `main.cpp`. |
| Pause after a broken link | 500 ms before the first new `PAIR_HELLO` (not an immediate attempt), to avoid a reconnect storm. |
| ACK timeout | Measured for the oldest in-flight message from the moment it was sent; 5000 ms; local to `OriginalQueueProc`. |
| ACK for an unsent message | Removes the message (the Copy says it is stored); it is then not sent. Cannot happen with a correct Copy. |
| `ACKED` before `Remove` | Keeps the log's pending set within the queue capacity, so recovery always fits. |
| Failure latch | Any failed log append stops accepting device messages until the process restarts (simple and safe; no retry). |
| Data folder | Only the last folder level is created; the parent of `REPLICATION_ORIGINAL_DATA_DIR` must exist. |

## 10. Known Limitations

| Item | Plan |
|---|---|
| `maxIdCopy` and the integrity update are missing: a lost or deleted `LocalLog` restarts IDs at 1, and the Copy would treat new messages as duplicates of old ones (the Step 3 limitation in `STEP3_A_STATUS.md` section 8 now applies only to this case) | Step 5. |
| The `LocalLog` grows without limit (no compaction of acknowledged records); recovery reads the whole file, which must finish within the master's 5 s ready timeout | Later (compaction / checkpoint); measure in Step 7. |
| One `FlushFileBuffers` per device message, serialized by `producerLock_`: throughput is bounded by the flush latency (M3: 10000 messages in 8.9-12.6 s in Debug) | Group commit if Step 7 shows it is needed. |
| Device messages are not acknowledged to the device; messages still in the device's socket buffer when `Original-QueueProc` dies are lost | Protocol limitation (no device-level ACK in design v3). |
| A failed log append latches the log until a restart | Accepted; documented in contract 13.4 (`ERROR_MSG(ERR_UNKNOWN)` to the device). |
| Real Copy side not available: M3 is verified only against `FakeCopy` | Needs B's `CopyMaster` / `CopyQueueProc`. |
| No graceful shutdown; threads are detached | Step 6. |
| `TcpConnection` has no send/receive timeouts; a Copy that stops reading would block the sender in `send` (cannot happen with a window of 64 small frames) | Open item from the PR #4 review. |
| The duplicate-ACK test prints one "ignoring ACK" line per duplicate ACK (about 150 lines) | Cosmetic. |

## 11. Next Step

Step 5 (29.12-6.1): integrity update (`GET_MESSAGES` / `RESPONSE`), `nextId = max(maxIdCopy, maxIdLocal) + 1`,
`BUSY` during the update, `ClientLib.GetMessages`.
