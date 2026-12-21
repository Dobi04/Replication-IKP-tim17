# Step 3 - Repository Status (Member A: OriginalQueueProc walking skeleton / ClientLib.SendMessage)

Status date: 2026-12-12
Branch: `a/step-3-original-queue-proc` (based on `development` at `5c51f87`, after PR #4 was merged)

## 1. Scope

Step 3 for Member A is the walking skeleton on the Original side: the simplest complete path for one
message, `DEVICE_DATA` -> `messageId` -> `DATA` -> `ACK` -> removal from the pending queue, one message
at a time and without a send window.

- `Original-QueueProc`: accept thread, one device worker per device, `PendingQueue`, sender thread,
  ACK thread, pairing with the Copy side (`PAIR_HELLO`);
- `ClientLib.SendMessage`;
- tests in `Protocol.Tests`, with a test double for the Copy side.

Not included (later steps): send window of 64, reconnect and resending after a broken Copy connection,
`LocalLog` (Step 4); integrity update, `GET_MESSAGES` / `RESPONSE`, `BUSY`, `GetMessages` (Step 5);
graceful shutdown (Step 6). Member B's `CopyMaster`, `CopyQueueProc`, `Storage` and `DataStructures`
are still empty stubs and were not touched.

## 2. Commits

On `a/step-3-original-queue-proc`, on top of `development` at `5c51f87`:

| Commit | Content |
|---|---|
| `5da049f` | `feat(original-queue-proc)`: bounded `PendingQueue` with `messageId` assignment |
| `e831d44` | `feat(original-queue-proc)`: `CopyLink` pairing and the direct connection, `QueueProcContext` |
| `fad5e8d` | `feat(original-queue-proc)`: accept, device worker, sender and ACK threads; `main` |
| `46026a6` | `feat(clientlib)`: `SendMessage` |
| `5e031b5` | `docs(contract)`: `REPLICATION_COPY_HOST`, Section 13.4 |
| `57fee63` | `test(original-queue-proc)`: Step 3 tests, `ProcessTestHelpers` |
| `9c68cb3`, `3f0a6ad`, `1bee7c1` | `docs`: Step 3 Member A status; Member A ticked the contract approvals |
| (after the PR #5 review) | `fix(original-queue-proc)`: `ERROR_MSG` from Copy breaks the link; tests for a closing / failing Copy; contract 13.4 and this status updated |

## 3. Implemented Components

### 3.1 `Original-QueueProc`

| File | Content |
|---|---|
| `QueueProcContext.h` (new) | State shared by all threads of one queue process: queue name, `PendingQueue`, `CopyLink`, `ackReceived` event. A static object in `main`, so it outlives every detached thread. |
| `PendingQueue.h/.cpp` (rewritten) | Thread-safe bounded FIFO (`PENDING_QUEUE_CAPACITY` = 1024 slots) of full `DataBody` copies. `Enqueue` assigns the `messageId` under the queue lock, so IDs increase in queue order, and waits while the queue is full (backpressure, no drop). `WaitOldest`, `Remove(messageId)` (only on ACK), `Contains`, `Size`. One `CriticalSection` plus two manual-reset events (`notEmpty`, `notFull`). |
| `CopyLink.h/.cpp` (new) | Pairing and the direct connection: `PAIR_HELLO` to `CopyMaster` (host from `REPLICATION_COPY_HOST`, default `127.0.0.1`, port 6000), `PAIR_HELLO_REPLY` with the `Copy-QueueProc` port, then a kept TCP connection. `SendData` (sender thread), `ReadFrame` (ACK thread), broken flag. |
| `AcceptThread.h/.cpp` | Accept loop: one `DeviceWorker` per accepted device. Runs on the process's main thread (see 3.3). Pauses 100 ms after a failed `Accept`. |
| `DeviceWorker.h/.cpp` | One thread per device: reads `DEVICE_DATA` (24 B), ignores the device's `messageId`, `Enqueue`s the measurement. Another type or size gets `ERROR_MSG(ERR_BAD_FRAME)` and the connection is closed. The thread deletes its worker when the device leaves. |
| `SenderThread.h/.cpp` | Pairs with the Copy side (retries every 500 ms while it is unreachable), then in a loop: oldest pending message -> `DATA` -> wait until it is removed by its ACK -> next. |
| `AckThread.h/.cpp` | Waits for pairing, reads frames from `Copy-QueueProc`: `ACK` removes exactly that `messageId` and wakes the sender; an unknown ID is logged and ignored. An `ERROR_MSG`, a closed connection or an invalid frame marks the link as broken and wakes the sender, which stops; the unacknowledged messages stay pending. |
| `main.cpp` | Parses arguments, listens on port 0, starts the ACK and sender threads, reports the port through the ready pipe, then the main thread runs the accept loop. |

### 3.2 Path of One Message

```mermaid
sequenceDiagram
    participant D as Device (ClientLib)
    participant W as DeviceWorker
    participant P as PendingQueue
    participant S as SenderThread
    participant C as Copy-QueueProc
    participant A as AckThread

    Note over S,C: at startup: PAIR_HELLO to CopyMaster:6000, PAIR_HELLO_REPLY(port), TCP connect
    D->>W: DEVICE_DATA (DataBody, messageId ignored)
    W->>P: Enqueue: assign messageId (under lock), copy DataBody
    S->>P: WaitOldest
    S->>C: DATA (DataBody with messageId)
    Note over C: durable write + FlushFileBuffers (Member B)
    C->>A: ACK (messageId)
    A->>P: Remove(messageId)
    A-->>S: ackReceived
    S->>P: WaitOldest (next message)
```

The message is never removed before its ACK; if the Copy connection breaks, it stays in the queue.

### 3.3 Threads and Synchronization

| Thread | Count | Role |
|---|---|---|
| Accept (the main thread) | 1 | Accepts devices, starts one `DeviceWorker` each. |
| `DeviceWorker` | 1 per connected device | Reads `DEVICE_DATA`, enqueues. |
| Sender | 1 | Pairing, then `DATA`, one at a time. |
| ACK | 1 | Reads `ACK`, removes from `PendingQueue`. |

With N connected devices the process has **N + 3** threads of its own, as design v3 requires
(100 devices -> 103). The main thread is the accept thread, so there is no idle main thread.

Windows adds threads of its own to every new process: the parallel DLL loader keeps about three ntdll
worker threads for roughly 30 s after start (measured: 6 threads in total for the first ~30 s, then 3).
The thread-count test therefore counts only threads whose start address lies in
`OriginalQueueProc.exe`. Step 7 measurements must either wait 30 s after start or count the same way.

| Shared data | Protection |
|---|---|
| `PendingQueue` entries, `nextMessageId` | `CriticalSection` inside `PendingQueue`; `notEmpty` / `notFull` manual-reset events, changed only under the lock |
| Copy connection | Only the sender writes, only the ACK thread reads (safe in Winsock); `connected` event; `broken` flag via `Interlocked*` |
| Sender wake-up after an ACK | `ackReceived` auto-reset event (the sender also re-checks every 100 ms) |
| `ClientLib` queue connection | One `CriticalSection` for `Connect` and `SendMessage` |

### 3.4 `ClientLib.SendMessage`

`SendMessage(message, messageSize)`: `message` points to a `DataBody`, `messageSize` must be
`sizeof(DataBody)` (24). Sends one `DEVICE_DATA` frame on the connection opened by `Connect` and returns
true once the frame is handed to TCP; the device gets no per-message reply. Returns false for `NULL`, a
wrong size, no open connection, or a send error (the connection is then closed; call `Connect` again).
Serialized with `Connect` by one lock.

### 3.5 Contract Changes (for Member B to approve)

`PROTOCOL_CONTRACT.md` Section 13:

- 13.3: new variable `REPLICATION_COPY_HOST` (read by `Original-QueueProc`, host of `CopyMaster`,
  default `127.0.0.1`); `Copy-QueueProc` is reached on the same host as `CopyMaster`.
- 13.4 (new): the direct connection: nothing is sent before the first `DATA`; `DATA` / `ACK` on one
  connection; one message at a time in Step 3; `ACK` with the same `messageId` only after the durable
  write and `FlushFileBuffers`; unknown ACKs are ignored; `SendMessage` / `DEVICE_DATA` rules.
- 13.4 after the PR #5 review: `PAIR_HELLO` is sent at startup and repeated every 500 ms until pairing
  succeeds; if Copy cannot store a message it sends no `ACK` but `ERROR_MSG(ERR_UNKNOWN)` and closes the
  connection; `Original-QueueProc` treats any `ERROR_MSG` on the direct connection as a broken connection.

### 3.6 Project Changes

| Project | Change |
|---|---|
| `OriginalQueueProc.vcxproj` (+ `.filters`) | Added `QueueProcContext.h`, `CopyLink.h/.cpp`. |
| `Protocol.Tests.vcxproj` (+ `.filters`) | Added `OriginalQueueProcTests.cpp` (listed before `OriginalMasterTests.cpp`, so it runs before the Step 2 test that may briefly hold port 5000), `ProcessTestHelpers.h/.cpp`, and compiles `src\apps\OriginalQueueProc\PendingQueue.cpp` directly. |

`ProcessTestHelpers.h/.cpp` holds the process/job helpers that were private to `OriginalMasterTests.cpp`
(moved, not changed), so both test files can use them. No `.sln` changes; no Member B files changed;
`Protocol.h`, `MessageTypes.h`, `Constants.h`, `LogFormat.h` unchanged.

## 4. x64 Debug Build

```bash
"/c/Program Files/Microsoft Visual Studio/18/MSBuild/Current/Bin/MSBuild.exe" Replication.sln -p:Configuration=Debug -p:Platform=x64 -m -v:minimal
```

Result: **0 errors, 0 warnings**.

## 5. Tests

`bin\x64\Debug\Protocol.Tests.exe`, after checking that no `OriginalMaster.exe` / `OriginalQueueProc.exe`
was running: exit code `0`, **58 PASS, 0 FAIL** (34 Step 1 + 11 Step 2 + 13 Step 3), the same in 3
consecutive runs after the PR #5 review changes. With the old `AckThread` (`ERROR_MSG` only logged) the new
test `OriginalQueueProcTreatsCopyErrorAsBrokenConnection` fails, so it really covers the fix. No `OriginalMaster.exe` or `OriginalQueueProc.exe` was left running afterwards.

### 5.1 Test Double for the Copy Side

`FakeCopy` in `OriginalQueueProcTests.cpp` replaces Member B's components, which do not exist yet:
a fake `CopyMaster` on port 6000 answers `PAIR_HELLO` with the port of a fake `Copy-QueueProc`, which
records every `DATA` frame and answers `ACK` (it can hold ACKs back, send an ACK for an unknown ID, close
the connection on the first `DATA`, or answer the first `DATA` with `ERROR_MSG` instead of `ACK`).
It follows contract Section 13.4, so it also describes what B's real Copy side must do. Milestone M2
("100 messages, all ACKed and durably stored") is verified only against this double until B's
`CopyMaster` and `CopyQueueProc` exist.

### 5.2 New Tests (`OriginalQueueProcTests.cpp`)

| Test | Result | What it checks |
|---|---|---|
| `PendingQueueAssignsIdsInFifoOrder` | PASS | IDs 1, 2, 3 regardless of the device's ID; full body kept; ACK in the middle removes only that entry; hole skipped; second ACK and unknown ID rejected; empty queue times out; IDs never go back. |
| `PendingQueueIsBoundedAndBlocksWhenFull` | PASS | 1024 entries fit; a timed `Enqueue` fails without using an ID; a blocking producer waits until an ACK frees a slot. |
| `PendingQueueConcurrentProducersGetUniqueIncreasingIds` | PASS | 4 threads x 200 messages: draining gives exactly 1..800 in order. |
| `OriginalQueueProcForwardsHundredMessages` | PASS | Real `OriginalQueueProc.exe`, 1 device, 100 messages: the Copy receives IDs 1..100 in order, each once, with unchanged measurement values; one pairing. |
| `OriginalQueueProcSendsOneMessageAtATime` | PASS | With ACKs held, only the first `DATA` arrives (checked for 500 ms); an ACK for an unknown ID is ignored; after the real ACKs all 5 arrive in order. |
| `OriginalQueueProcManyDevicesNoLossNoDuplicates` | PASS | 10 devices x 100 messages at the same time: IDs exactly 1..1000, increasing, no loss, no duplicate; 100 per device. |
| `OriginalQueueProcWaitsForCopyThenDelivers` | PASS | Copy side down at start: devices are accepted, messages are kept; after the Copy appears, pairing succeeds and all 5 arrive. |
| `OriginalQueueProcStopsWhenCopyClosesConnection` | PASS | Copy closes the connection after DATA 1 without an ACK: no further DATA, no second pairing (Step 3), the process still accepts devices. |
| `OriginalQueueProcTreatsCopyErrorAsBrokenConnection` | PASS | Copy answers DATA 1 with `ERROR_MSG` and keeps the connection: a late ACK for message 1 is no longer read, so DATA 2 is never sent; the process still accepts devices. |
| `OriginalQueueProcRejectsInvalidDeviceFrames` | PASS | `DATA` from a device, and `DEVICE_DATA` with an 8-byte body, get `ERROR_MSG(ERR_BAD_FRAME)` and the connection is closed. |
| `OriginalQueueProcHasDevicesPlusThreeThreads` | PASS | 3 own threads without devices, 13 with 10 devices, 3 again after they leave (measured: 6 / 16 / 6 in total, the extra 3 being Windows loader threads). |
| `ClientLibSendMessageEndToEnd` | PASS | Real `OriginalMaster.exe` + `OriginalQueueProc.exe` + fake Copy: `Connect`, 100 x `SendMessage` -> IDs 1..100 at the Copy; `NULL` and wrong sizes rejected. |
| `ClientLibSendMessageNeedsConnection` | PASS | With no master, `Connect` fails and `SendMessage` returns false. |

## 6. Items for Member B to Review

| Item | Reason |
|---|---|
| Contract Section 13.3 / 13.4 | `REPLICATION_COPY_HOST`, and what happens on the direct connection; B's `CopyMaster` and `CopyQueueProc` must match it. |
| `FakeCopy` in `OriginalQueueProcTests.cpp` | Shows the exact frames B's side must send: `PAIR_HELLO_REPLY` with the port, then one `ACK` per `DATA` with the same `messageId`, after `FlushFileBuffers`. |
| `messageId` restarts at 1 in Step 3 | Until Step 5, restarting `Original-QueueProc` reuses IDs; B's Copy would treat them as duplicates. Do not test restarts against the real Copy before Step 5. |

## 7. Assumptions

| Assumption | Note |
|---|---|
| BUSY option (a) | Unchanged from Step 2; `BUSY` itself is Step 5. |
| Contract Section 13 | 13.1-13.3 came with PR #4, which B approved (in the approvals table A ticked every decision on 2026-12-12; the B column and the freeze date are still open); the `REPLICATION_COPY_HOST` row in 13.3 and Section 13.4 are new in this step and need B's review. |

## 8. Known Limitations

| Item | Plan |
|---|---|
| `messageId` starts at 1 on every start of `Original-QueueProc` | Step 5: `max(maxIdCopy, maxIdLocal) + 1`. |
| Until Step 5 a restart of `Original-QueueProc` loses messages: the new messages get IDs 1, 2, ... again, the Copy sees them as duplicates of the stored ones and acknowledges them without writing them, so the Original removes them although they were never stored | Step 5 (`messageId` continues after the highest stored ID). Do not restart the queue process against the real Copy before then. |
| No reconnect: after the Copy connection breaks, sending stops; messages stay pending and devices block once the queue is full | Step 4 (retry/reconnect, resend). |
| One message at a time, no send window | Step 4 (window of 64). |
| No `LocalLog`: pending messages are lost if `Original-QueueProc` itself dies | Step 4. |
| `PendingQueue` finds a `messageId` by a linear scan (fine for window 1) | Step 4: a hash map once the window is 64. |
| Pairing is retried every 500 ms without limit while the Copy side is unreachable | Accepted; Step 4 adds the reconnect policy. |
| No graceful shutdown; threads are detached | Step 6. |
| M2 verified only against the test double | Needs B's `CopyMaster` and `CopyQueueProc`. |

Open items from the PR #4 review (socket timeouts, process `HANDLE` instead of PID in `OriginalMaster`,
the Step 2 timeout test) are unchanged; the accept loop of `Original-QueueProc` now pauses after a failed
`Accept` (review item 5 for the queue process; `OriginalMaster` still retries at once).

## 9. Next Step

Step 4 (20.12-28.12): send window of 64, retry/reconnect, `LocalLog`.
