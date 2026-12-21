# Step 2 - Repository Status (Member B: CopyMaster / temporary Copy-QueueProc)

Status date: 2026-12-19
Branch: `b/step-2-copy-master` (based on `development` at `c1c1254`, after PR #10 was merged)

## 1. Scope

Step 2 for Member B covers the Copy side of the master processes and pairing:

- `CopyMaster` (TCP 6000) finds or starts a `Copy-QueueProc` for a queue and answers `PAIR_HELLO` with
  `PAIR_HELLO_REPLY` (port), the same pattern as `OriginalMaster` uses for `CONNECT`;
- a temporary `Copy-QueueProc` `main` that listens on port 0, reports its port through the ready pipe and accepts
  the direct connection from `Original-QueueProc`;
- end-to-end tests that start the real `CopyMaster.exe`;
- Member B's approval of the contract (`docs/PROTOCOL_CONTRACT.md`, "Approvals"; the freeze date is still open,
  issue #7).

`DATA` -> durable write -> `ACK` is Step 3 and not part of this branch.

## 2. Commits

| Commit | Description |
|---|---|
| `01a3248` | `feat(copy-master): answer PAIR_HELLO with the Copy-QueueProc port` |
| `e608765` | `feat(copy-queue-proc): add temporary main that reports its port` |
| `e439b86` | `test(copy-master): add end-to-end and relaunch tests for CopyMaster` |
| `f461474` | `docs(contract): add Member B approval` |

## 3. Implemented Components

### 3.1 `CopyMaster`

| File | Content |
|---|---|
| `QueueRegistry.h/.cpp` | Same as in `OriginalMaster`: fixed table of 64 entries, queue name -> port and process ID. No lock of its own; `main.cpp` locks it. |
| `ProcessLauncher.h/.cpp` | Same as in `OriginalMaster`: starts `CopyQueueProc --queue <name> --ready-pipe <handle>` with an anonymous pipe, waits up to `QUEUE_PROC_READY_TIMEOUT_MS` (5000 ms) for the 2-byte port, and terminates the child if it does not report one. |
| `main.cpp` | Listens on `COPY_MASTER_PORT` (6000) and starts one detached thread per connection. The thread reads one frame and answers once, then closes the connection. |

Replies of `CopyMaster`:

| Request | Reply |
|---|---|
| `PAIR_HELLO` with a valid queue name | `PAIR_HELLO_REPLY` with the port of the running process, or of a newly started one. A registered process that has exited is started again. |
| Any other message type (`DATA`, `CONNECT`, ...) or an invalid queue name | `ERROR_MSG(ERR_BAD_FRAME)` |
| The process cannot be started, or the registry is full | `ERROR_MSG(ERR_QUEUE_LAUNCH_FAILED)` |

Find-or-launch runs under one lock, so two concurrent `PAIR_HELLO`s for one queue start only one process.
`CopyMaster` never forwards a frame: `DATA`, `ACK` and `GET_MESSAGES`/`RESPONSE` go over the direct connection.

### 3.2 `Copy-QueueProc` (Step 2 version)

`main.cpp` parses `--queue` and `--ready-pipe`, listens on port 0 and reports the port with `ReportReadyPort`
(port 0 if it cannot listen). It accepts one connection at a time and reads and drops frames until
`Original-QueueProc` closes it.

### 3.3 Project Changes

| Project | Change |
|---|---|
| `Protocol.Tests.vcxproj` (+ `.filters`) | Added `CopyMasterTests.cpp` and `ProjectReference`s to `CopyMaster` and `CopyQueueProc`, so their executables are built before the tests run. Nothing was removed. |

No `.sln` changes. `CopyMaster.vcxproj` and `CopyQueueProc.vcxproj` were not changed (the files were already registered).

## 4. x64 Debug Build

Command run (Git Bash):

```bash
"/c/Program Files/Microsoft Visual Studio/18/Community/MSBuild/Current/Bin/MSBuild.exe" Replication.sln -t:Rebuild -p:Configuration=Debug -p:Platform=x64 -m -v:minimal -nologo
```

Result: **Build succeeded**, **0 errors**, **0 warnings** (`f461474`).

## 5. Tests

| Executable | Result |
|---|---|
| `bin\x64\Debug\Protocol.Tests.exe` | exit code `0`, **78 PASS, 0 FAIL** (includes the two new tests) |
| `bin\x64\Debug\DataStructures.Tests.exe` | exit code `0`, **33 PASS, 0 FAIL** |
| `bin\x64\Debug\Storage.Tests.exe` | exit code `0`, **19 PASS, 0 FAIL** |

New tests in `tests/Protocol.Tests/CopyMasterTests.cpp` (they need port 6000: no other `CopyMaster` may run):

| Test | Checks |
|---|---|
| `CopyMasterEndToEnd` | Unknown queue: a process is started and its port accepts a TCP connection. Known queue: same port, no new process. Second queue: own process and port. Two concurrent `PAIR_HELLO`s for a new queue: same port, one process. `DATA`, `CONNECT`, `"bad name"`, `"Red-E2E"` and `"nul"` get `ERROR_MSG(ERR_BAD_FRAME)` and start no process. |
| `CopyMasterRelaunchesDeadQueueProc` | The queue process is killed; the next `PAIR_HELLO` starts a new one, and the request after that reuses it. |

### 5.1 Manual Checks

Run on one machine with `OriginalMaster.exe`, `CopyMaster.exe` and small PowerShell clients (not in the repository).

| Check (plan, Step 2) | Result |
|---|---|
| Unknown and existing queue name, two queues | `red1` gets a port, `red1` again the same port, `red2` a different port; 2 `CopyQueueProc` processes |
| Wrong message type | `CONNECT` sent to `CopyMaster` gets `ERROR_MSG` code 3 (`ERR_BAD_FRAME`) |
| Failed launch (`CopyQueueProc.exe` renamed) | `ERROR_MSG` code 4 (`ERR_QUEUE_LAUNCH_FAILED`) after 32 ms; `CopyMaster` keeps running |
| Two concurrent requests for one queue | both replies port 55796, one process, one `queue 'red5' -> ...` log line |
| Other side unavailable | `OriginalQueueProc` logs `Copy side not reachable, retrying every 500 ms`; after `CopyMaster` is started it logs `paired with Copy-QueueProc 127.0.0.1:57765` without a restart |
| M1: `Connect("red1")` | `CONNECT_REPLY` with the `Original-QueueProc` port; `Get-NetTCPConnection` shows an established connection `OriginalQueueProc` <-> `CopyQueueProc` (ports 65258 <-> 65256), with no master in the path |

## 6. Items for Member A to Review

| Item | Reason |
|---|---|
| `Protocol.Tests.vcxproj` (+ `.filters`) | Member A's project (Section 3.3). |
| `StartCopyMasterInJob` in `CopyMasterTests.cpp` | A copy of `StartMasterInJob` (`ProcessTestHelpers`) that starts `CopyMaster.exe`. It could be replaced by an executable-name parameter in `StartMasterInJob`. |
| `docs/PROTOCOL_CONTRACT.md` | Only column B of the approvals table; the freeze date is to be agreed in issue #7. |
| Launch timeout and retry | `CopyMaster` uses `QUEUE_PROC_READY_TIMEOUT_MS` (5000 ms); `Original-QueueProc` repeats `PAIR_HELLO` every 500 ms (contract Sections 5 and 13.4). No change proposed. |

## 7. Known Limitations

| Item | Plan |
|---|---|
| One global launch lock: a slow launch delays `PAIR_HELLO`s for other queues by up to 5 s | Same as `OriginalMaster`; accepted for now. |
| Fixed registry of 64 queues instead of `StringHashMap` | Same as `OriginalMaster`; can be replaced later. |
| `QueueRegistry` and `ProcessLauncher` are copies of the `OriginalMaster` files | Kept separate to follow project ownership; could move to a shared library later. |
| `IsProcessAlive` checks a queue process by PID only (PID reuse) | Same as `OriginalMaster`; keep the process `HANDLE` instead, before Step 6. |
| No socket timeouts: a client that connects and sends nothing holds a master thread | Later step. |
| Client threads are detached, `CopyMaster` has no shutdown, and queue processes keep running after it exits | Step 6. |
| `Copy-QueueProc` only reads and drops frames | Step 3 (`ReceiverThread`, `WriterThread`, durable write, `ACK`). |
| Tested on one machine and one build folder only | Two folders / two machines in Step 9 (hosts from environment variables, contract Section 13.3). |

## 8. Next Step

Step 3: `Copy-QueueProc` (`ReceiverThread`, `WriterThread` with append and `FlushFileBuffers` per message, then
`ACK`; duplicate check with `LogIndex`) and `DeviceSimulator`.
