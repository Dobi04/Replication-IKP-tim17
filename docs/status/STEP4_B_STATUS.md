# Step 4 - Repository Status (Member B: batch write, log recovery, reconnect)

Status date: 2026-12-22
Branch: `b/step-4-batch-writer` (based on `development` at `0045dff`, after PR #14 was merged)

## 1. Scope

Step 4 for Member B makes the Copy side of one queue reliable and faster:

- the writer stores up to `WRITE_BATCH_MAX` (64) messages with one append and one `FlushFileBuffers`, then sends an
  `ACK` for each message;
- a failed write gives no `ACK`; the log and the index are recovered before the next write;
- `LogIndex` is rebuilt from the log at startup (since Step 3) and after a failed write;
- `Copy-QueueProc` accepts a new connection after a break.

`GET_MESSAGES` / `RESPONSE` (Step 5) and graceful shutdown (Step 6) are not part of this branch.

## 2. Commits

| Commit | Description |
|---|---|
| `a88984f` | `feat(copy-queue-proc): write messages in batches, recover the log after a failed write and accept new connections` |
| `b988b59` | `test(copy-queue-proc): cover batches, a failed write, a broken connection and a restart` |
| (this commit) | `docs`: Step 4 Member B status |

## 3. Implemented Components

| File | Change |
|---|---|
| `WriterThread.h/.cpp` | `TakeBatch` takes everything that is waiting, up to 64 messages. `StoreBatch` leaves out messages that are in `LogIndex` or earlier in the same batch, writes the rest with one `AppendBatch` and one `Flush`, and adds them to the index. Only then `SendAck` runs for every message, also for duplicates. The thread ends when the receiver has ended and the queue is empty. |
| `ReceiverThread.h/.cpp` | When the connection breaks it shuts the connection down, sets `receiving` to false and wakes the writer. |
| `CopyQueueProcContext.h` | New fields `receiving`, `logPath` and `logReady`. `OpenLog()` closes the log, rebuilds the index, opens the log and flushes it; used at startup and after a failed write. |
| `main.cpp` | Accept loop: one connection at a time, each with its own receiver and writer. Both threads end before the next `Accept`, so an old `ACK` cannot go to a new connection. |

After a failed append, flush or index update no message of the batch gets an `ACK`. The writer sends
`ERROR_MSG(ERR_UNKNOWN)`, ends the connection (contract Section 13.4) and drops the other messages of that connection;
`Original-QueueProc` sends them again. The flush in `OpenLog()` is needed because a record left by a killed process may
not be on the disk yet, and a duplicate may get an `ACK` only for a durable record (contract Section 10).

No `.sln`, `.vcxproj` or contract changes.

## 4. x64 Debug Build

```bash
"/c/Program Files/Microsoft Visual Studio/18/Community/MSBuild/Current/Bin/MSBuild.exe" Replication.sln -p:Configuration=Debug -p:Platform=x64 -m -v:minimal
```

Result: **0 errors**, **0 warnings**.

## 5. Tests

| Suite | Result |
|---|---|
| `Protocol.Tests` | **131 PASS, 0 FAIL, 2 not run** (of 133) |
| `DataStructures.Tests` | **33 PASS, 0 FAIL** |
| `Storage.Tests` | **19 PASS, 0 FAIL** |

Port 5000 was in use on the test machine, so `Protocol.Tests` ran from a temporary copy of the sources in which the
master ports and the list of tests can be set, in four parts. Not run: `ShutdownMasterDuringLaunch` and
`ShutdownMasterTerminatesOnlyAStuckQueueProc` (Original side, not changed here).

New tests in `tests/Protocol.Tests/CopyMasterTests.cpp`; the test plays `Original-QueueProc`:

| Test | Checks |
|---|---|
| `CopyQueueProcAcksEveryMessageOfABatch` | 100 messages, each sent twice in a row without waiting: 200 `ACK`s, and the log holds each message once. |
| `CopyQueueProcSendsNoAckWhenTheWriteFails` | The end of the log file is locked, so `WriteFile` fails: no `ACK`, also on a new connection while the lock is held. After the unlock the resent messages are stored once, in order. |
| `CopyQueueProcM3DisconnectAndRestartNoLossNoDuplicates` | 10,000 messages of 10 devices with a window of 64: a disconnect at 2000 `ACK`s with unread `ACK`s, `Copy-QueueProc` killed at 5000. The log holds exactly 1..10000, in order. |

## 6. Known Limitations

| Item | Plan |
|---|---|
| M3 with the real `Original-QueueProc`, including its restart with local pending messages, was not run: it starts with `GET_MESSAGES` | After Step 5 (`IntegrityResponder`). |
| A partly written record and a failed `FlushFileBuffers` are handled in the code but not covered by a test | Open. |
| If the machine of `Original-QueueProc` disappears without closing the connection, the receiver keeps waiting and a new connection is not accepted | Open; check in the two-machine rehearsal (Step 9). |
| The process does not stop by itself and has no `--parent-process` handling | Step 6. |

## 7. Next Step

Step 5 on the Copy side: answer `GET_MESSAGES` with `RESPONSE` packets, then M2 and M3 together with Member A.
