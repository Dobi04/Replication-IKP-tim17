# Step 3 - Repository Status (Member B: Copy-QueueProc / DeviceSimulator)

Status date: 2026-12-22
Branch: `b/step-3-copy-queue-proc` (based on `development` at `86f7a9a`, after PR #13 was merged)

## 1. Scope

Step 3 for Member B covers the basic Copy side of one queue:

- `Copy-QueueProc`: `ReceiverThread` and `WriterThread`; append and `FlushFileBuffers` per message, then `ACK`;
  duplicate check with `LogIndex`;
- `DeviceSimulator`: queue name, number of devices, number of messages, interval; prints sent and confirmed;
- Member B's approval of contract Sections 5.1, 13.6, 7 and 13.5 and of the freeze date
  (`docs/PROTOCOL_CONTRACT.md`).

As the plan says for Step 3: no send window of 64 and no batch flush; one message, its `ACK`, then the next.

## 2. Commits

| Commit | Description |
|---|---|
| `a802942` | `feat(copy-queue-proc): add shared context and writer thread` |
| `6c6c109` | `feat(copy-queue-proc): add receiver thread` |
| `a6cc350` | `feat(copy-queue-proc): open the queue log and start the receiver and writer threads` |
| `7275faa` | `feat(copy-queue-proc): send ERROR_MSG and close the connection when a write fails` |
| `ab6c87f` | `feat(device-simulator): send measurements through ClientLib and report sent and confirmed` |
| `6139e2b` | `test(copy-queue-proc): check that each message is in the log before its ACK and a duplicate is not written again` |
| `338397e` | `docs: add Step 3 Member B status and freeze the contract with Member B approval` |
| (this commit) | `docs`: Member B approval of contract Sections 7 and 13.5; Known Limitations updated after the PR #14 review |

## 3. Implemented Components

### 3.1 `Copy-QueueProc`

| File | Content |
|---|---|
| `CopyQueueProcContext.h` | State shared by the threads: queue name, the `Queue` of received messages with its `CriticalSection` and auto-reset `Event`, `LogIndex`, `AppendOnlyLog` and the `TcpConnection` to `Original-QueueProc`. Created once in `main`. |
| `ReceiverThread.h/.cpp` | Reads frames from `Original-QueueProc`. A `DATA` frame of 24 B is copied into a `DataBody` created with `new`, pushed into the queue under the lock, and the writer is woken. Other frames are logged and skipped. Ends when `ReadFrame` fails. |
| `WriterThread.h/.cpp` | Waits for the event and pops one message under the lock. A new `messageId` is written with `AppendBatch(message, 1)` and `Flush()` (`FlushFileBuffers`) and added to `LogIndex`; only then the `ACK` with the same `messageId` is sent. A duplicate is not written again but gets an `ACK`. If the append or the flush fails: no `ACK`, `ERROR_MSG(ERR_UNKNOWN)` and `Shutdown()` of the connection (contract 13.4). The writer deletes every message it popped. |
| `main.cpp` | Parses `--queue` and `--ready-pipe`, builds `copy-data\<queue>.log` next to the executable, rebuilds `LogIndex` from it and opens the log (port 0 is reported if that fails). Then listens on port 0, reports the port, accepts the connection from `Original-QueueProc` and starts the writer, then the receiver. |

Message flow:

```text
Original-QueueProc --DATA--> ReceiverThread --Push + Set--> Queue --Wait + Pop--> WriterThread
                                                                                      |
Original-QueueProc <--ACK------------------------------- append + FlushFileBuffers + LogIndex.Add
```

### 3.2 `DeviceSimulator`

`DeviceSimulator <queue> <devices> <messages> <interval ms>`: `Connect(queue)`, then `<messages>` measurements
with `SendMessage` and a pause of `<interval ms>`, then prints `sent X, confirmed Y`. `SendMessage` has no reply,
so "confirmed" is how many messages of this device were added to `GetMessages` (read before and after sending,
waiting at most 5 s). Exit code 0 only if every sent message is confirmed. Step 3 accepts one device only.

### 3.3 Project Changes

| Project | Change |
|---|---|
| `CopyQueueProc.vcxproj` (+ `.filters`) | Added `CopyQueueProcContext.h`. |

No `.sln` changes. `Protocol.Tests.vcxproj` was not changed: the new test is in `CopyMasterTests.cpp`, which is
already in the project.

### 3.4 Contract Approvals

- 2026-12-21: Member B ticked column B for "Stop signals, shutdown and time limits (Sections 5.1 and 13.6)" and
  "Freeze date", and set the contract status to "frozen".
- 2026-12-22, after the PR #14 review: Member B approved Sections 7 and 13.5 (Step 5). All "PROPOSAL - AWAITING
  APPROVAL" notes were removed (Sections 2, 3, 5, 5.1, 7, 13, 13.5, 13.6) and every item of Section 12 is marked
  resolved. Three clarifications were added:
  - Section 13.4: `RESPONSE` contains only flushed records, the same ones that may get an `ACK`;
  - Section 13.4: if `Copy-QueueProc` cannot read its log while answering `GET_MESSAGES`, it sends
    `ERROR_MSG(ERR_UNKNOWN)` and closes the connection;
  - Sections 2 and 3: the uses from Section 13.5 (`CONNECT`, `CONNECT_REPLY`, `BUSY`, `GET_MESSAGES`, `RESPONSE`
    between `ClientLib` and `Original-QueueProc`) are listed in the tables.

## 4. x64 Debug Build

Command run (Git Bash):

```bash
"/c/Program Files/Microsoft Visual Studio/18/Community/MSBuild/Current/Bin/MSBuild.exe" Replication.sln -p:Configuration=Debug -p:Platform=x64 -m -v:minimal
```

Result: **Build succeeded**, **0 errors**, **0 warnings** (`6139e2b`).

## 5. Tests

| Executable | Result |
|---|---|
| `bin\x64\Debug\Protocol.Tests.exe` | exit code `0`, **130 PASS, 0 FAIL** (includes the new test); no test process left running |
| `bin\x64\Debug\DataStructures.Tests.exe` | exit code `0`, **33 PASS, 0 FAIL** |
| `bin\x64\Debug\Storage.Tests.exe` | exit code `0`, **19 PASS, 0 FAIL** |

New test in `tests/Protocol.Tests/CopyMasterTests.cpp` (needs port 6000: no other `CopyMaster` may run):

| Test | Checks |
|---|---|
| `CopyQueueProcStoresEachMessageBeforeItsAck` | The test plays `Original-QueueProc`: `PAIR_HELLO` through the real `CopyMaster.exe`, then 100 `DATA` frames one at a time, each with a 5 s limit for its `ACK`. After every `ACK` the message is already the last record of `copy-data\red-copy-store.log`. Message 50 sent again gets its `ACK`, and the log still holds exactly 100 records. |

`DeviceSimulator` was not run: with the current `development` it cannot connect (Section 6).

## 6. Items for Member A to Review

| Item | Reason |
|---|---|
| M2 with the current `development` | `Original-QueueProc` is at Step 6 and needs three things `Copy-QueueProc` does not do yet: an answer to `GET_MESSAGES` at the start of every connection (without it devices stay `BUSY`), more than one message per writer wake-up (it sends up to 64 without waiting), and a new connection after a break. These are Member B's Step 4 and Step 5; M2 is run together after them. |
| `docs/PROTOCOL_CONTRACT.md` | Column B of two approval rows, the removed proposal notes, Section 12 and the three clarifications (Section 3.4). |
| `DeviceSimulator` "confirmed" | Counted through `GetMessages`, so it also needs the Step 5 answer on the Copy side. |

Files owned by Member A: none changed.

## 7. Known Limitations

| Item | Plan |
|---|---|
| The writer takes one message per wake-up | Step 4 (drain the queue, batch write). |
| One connection from `Original-QueueProc` per process start; no reconnect | Step 4. |
| `GET_MESSAGES` is skipped by the receiver | Step 5 (`IntegrityResponder`). |
| The log folder is fixed next to the executable | Two folders / two machines in Step 9. |
| Threads never stop and the context is not freed; `main` sleeps forever | Step 6. |
| If `CopyMaster` is restarted while its `Copy-QueueProc` is still running, the old process keeps the log open; the new one cannot open it, so `PAIR_HELLO` gets `ERR_QUEUE_LAUNCH_FAILED` until the old process is killed | Step 6 (`--parent-process`, Section 5.1). |
| After a failed write the log is not closed and reopened | Step 4. |
| `DeviceSimulator` supports one device | More devices (separate processes, because ClientLib keeps one connection per process) for M3. |

## 8. Next Step

Step 4 on the Copy side: the writer drains the whole queue after a wake-up and writes it as one batch, and
`Copy-QueueProc` accepts a new connection after a break. Then Step 5 (`GET_MESSAGES` / `RESPONSE`) and M2
together with Member A.
