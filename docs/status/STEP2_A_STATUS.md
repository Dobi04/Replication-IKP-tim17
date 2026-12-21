# Step 2 - Repository Status (Member A: OriginalMaster / ClientLib.Connect)

Status date: 2026-12-10
Branch: `a/step-2-original-master` (based on `development` at `7ca59f0`)

## 1. Scope

Step 2 for Member A covers the Original side of queue discovery:

- queue name validation shared by all components (`QueueName`);
- the ready-pipe mechanism a master uses to learn the port of a queue process it started (`ReadyPipe`);
- `OriginalMaster`: `QueueRegistry`, `ProcessLauncher` and the `CONNECT` / `CONNECT_REPLY` server on port 5000;
- a minimal `OriginalQueueProc` that listens on port 0, reports its port and accepts connections;
- `ClientLib.Connect`;
- real tests in `Protocol.Tests`.

Member B's Step 2 work (`CopyMaster`) is not part of this branch. No Step 3+ work is included
(no `DeviceWorker`, `SendMessage`, `PAIR_HELLO` or `BUSY`).

## 2. Commits

See the pull request from `a/step-2-original-master` into `development` for the commit list.

## 3. Implemented Components

### 3.1 `Common` (new shared files)

| File | Content |
|---|---|
| `QueueName.h/.cpp` | `IsValidQueueName(name)`: 1..127 characters from `[a-z0-9_-]` (lowercase only), not a reserved Windows device name (`con`, `prn`, `aux`, `nul`, `com0`..`com9`, `lpt0`..`lpt9`); `NULL` and empty names are invalid. No allocation. Rule defined in `PROTOCOL_CONTRACT.md` Section 13.1. |
| `ReadyPipe.h/.cpp` | `ParseQueueProcArgs(argc, argv, queueName, capacity, readyPipe)` parses `--queue <name> --ready-pipe <handle>` in any order; outputs are written only on success. `ReportReadyPort(readyPipe, port)` writes the port as 2 bytes big-endian and always closes the handle. Defines `QUEUE_PROC_ARG_QUEUE`, `QUEUE_PROC_ARG_READY_PIPE`, `READY_PORT_SIZE`. |

Both files are in `Common` so that B's `CopyQueueProc` can reuse them.

### 3.2 `OriginalMaster`

| File | Content |
|---|---|
| `QueueRegistry.h/.cpp` | Fixed table of `MAX_REGISTERED_QUEUES` (64) entries `{ name, port, processId }`. `Register` adds or updates (never duplicates), `Find`, `Size`, `Clear`. Not thread-safe; the master serializes access. No STL. |
| `ProcessLauncher.h/.cpp` | `Launch(executablePath, queueName, timeoutMs, processId, port)`: creates an anonymous pipe, starts the queue process so that it inherits **only** the pipe's write end (`PROC_THREAD_ATTRIBUTE_HANDLE_LIST`), and waits up to `timeoutMs` for the 2-byte port. On timeout, broken pipe or port 0 the child is terminated. Outputs are written only on success. |
| `main.cpp` | Listens on `ORIGINAL_MASTER_PORT` (5000). One short-lived detached thread per connection reads one frame, answers and closes. Find-or-launch runs under one lock, so two concurrent `CONNECT`s for one queue start one process. A registered process that has exited is launched again and its entry is updated. |

Replies of `OriginalMaster`:

| Request | Reply |
|---|---|
| `CONNECT` with a valid name | `CONNECT_REPLY` (`PortBody`, port of `OriginalQueueProc`) |
| Wrong message type, body shorter than 128 B, or invalid name | `ERROR_MSG(ERR_BAD_FRAME)` |
| Queue process cannot be started, or the registry is full | `ERROR_MSG(ERR_QUEUE_LAUNCH_FAILED)` |
| Frame that cannot be read (bad header, body larger than 128 B, closed connection) | Connection closed without a reply |

### 3.3 `OriginalQueueProc` (Step 2 version)

`main.cpp` parses its arguments, listens on port 0 from startup (BUSY option (a), see Section 7),
reports the assigned port through the ready pipe and then accepts and immediately closes connections.
If it cannot listen it closes the pipe without a report, so the master sees the failure at once.
Real device handling comes in Step 3.

### 3.4 `ClientLib.Connect`

`Connect(queueName)` validates the name, reads the master host from the `REPLICATION_ORIGINAL_HOST`
environment variable (default `127.0.0.1`), sends `CONNECT` to port 5000, accepts only a `CONNECT_REPLY`
with a nonzero port, and opens and keeps a TCP connection to the queue process. A new `Connect` replaces
the previous connection; calls are serialized by a lock. `ClientLib.h` is included last in `ClientLib.cpp`
because it removes the Windows `SendMessage` macro.

### 3.5 CONNECT / CONNECT_REPLY Flow and Ready Pipe

```mermaid
sequenceDiagram
    participant C as ClientLib.Connect
    participant M as OriginalMaster (5000)
    participant L as ProcessLauncher
    participant Q as OriginalQueueProc

    C->>M: CONNECT (QueueNameBody, 128 B)
    M->>M: lock; registry.Find(name)
    alt registered and process alive
        M-->>C: CONNECT_REPLY (port)
    else not registered or process exited
        M->>L: Launch(path, name, 5000 ms)
        L->>L: CreatePipe; read end not inheritable
        L->>Q: CreateProcess "--queue name --ready-pipe handle" (inherits only the write end)
        L->>L: close own copy of the write end
        Q->>Q: Listen(0)
        Q-->>L: 2 bytes big-endian port, then close pipe
        L-->>M: processId, port
        M->>M: registry.Register(name, port, processId); unlock
        M-->>C: CONNECT_REPLY (port)
    end
    C->>Q: TCP connect to port (connection kept)
```

Ready-pipe details:

- the port is never passed on the command line; only the pipe handle is;
- the master polls the pipe with `PeekNamedPipe` every 10 ms until `QUEUE_PROC_READY_TIMEOUT_MS` (5000 ms);
- because the parent closes its copy of the write end, a child that exits without reporting shows up as a broken pipe at once, not as a full timeout;
- no master socket is inherited by the child, because only the pipe's write end is on the inherit list.

### 3.6 Project Changes

| Project | Change |
|---|---|
| `Common.vcxproj` (+ `.filters`) | Added `QueueName.h/.cpp` and `ReadyPipe.h/.cpp`. |
| `Protocol.Tests.vcxproj` (+ `.filters`) | Added `OriginalMasterTests.cpp`; compiles `src\apps\OriginalMaster\QueueRegistry.cpp` and `ProcessLauncher.cpp` directly; `ProjectReference` to `ClientLib` (linked); build-order-only `ProjectReference`s to `OriginalMaster` and `OriginalQueueProc` (`ReferenceOutputAssembly=false`, `LinkLibraryDependencies=false`), because the tests start these executables from the same `bin\x64\Debug` folder. |

No `.sln` changes. No files owned by Member B were modified. `Protocol.h`, `MessageTypes.h`, `Constants.h`
and `LogFormat.h` are unchanged. `PROTOCOL_CONTRACT.md` got a new Section 13 (queue names, `CONNECT` error
replies, host selection) as a proposal for both members to approve, as requested in the PR #4 review.

## 4. x64 Debug Build

Command run:

```bash
"/c/Program Files/Microsoft Visual Studio/18/MSBuild/Current/Bin/MSBuild.exe" Replication.sln -t:Rebuild -p:Configuration=Debug -p:Platform=x64 -m -v:minimal
```

Result: **Build succeeded**, **0 errors**, **0 warnings** (all 14 projects).

## 5. Tests

`bin\x64\Debug\Protocol.Tests.exe` was run with a 120-second timeout after checking that no `OriginalMaster.exe`
or `OriginalQueueProc.exe` was running: exit code `0`, **45 PASS, 0 FAIL** (34 Step 1 tests + 11 Step 2 tests).
The same result was obtained in 3 consecutive runs after the PR #4 review changes. After every run no `OriginalMaster.exe` or
`OriginalQueueProc.exe` process was left running.

The 34 Step 1 tests (`ByteOrderTests.cpp`, `FrameTests.cpp`, `TcpFrameTests.cpp`, `SyncTests.cpp`) are unchanged and all PASS.

New tests in `OriginalMasterTests.cpp` (run in this order):

| Test | Result | What it checks |
|---|---|---|
| `QueueNameValidation` | PASS | Valid names, 127-character limit, empty/`NULL`, space, quote, `.` and path characters rejected; uppercase rejected. |
| `QueueNameRejectsReservedDeviceNames` | PASS | `con`, `prn`, `aux`, `nul`, `com0`-`com9`, `lpt0`-`lpt9` rejected (also by `QueueRegistry`); names that only contain them (`console`, `com10`) allowed. |
| `QueueRegistryRegisterFindUpdate` | PASS | Register, find, update in place without a duplicate, clear. |
| `QueueRegistryRejectsInvalidInputAndOverflow` | PASS | Invalid name/port rejected; 64 entries fit, the 65th is rejected; updating an existing entry still works when full. |
| `QueueProcArgsParsing` | PASS | Both argument orders; missing, dangling, unknown and duplicate options; bad, negative and zero handle; small buffer; `NULL` arguments; outputs unchanged on failure. |
| `ReadyPortTravelsThroughPipe` | PASS | Exactly 2 big-endian bytes arrive; port 0 is not written but the pipe is closed; invalid handles rejected. |
| `ProcessLauncherStartsQueueProcAndGetsPort` | PASS | Real `OriginalQueueProc.exe` reports a port; a TCP connect to it succeeds immediately. |
| `ProcessLauncherRejectsBadInput` | PASS | Missing executable, invalid name, `NULL` arguments; outputs stay unchanged. |
| `OriginalMasterEndToEnd` | PASS | Real `OriginalMaster.exe` in a kill-on-close job: `Connect` works, the same queue reuses its process, two concurrent `CONNECT`s start exactly one process, wrong type, invalid name, uppercase name and a reserved name get `ERROR_MSG(ERR_BAD_FRAME)` without starting a process. |
| `OriginalMasterRelaunchesDeadQueueProc` | PASS | After the registered `OriginalQueueProc` is killed, `Connect` succeeds again with exactly one new process; a further `Connect` reuses it. |
| `ProcessLauncherFailsWhenChildNeverReports` | PASS | A child that never reports (`OriginalMaster.exe`) makes `Launch` fail within the timeout and is terminated. Kept last because the child briefly listens on port 5000. |

Test infrastructure notes:

- the end-to-end tests count processes through the job object; the master is started without
  `CREATE_NO_WINDOW`, because that flag makes Windows place a hidden `conhost.exe` in the job;
- a `JobGuard` stops the job and waits for every process in it to exit, also when an assertion fails,
  so port 5000 is free for the next test and no process is left behind.

### 5.1 Manual Smoke Test

`OriginalMaster.exe` was started in the background and one raw `CONNECT` for `smoke` was sent from PowerShell
(`TcpClient`, header `01 01 00 00 00 80` + 128-byte zero-padded name). The reply was `01 02 00 00 00 02` + a
2-byte nonzero port (`CONNECT_REPLY`), and a TCP connect to that port succeeded. Both processes were then stopped.
No Windows Firewall prompt or block occurred (loopback).

## 6. Items for Member B to Review

| Item | Reason |
|---|---|
| Queue name rule (contract Section 13.1): `[a-z0-9_-]`, length 1..127, no reserved device names | Changed after the PR #4 review: lowercase only (instead of case-insensitive comparison), so `Orders` and `orders` can never be two queues sharing one log file, and every component can keep plain `strcmp`. |
| `ERROR_MSG(ERR_BAD_FRAME)` for an invalid `CONNECT` or name (contract Section 13.2) | Shared protocol behavior; answers contract open question 7 for the master side. |
| `REPLICATION_ORIGINAL_HOST` environment variable (contract Section 13.3) | How `ClientLib` finds the master on another machine. |
| Shared `Common` files `QueueName` and `ReadyPipe` | Intended for reuse by `CopyQueueProc` / `CopyMaster` (same ready-pipe mechanism as contract section 5). |

## 7. Assumptions

| Assumption | Note |
|---|---|
| The protocol contract is treated as approved | B has not ticked the approvals table in `PROTOCOL_CONTRACT.md` yet; Section 13 was added for both members to approve. |
| BUSY option (a) | `OriginalQueueProc` listens from startup and reports its port immediately; sending `BUSY` during the integrity update is Step 5. |

## 8. Known Limitations

| Item | Plan |
|---|---|
| One global launch lock in `OriginalMaster`: a slow launch delays `CONNECT`s for other queues by up to 5 s | Accepted for now; can be split per queue later. |
| Fixed registry of 64 queues | Accepted; a `HashMap` can replace it once B's data structures exist. |
| Client threads are detached and the master has no shutdown | Step 6 (graceful shutdown). |
| Queue processes keep running after the master exits | Step 6. |
| `OriginalQueueProc` only accepts and closes connections | Step 3 (`AcceptThread`, `DeviceWorker`). |
| `IsProcessAlive` checks a queue process by PID only: if the process dies and Windows reuses its PID for another process, the master would treat the queue as alive. Very unlikely. | Keep the process `HANDLE` in the registry instead of the PID (PR #4 review, item 4); can be done before Step 6. |
| No socket timeouts: a client that connects and sends nothing holds a master thread forever, and `ClientLib.Connect` waits for the master forever (PR #4 review, item 3) | Later step; not required for merge. |
| The accept loop in `OriginalMaster` retries at once if `Accept` keeps failing (PR #4 review, item 5) | Later step; not required for merge. |
| `ProcessLauncherFailsWhenChildNeverReports` passes through a broken pipe instead of the timeout when port 5000 is busy (PR #4 review, item 6) | Later step; not required for merge. |
| `PAIR_HELLO` / `CopyMaster` pairing not done | M1 is only half reached: `Connect` reaches `OriginalQueueProc`, but the pair connection needs B's `CopyMaster` (Step 2 B) and `PAIR_HELLO` (Step 3). |

## 9. Next Step

Step 3: walking skeleton `DEVICE_DATA` -> `DATA` -> `ACK` (`OriginalQueueProc` threads, `ClientLib.SendMessage`).
