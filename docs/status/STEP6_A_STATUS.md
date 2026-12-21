# Step 6 - Repository Status (Member A: graceful shutdown, time limits, leak checks)

Status date: 2026-12-21
Branch: `a/step-6-graceful-shutdown` (PR #11 is merged; `development` with PR #12 is merged into this branch)
State: committed and pushed; PR #13 to `development` is open and in review. The build and test results in
Sections 6 and 7 are from 2026-12-21, after `development` was merged.

## 1. Scope

Step 6 for Member A stops the Original side cleanly and closes the open items of the PR #4 review:

- `OriginalMaster` and `Original-QueueProc` stop on a signal: every thread ends by itself and is joined, all
  sockets, files and handles are closed, the exit code is 0, and it takes less than 5 s;
- a queue process also stops when its master exits for any reason;
- time limits for connecting and for request/reply exchanges; the accept loops cannot spin; the registry keeps
  process handles instead of process IDs;
- CRT leak check at exit, growth tests, and a script for the UMDH check;
- contract Sections 5.1, 13.2 and 13.6 as proposals for Member B.

Not included: stress tests (Step 7) and report chapters (Step 8). Member B's files, `Protocol.h`,
`MessageTypes.h`, `Constants.h`, `LogFormat.h` and the `.sln` were not changed.

## 2. Components

| File | Change |
|---|---|
| `Net/TcpConnection` | `SetCancelEvent` and `SetTimeout`: `Connect`, `SendAll` and `RecvAll` then use overlapped I/O and also end on the event or when the time is up. Without limits they work as before. |
| `Net/TcpListener` | `AcceptEvent` and `TryAccept`: wait for connections together with other handles. Accepted sockets are made blocking again and lose the inherited event selection. |
| `Common/Sync.h` | `ConsoleStop` (console events to one stop event), `JoinableWorker` / `WorkerList` (threads that are joined and deleted by their owner, no limit of 64), `ScopedHandle`, `Event::Handle`. `Thread::Start` no longer loses the handle of an earlier thread. |
| `Common/ReadyPipe` | Optional `--stop-event` and `--parent-process`. |
| `OriginalMaster` | `ProcessLauncher` passes the two handles and can be cancelled; `QueueRegistry` owns process and stop-event handles; `main.cpp` joins client threads and stops the queue processes. |
| `OriginalQueueProc` | Stop signals in the accept loop; shutdown order in `main.cpp`; `AcceptThread::StopDevices`, `PendingQueue::StopProducers`, `GetMessagesRelay::Stop`, `CopyLink::SetStopEvent`, `Join` for the sender and the ACK thread. |
| `ClientLib` | Time limits for `Connect`. Public signatures unchanged. |

## 3. Shutdown Sequence

```mermaid
sequenceDiagram
    participant U as User / Windows
    participant M as OriginalMaster (main)
    participant T as Client threads
    participant A as QueueProc accept (main)
    participant W as Device workers
    participant S as Sender
    participant K as ACK thread
    U->>M: Ctrl+C, Ctrl+Break or console closed (event)
    U->>A: same console event
    M->>M: close the listener
    M->>T: stop event ends receive, send and launch
    T-->>M: joined
    M->>A: set all stop events, wait at most 4 s together
    A->>A: close the listener
    A->>W: devicesStop, StopProducers, relay.Stop
    W-->>A: joined (message already read is stored first)
    A->>A: drain: wait until pending is empty, at most 2 s, only while the Copy link is up
    A->>S: senderStop, senderWake
    S->>K: Disconnect: shut down the Copy socket, wait for readerStopped
    S-->>A: joined
    A->>K: ackStop
    K-->>A: joined
    A->>A: free the context (LocalLog, staging file), WSACleanup, CRT leak check
    A-->>M: process exit, code 0
    M->>M: close handles, WSACleanup, CRT leak check, exit code 0
```

- The console event, the stop event and the end of the master can all arrive. They are separate handles of one
  wait, and the accept loop is left once, so later signals change nothing.
- The sender must end before the ACK thread: `CopyLink::Disconnect` waits until the ACK thread has stopped reading.
- Windows ends a process when the handler of `CTRL_CLOSE_EVENT` returns. The handler therefore waits for the main
  thread; the process ends when `main` returns.
- `OriginalMaster` terminates only a queue process that has not exited 4 s after the stop signal, and logs an error.
- `Original-QueueProc` still has exactly **N + 3** threads. The accept thread also waits for the stop signals and
  joins finished workers.

### 3.1 Who Wakes Which Blocked Thread

| Thread | Blocked in | Ended by |
|---|---|---|
| Accept (main) | `WaitForMultipleObjects` | Stop event, master process handle, or console event |
| Device worker | Receive, or send to a device that does not read | `devicesStop` (cancel event of the connection) |
| Device worker | `PendingQueue::Enqueue` on a full queue | `StopProducers` |
| Device worker | `GetMessagesRelay::Request` / `Next` | `GetMessagesRelay::Stop` |
| Sender | Name query, connect, `PAIR_HELLO` exchange, send to the Copy | `senderStop` (cancel event of the connection) |
| Sender | Pause between pairing attempts | `senderStop` |
| Sender | Window, integrity update | `senderWake`, then it checks `senderStop`; also polls every 100 ms |
| Sender | `Disconnect` waiting for the ACK thread | The ACK thread, whose receive has been ended |
| ACK thread | Receive from the Copy | `senderStop`, or the socket shutdown in `Disconnect` |
| ACK thread | `Deliver` waiting for a device | `GetMessagesRelay::Stop` (otherwise at most 2 s) |
| ACK thread | Waiting for the next session | `ackStop` |
| Master client thread | Receive or send | Stop event, or the 5 s limit |
| Master client thread | Launch waiting for the ready port | Stop event; the child gets 1 s to exit |
| Master client thread | Launch lock | The running launch ends; the thread then sees the stop event |

No thread touches a socket of another thread, except `CopyLink::Disconnect`, which shuts the socket down, waits for
the ACK thread and only then closes it.

## 4. Handle Ownership

| Handle | Created by | Closed by |
|---|---|---|
| Queue process and its stop event | `ProcessLauncher::Launch` | `QueueRegistry`: when a dead process is replaced, in `Clear` and in the destructor. If `Register` fails, the caller. |
| Inheritable duplicates and the ready pipe | `Launch` | `Launch`, right after the child was started |
| `--ready-pipe` in the child | inherited | `ReportReadyPort` |
| `--stop-event`, `--parent-process` in the child | inherited, `SYNCHRONIZE` only | `RunQueueProc` (`ScopedHandle`) |
| Worker and client threads | `WorkerList::Start` | `WorkerList`, after joining |
| Accept event, I/O events of a connection | `TcpListener`, `TcpConnection` | The same object |
| Console stop event | `ConsoleStop::Install` | Windows at process exit: the handler must stay usable until the end |

The child inherits only the three handles on its command line. Windows additionally gives it its own console or
redirected standard handles.

## 5. Contract and Project Changes

| Item | Change |
|---|---|
| Contract Section 5.1 (new) | Command line with the two optional options, stop signals, shutdown order, 4 s and 3.5 s limits. |
| Contract Section 13.2 | A request that is not complete in time, or arrives during the shutdown, gets no reply. |
| Contract Section 13.6 (new) | Time limits; idle connections have none. `CopyMaster` must answer `PAIR_HELLO` within 8 s. |
| `Protocol.Tests.vcxproj` (+ `.filters`) | Added `ShutdownTests.cpp`, `TestChild.h/.cpp`. |

No approval box was changed.

## 6. Build

```bash
"/c/Program Files/Microsoft Visual Studio/18/MSBuild/Current/Bin/MSBuild.exe" Replication.sln -t:Rebuild -p:Configuration=Debug -p:Platform=x64 -m
```

The same command was run with `-p:Configuration=Release`. Full rebuild on 2026-12-21, x64 Debug and x64 Release:
**0 errors, 0 warnings** each.

## 7. Tests

Run on 2026-12-21, once per configuration, from `bin\x64\Debug` and `bin\x64\Release`, after checking that no Original
process was running:

| Test program | x64 Debug | x64 Release |
|---|---|---|
| `Protocol.Tests.exe` | **129 PASS, 0 FAIL** (167 s) | **129 PASS, 0 FAIL** (166 s) |
| `DataStructures.Tests.exe` | 33 PASS, 0 FAIL | 33 PASS, 0 FAIL |
| `Storage.Tests.exe` | 19 PASS, 0 FAIL | 19 PASS, 0 FAIL |

All six runs ended with exit code 0. 129 = 96 from Steps 1-5 + 31 new in Step 6 + 2 `CopyMaster` tests merged from
`development`. Afterwards no Original or Copy process was running and no `%TEMP%\ikp17-*` folder was left.

| Measured | Debug | Release |
|---|---|---|
| Shutdown without pending messages (master alone, 10 or 100 idle devices, silent Copy, unreachable Copy) | at most 16 ms | at most 16 ms |
| Shutdown with ACKs released 500 ms after the signal | 531 ms | 516 ms |
| Shutdown with ACKs that never come (2 s drain) | 2000 to 2015 ms | 2000 ms |
| Shutdown with a launch in progress | 1000 ms | 1015 ms |
| Shutdown with a queue process that ignores every signal | 4016 ms | 4000 ms |
| Queue process, 400 device cycles after a warm-up of 100 | 89 handles before and after; private bytes unchanged | same |
| Master, the same cycles | 72 handles before and after; private bytes unchanged | same |
| Queue process, 20 Copy reconnects after a warm-up of 5 | 95 handles before and after; private bytes +4 KB | same |

### 7.1 New Tests

| Test | What it checks |
|---|---|
| `TcpConnectionTimeoutEndsReceive`, `TcpConnectionCancelEndsBlockedReceiveAndSend` | Time limit and cancel event end a blocked receive and a blocked send. |
| `TcpConnectionLimitedConnect` | Address, host name, refused port, host that never answers, cancelled name query. |
| `TcpListenerTryAcceptReturnsBlockingSockets` | Three waiting connections, none lost; accepted sockets are blocking. |
| `SyncWorkerListJoinsMoreThan64Workers`, `SyncThreadRestartClosesOldHandle` | 150 workers joined and deleted, no handle left. |
| `PendingQueueStopProducersEndsOnlyTheWait` | Ends the wait on a full queue; a message that fits is still stored. |
| `QueueRegistryOwnsTheProcessHandles`, `QueueProcArgsOptionalStopHandles` | Handle counts for replace, failed `Register`, `Clear`; new options are optional and refused by the old call. |
| `ProcessLauncherCancelEndsTheWait` | A launch ends soon after the cancel event. |
| `ShutdownIdleMaster`, `ShutdownMasterWithSeveralQueuesAndDevices` | Also: port 5000 is free again at once; a silent client. |
| `ShutdownMasterDuringLaunch`, `ShutdownMasterTerminatesOnlyAStuckQueueProc` | Child that never reports (about 1 s); child that ignores the stop (4 s, then terminated). |
| `OriginalMasterDropsSilentClientButNotIdleDevice` | Silent client dropped after 5 s; the idle device and the idle Copy link still work. |
| `ShutdownQueueProcWithoutDevices`, `...WithTenIdleDevices`, `...WithHundredIdleDevices` | Also: N + 3 threads before the stop. |
| `ShutdownDuringTrafficThenRestartLosesNoLoggedMessage` | 10 sending devices; every logged message reaches the Copy after the restart, no damaged tail, IDs continue. |
| `ShutdownWithFullPendingQueue` | 1024 pending messages and three blocked workers; all 1024 are delivered after the restart. |
| `ShutdownWithDeviceThatDoesNotReadItsAnswer`, `ShutdownWhileDevicesWaitForTheCopysAnswer` | Worker blocked in a send; active and waiting `GET_MESSAGES`. |
| `ShutdownWhenCopyWasNeverAvailable` | Refused port, host that never answers, unknown host name. |
| `CopyMasterThatNeverAnswersIsAskedAgain` | `PAIR_HELLO` is repeated after 8.5 s; stop while waiting for the reply. |
| `ShutdownDuringIntegrityUpdateWithSilentCopy` | Stop while waiting for `RESPONSE`. |
| `ShutdownDeliversPendingMessagesWhenCopyAnswersInTime` | 200 messages are delivered during the drain, which then ends early. |
| `ShutdownWhileWaitingForAcksSignalledTwice` | Three signals; the drain takes its 2 s; the messages are resent after the restart. |
| `KilledMasterQueueProcStopsAndNewMasterServesTheQueue` | The queue process exits with code 0; a new master serves the queue while the old process is still stopping. |
| `ClientLibConnectGivesUpOnSilentMasterAndSilentQueueProc` | 12 s and 5 s limits. |
| `NoGrowthOverDeviceConnections`, `NoGrowthOverCopyReconnects` | Handles and private bytes after a warm-up. |

The process tests start `OriginalMaster.exe` in its own process group and send it Ctrl+Break. They check exit code 0 of
every process, the 5 s limit, that no process is left, and that the test process did not get the event. In a Debug
build exit code 0 also means that the CRT leak check found nothing.

### 7.2 Earlier Tests Changed

| Test | Change | Reason |
|---|---|---|
| `ProcessLauncherFailsWhenChildNeverReports` | The child is now `Protocol.Tests.exe` in a mode that stays alive and never reports; elapsed time is checked (at least 950 ms of 1000 ms). | PR #4 review: it passed through a broken pipe when port 5000 was busy. |
| `QueueRegistryRegisterFindUpdate`, `QueueRegistryRejectsInvalidInputAndOverflow`, `QueueNameRejectsReservedDeviceNames` | `Register` takes a `LaunchedProcess` with real handles; liveness check added. | New registry interface. |
| `ProcessLauncherStartsQueueProcAndGetsPort`, `ProcessLauncherRejectsBadInput` | New `Launch` signature; the child is stopped through the stop event and must return 0; failed launches must close all handles. | Same. |

Test helpers: the master starts in its own process group; shared helpers moved to `QueueProcTestHelpers`; `FakeCopy`
got `WaitForSessionEnd`; the test output is unbuffered. No other test was changed.

### 7.3 Checks with the Feature Disabled

Done on 2026-12-18; not repeated after the merge.

Each change was made in the source, built, run with the 18 process tests it can affect, and reverted.

| Change | Failing tests |
|---|---|
| Device connections ignore `devicesStop` | 10 |
| `StopProducers` not called | `ShutdownWithFullPendingQueue` |
| `relay.Stop` not called | `ShutdownWhileDevicesWaitForTheCopysAnswer` |
| `RelayRequest` not deleted | 3, including `NoGrowthOverDeviceConnections`; the others through exit code 3 |
| Finished workers not released | `NoGrowthOverDeviceConnections` |
| No drain | 4 |
| Master process not watched | `KilledMasterQueueProcStopsAndNewMasterServesTheQueue` |
| Pairing ignores the stop | `ShutdownWhenCopyWasNeverAvailable` |
| Launch not cancellable | `ShutdownMasterDuringLaunch` |
| Master without request time limit | `OriginalMasterDropsSilentClientButNotIdleDevice` |

### 7.4 Manual Checks

Done on 2026-12-18; not repeated after the merge.

| Check | Result |
|---|---|
| Master with queues `red1` and `red2`, then Ctrl+Break | All three processes exit code 0, no process left |
| The same in a console window that is closed (`WM_CLOSE`) | All three processes exit code 0 |
| `TryAccept` changed to always fail (temporary), one client connecting | One log line, 0.0 s CPU in 5 s, normal stop |

### 7.5 Defect Found by These Tests

`Protocol.Tests.exe` crashed in about 1 of 20 runs. Cause: after `GetAddrInfoExCancel` a Windows thread-pool thread can
still be finishing the name query although its event is set; if the last `WSACleanup` runs then, it uses freed memory.
A program with only these calls crashed as well. `Original-QueueProc` would have been exposed to it when it is stopped
during a name query. `TcpConnection` now keeps one extra Winsock reference until process exit once a query has been
cancelled; the same program then ran 24 times without a crash. IP addresses do not use a name query at all.

## 8. Leak Check Status

| Check | Status |
|---|---|
| CRT leak check at exit, both processes | No leak in any test run. The static objects allocate nothing on the CRT heap. |
| Handles and private bytes, tests | See Section 7 |
| Handles and private bytes, 2000 device cycles and 10 reconnects (workload of the UMDH script, run directly) | Queue process: 89 handles before and after, 1112 KB to 1248 KB. Master: 72 handles before and after, 952 KB to 972 KB. |
| The same for about 8000 cycles | Queue process private bytes went 1112, 1244, 1180, 1148 KB: no steady growth |
| UMDH | **Not measured yet.** UMDH is not installed on this machine. Member A runs `docs/leak-checks/run-umdh.ps1`; that script itself has only been syntax-checked. |

Much longer loads need a pause: with two connections per cycle the test side runs out of its 16384 local ports after
about 8000 cycles (error 10048).

## 9. Items for Member B to Review

| Item | Detail |
|---|---|
| `ReadyPipe` (shared) | The two options and the two extra parameters of `ParseQueueProcArgs` are optional. The old call and the old command line work unchanged. |
| Using them in `CopyMaster` / `Copy-QueueProc` | Optional; `ProcessLauncher`, `QueueRegistry`, `WorkerList` and `ConsoleStop` can serve as a model. |
| `PAIR_HELLO` time limit | `CopyMaster` must answer within 8 s, including the start of `Copy-QueueProc`. |
| Closed connection at any time | `Copy-QueueProc` must accept the next connection after `Original-QueueProc` has stopped, also in the middle of a `RESPONSE` transfer. |
| `Sync.h` and `Net` | New classes and methods only; existing ones behave as before. |

## 10. Assumptions and Interpretations

| Item | Interpretation |
|---|---|
| "Each worker finishes the message it has already read" with a full pending queue | There is no slot, and the `LocalLog` may hold at most 1024 pending messages, otherwise the next start could not take them back. The message is dropped and logged. |
| Launch in progress at shutdown | The child is asked to stop and gets 1 s; then it is terminated, because it never became ready. |
| New queue process while the old one is still stopping | It waits up to 3.5 s for the log file instead of failing. |
| CRT leak found at exit (Debug) | Exit code 3, so that tests and the master's log show it. |
| A queue process had to be terminated | The master logs an error and still returns 0: its own shutdown was complete. |

## 11. Known Limitations

| Item | Plan |
|---|---|
| **`DEVICE_DATA` that is still unread in a socket at shutdown is lost, although `ClientLib.SendMessage` returned `true`.** The protocol has no reply to `DEVICE_DATA`, so the device cannot know. In the traffic test the devices had sent 12000 messages and 214 to 385 were logged; all logged ones were delivered. | Needs a protocol change (a reply to `DEVICE_DATA`); possible improvement for the report. |
| With a full pending queue, one message per blocked device, already read, is lost in the same way | Same. |
| A device that connects and never sends `CONNECT` to the queue process keeps its worker until it disconnects or the process stops | Accepted: only the master's request has a time limit. |
| `ClientLib.GetMessages` and `SendMessage` have no time limit | Accepted. |
| Verified only against `FakeCopy` | Repeat with B's `CopyMaster` / `Copy-QueueProc`. |
| A slow launch still delays `CONNECT`s for other queues | Open since Step 2. |
| The accept pause was checked by hand only | `accept` cannot be made to fail from a test. |
| The x64 Release configuration of all projects uses `UseDebugLibraries = true` | Not changed here; must be settled before the Step 7 measurements. |

## 12. Next Step

Member A runs the UMDH check and adds its result to `docs/leak-checks/README.md`. Step 7 (10.1-14.1): stress tests.
