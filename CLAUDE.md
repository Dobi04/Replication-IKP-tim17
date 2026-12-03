# CLAUDE.md — IKP Project 17 (Replication: Original and Copy)

The shared rules for AI assistants live in `.github/copilot-instructions.md` and apply to Claude Code in full.
They are imported here so there is a single source of truth:

@.github/copilot-instructions.md

This file only adds what Claude Code needs on top of that: where the reference material is, the parts of the
work plan that are not in the Copilot file, and how to build and verify from the command line.
If this file and the Copilot file ever disagree, the Copilot file wins — point out the conflict to the user.

## 1. Reference material

| Document | Location | Notes |
| --- | --- | --- |
| Assignment spec (Project 17 + general IKP rules) | `docs/pdf/projekat-17-specifikacija.pdf` | Serbian |
| Approved design v3 | `docs/pdf/Projekat_17_Dizajn_v3.pdf` | Serbian; approved by the TA — do not change the architecture |
| Work plan and task split | not in the repo (`IKP_Projekat_Plan_Rada_Tim_17.pdf`) | Key points summarized in section 2 below |
| Protocol contract | `docs/PROTOCOL_CONTRACT.md` | Source of truth for frames, bodies, message types |
| Step 0 status | `docs/status/STEP0_STATUS.md` | Projects, dependencies, known issues |
| Report chapters | `docs/01-Introduction.md` … `docs/06-Potential-Improvements.md` | Mandatory chapters of the final documentation |

Read `docs/PROTOCOL_CONTRACT.md` before touching `Common`, `Net`, `ClientLib` or any QueueProc code.

## 2. Work plan essentials (not covered by the Copilot file)

**Guiding rule:** first build the simplest complete path for one message (DATA → durable write → ACK),
only then add the send window, batch write, recovery and optimizations.

**Schedule** (dates are 2026/27):

| Step | Period | A (user) | B |
| --- | --- | --- | --- |
| 0 | 24.11–26.11 | Contract freeze, `Sync.h`, ClientLib signatures, `PendingQueue` stores full `DataBody` | together |
| 1 | 27.11–7.12 | `Common`/`Net` (ByteOrder, Protocol, SocketInit, TcpConnection, TcpListener, FrameIO) + tests | DataStructures, Storage |
| 2 | 8.12–12.12 | `OriginalMaster` (QueueRegistry, ProcessLauncher, CONNECT/CONNECT_REPLY), `ClientLib.Connect` | CopyMaster |
| 3 | 13.12–19.12 | Basic `OriginalQueueProc` (Accept, DeviceWorker, PendingQueue, Sender, Ack threads), `SendMessage` — one message at a time, no window | CopyQueueProc + DeviceSimulator |
| 4 | 20.12–28.12 | Window of 64, retry/reconnect, `LocalLog` | batch write, LogIndex rebuild |
| 5 | 29.12–6.1 | IntegrityUpdate + `ClientLib.GetMessages`, BUSY during update | IntegrityResponder |
| 6 | 8.1–9.1 | Graceful shutdown + UMDH (Original side) | Copy side |
| 7 | 10.1–14.1 | Stress tests: throughput for 1/10/100 devices (A leads) | integrity update ~10,000 records, batch vs per-message flush (B leads) |
| 8 | from step 4 | Docs: Introduction, Design, Conclusion, protocol/Original/ClientLib/ACK flow | Data Structures, Test Results, Potential Improvements |
| 9 | 15.1–defense | Code freeze, Clean, archive, two-machine rehearsal | together |

**Milestones**
- M0: solution builds; contract, signatures, ownership, log format frozen.
- M1: `Connect("red1")` reaches a TCP connection to the queue process and its pair (two folders or two machines).
- M2: one device, 100 messages, all ACKed and durably stored.
- M3: 10 devices × 1,000 messages with forced disconnect and restart, no loss and no duplicates in the log.
- M4: 10,000 stored messages come back in 20 packets of ≤500, last one marked; new intake starts only after sync.
- M5: clean shutdown, UMDH/perf-counter reports and stress results saved in `docs/`.

**Rules from the plan that are easy to forget**
- Next `messageId` = `max(maxId_copy, maxId_local) + 1`; starts at 1 when both are empty. Assigned under a lock.
- Copy sends ACK only after append + `FlushFileBuffers`. A duplicate is not written again and gets an ACK only if the
  earlier record is already durable. If append/flush fails, no ACK.
- Original removes a message from `PendingQueue` only on the matching ACK; pending holds the full `DataBody`.
- The log is the source of truth; `LogIndex` is rebuilt from it and must tolerate a truncated last record.
- Integrity update: Original opens the device port only after the last RESPONSE packet is processed; devices that
  connect earlier get BUSY and retry CONNECT after a pause. No unbounded memory buffer on either side.
- With 100 devices, `OriginalQueueProc` must have exactly 103 threads (100 workers + accept, sender, ACK).
- Masters never route DATA/ACK/GET_MESSAGES/RESPONSE. Two concurrent `Connect`s for one queue must not start two processes.
- Stress runs: never mix Debug and Release, repeat each scenario, record machine config and build version, keep raw results in `docs/`.
- Do not do work from a later step early; if B falls behind, slack comes out of steps 5 and 7, never 3 and 4.

## 3. Building and testing from Claude Code

Visual Studio 18 is installed. Build the whole solution (x64 Debug) from Git Bash:

```bash
"/c/Program Files/Microsoft Visual Studio/18/MSBuild/Current/Bin/MSBuild.exe" Replication.sln -p:Configuration=Debug -p:Platform=x64 -m -v:minimal
```

- Test projects (`tests/Protocol.Tests`, `DataStructures.Tests`, `Storage.Tests`, `StressTests`) build to console executables;
  run them from the build output and report the actual pass/fail output.
- If the build or a test was not run, say so explicitly — never report "builds" or "passes" from reading code.
- Networking tests use loopback; if Windows Firewall blocks a port, report it instead of changing firewall settings.

## 4. Claude Code specifics

- The user is Member A. Before editing, check the file's owner (Copilot file, section 3); for B's files, stop and ask.
- Do not create, switch, merge or push branches, and do not open PRs, unless the user asks in this conversation.
  When asked, follow the Copilot file's Git workflow exactly (PRs target `development`).
- Commit messages: the Copilot file's format, plus the attribution trailer Claude Code adds.
- Chat with the user in Serbian; everything written to the repo is in English.
- End each task with: changed files, build/test results, open questions, and a suggested PR text.
