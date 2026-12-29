# Step 5 - Repository Status (Member B: answer to GET_MESSAGES)

Status date: 2026-12-29
Branch: `b/step-5-integrity-responder` (based on `development` at `1d823fd`, after PR #16 was merged)

## 1. Scope

Step 5 for Member B is the Copy side of the integrity update (contract Sections 7 and 13.4):

- `Copy-QueueProc` answers every `GET_MESSAGES` with all stored messages, in log order, in `RESPONSE` packets of at
  most `INTEGRITY_PACKET_MAX_RECORDS` (500) records;
- only the final packet has `isLast = 1`; an empty log gives one packet with `count = 0` and `isLast = 1`;
- the log is read and sent packet by packet, so the memory use does not depend on the number of stored messages.

Graceful shutdown (Step 6) is not part of this branch.

## 2. Commits

| Commit | Description |
|---|---|
| `8cfb844` | `feat(copy-queue-proc): send stored messages in RESPONSE packets` |
| `ddf16ff` | `feat(copy-queue-proc): pass GET_MESSAGES requests from the receiver to the writer` |
| `e05de1a` | `feat(copy-queue-proc): answer GET_MESSAGES from the writer thread` |
| `0cb803a` | `test(copy-queue-proc): cover GET_MESSAGES with an empty log, 10,000 messages and later writes` |
| (this commit) | `docs`: Step 5 Member B status |

## 3. Implemented Components

| File | Change |
|---|---|
| `IntegrityResponder.h/.cpp` | `SendStoredMessages` reads the log with `AppendOnlyLog::ReadAll` and collects the records in one packet buffer. A full packet is sent only when another record follows it, so the final packet is always the one with `isLast = 1` and no empty packet is added. The planned class with `Start` and `Stop` was replaced by this function. |
| `CopyQueueProcContext.h` | New field `messagesRequested`, guarded by `receivedLock`. One flag is enough: Original has at most one open `GET_MESSAGES` on the connection. |
| `ReceiverThread.cpp` | A `GET_MESSAGES` with an empty body sets `messagesRequested` and wakes the writer. |
| `WriterThread.cpp` | `TakeBatch` also takes the request. The writer first stores and acknowledges the messages it has taken, then calls `SendStoredMessages`. |

**The writer thread sends the answer.** It is already the only thread that uses the log and the only one that sends on
the connection. A separate thread would need a lock for the socket and another one for the log. While the packets are
sent no message is written; this is allowed, because Original does not check `ACK_TIMEOUT_MS` during a transfer and has
at most 64 messages in flight.

**Only durable records are sent.** The writer flushes every batch before it handles a request. After a failed write the
log is opened again before it is read.

**Errors.** If the log cannot be read or a packet cannot be sent, the writer sends `ERROR_MSG(ERR_UNKNOWN)` and ends the
connection, as after a failed write. The final packet is then not sent, so Original cannot take a part of the messages
for all of them.

No `.sln`, `.vcxproj` or contract changes, and no changes in files of Member A.

## 4. x64 Debug Build

```bash
"/c/Program Files/Microsoft Visual Studio/18/Community/MSBuild/Current/Bin/MSBuild.exe" Replication.sln -t:Rebuild -p:Configuration=Debug -p:Platform=x64 -m -v:minimal
```

Result: **0 errors**, **0 warnings**.

## 5. Tests

| Suite | Result |
|---|---|
| `Protocol.Tests` | **136 PASS, 0 FAIL** |
| `DataStructures.Tests` | **33 PASS, 0 FAIL** |
| `Storage.Tests` | **19 PASS, 0 FAIL** |

New tests in `tests/Protocol.Tests/CopyMasterTests.cpp`; the test plays `Original-QueueProc`:

| Test | Checks |
|---|---|
| `CopyQueueProcAnswersGetMessagesWithAnEmptyLog` | One packet with `count = 0` and `isLast = 1`; the next frame is already the `ACK` of a new message. |
| `CopyQueueProcSendsTenThousandMessagesInTwentyPackets` | 10,000 stored messages arrive in exactly 20 packets, in order, and only the last one is marked (milestone M4). |
| `CopyQueueProcStoresNewMessagesAfterGetMessages` | A message sent after the answer is written at the end of the log, and the next answer contains it. |

Manual run with the real `OriginalMaster`, `Original-QueueProc`, `CopyMaster` and `Copy-QueueProc` on one machine, with
`DeviceSimulator` as the device:

| Scenario | Result |
|---|---|
| Empty Copy, 100 messages | 100 sent, 100 confirmed |
| 9,900 more messages | 9,900 sent, 9,900 confirmed; the Copy log holds 10,000 records |
| All processes stopped and started again, 50 more messages | Original received all 10,000 records in the integrity update; 50 sent, 50 confirmed |

## 6. Known Limitations

| Item | Plan |
|---|---|
| Restart of Copy alone and a device that connects during the update were not run with the real processes of both sides | Together with Member A before M4 is closed. |
| M3 with the real `Original-QueueProc` (10 devices, forced disconnect) was not run; `DeviceSimulator` supports one device | Open, together with Member A. |
| A log read error during the answer is handled in the code but not covered by a test | Open. |
| `tests/StressTests/IntegrityUpdateTest.cpp` is still an empty skeleton | Step 7. |
| The process does not stop by itself and has no `--parent-process` handling | Step 6. |

## 7. Next Step

The remaining joint scenarios with Member A, then Step 6 on the Copy side: graceful shutdown and the leak check.
