# Copilot Instructions — IKP Project 17 (Replication: Original and Kopija)

This file is saved as `.github/copilot-instructions.md` and applies to **ALL** tasks in this repository.
Read it in full before making any changes. If anything conflicts with the prompt for a specific task, stop and ask — do not guess.

## 1. Project Context

* Two-person team: **A** (owner of this work, the user interacting with you) and **B**.
* System: message replication from the **Original** node to the **Kopija** node.
* Device/client uses `ClientLib` (`Connect`, `SendMessage`, `GetMessages`).
* `OriginalMaster` (TCP 5000) discovers/starts `Original-QueueProc` (one OS process per queue).
* `KopijaMaster` (TCP 6000) discovers/starts `Kopija-QueueProc`.
* There is a direct TCP connection between `Original-QueueProc` and `Kopija-QueueProc` (`DATA`, `ACK`, `GET_MESSAGES`/`RESPONSE`). Master processes do **NOT** route measurements.


* **Key rule:** `Original` removes a message from the queue only after receiving `ACK`; `Kopija` sends `ACK` only after durable write and `FlushFileBuffers`.
* **Reference documents** (in `docs/`; if missing, ask the user — do not invent them):
* `Projekat_17_Dizajn_v3` (approved design)
* `IKP_Projekat_Plan_Rada_Tim_17` (work plan and task split)
* `PROTOCOL_CONTRACT.md` (contract document, created in Step 0)



## 2. Technical Constraints (Mandatory)

* **Language & platform:** C/C++ on Windows, Visual Studio (x64), WinSock2.
* **STL is FORBIDDEN:** No `std::vector`, `std::map`, `std::queue`, `std::string` as a data structure for the assignment, `std::unordered_map`, `std::list`, etc.
* **Data structures** (`DynamicArray`, `LinkedList`, `Queue`, `RingBuffer`, `HashMap`, `StringHashMap`) are implemented from scratch.
* **Threads and synchronization** strictly via Win32 API (`CreateThread`, `CRITICAL_SECTION`/`SRWLOCK`, `CreateEvent`, `WaitForSingleObject`, etc.). Forbidden: `std::thread`, `std::mutex`, `std::condition_variable`, `std::atomic` as a replacement for synchronization.
* Everyone uses the shared wrapper `Sync.h` from the `Common` project.
* **Network protocol:** frame = version (1 B) + type (1 B) + body length (4 B) = 6 B header, big-endian; max body size 1 MiB.
* **Constants:** `OriginalMaster` 5000, `KopijaMaster` 6000, version 1, send window 64, batch write up to 64, integrity batch up to 500 records.
* `QueueProc` processes listen on port `0`; `Master` reads the assigned port via an argument or pipe and does not return the port until the process is ready.
* **No "smart" shortcuts:** Do not change the design v3 architecture without explicit user approval.

## 3. Ownership Split

Each file has one primary owner. The user is **Member A**.

| Member A (work with the user) | Member B (DO NOT TOUCH without explicit instruction) |
| --- | --- |
| `Common` (including `Sync.h`), `Net`, `OriginalMaster`, `OriginalQueueProc`, `ClientLib`, `Protocol.Tests`, TCP framing and ACK window tests | `DataStructures`, `Storage` (`AppendOnlyLog`, `LogIndex`), `KopijaMaster`, `KopijaQueueProc`, `DeviceSimulator`, data structure and storage tests |

**Rules:**

* Modify `.vcxproj` files only for Member A's projects. Do not modify `.sln` unless explicitly requested by the task.
* Shared items (protocol, public signatures, log format, `MessageTypes.h`) may only be changed with an explicit note in the PR that B must review them.
* If a task requires modifying one of B's files, stop, explain why, and ask the user.

## 4. Git Workflow (MANDATORY — most important section)

### 4.1 Branch Structure

Default branch is `main`.

```text
main                      ← always buildable, stable; updated only at milestones
 └─ development           ← integration branch; all PRs target here
     ├─ a/korak-0-priprema        ← Member A branch for Step 0
     ├─ a/korak-1-...             (created only when that step begins)
     └─ b/korak-...               (Member B branches, do not touch)

```

* Currently only `main`, `development`, and `a/korak-0-priprema` exist. Do not create branches for future steps in advance. A new branch is created only when the user says a new task is starting.
* Naming: `a/korak-<number>-<short-description-kebab-case>`, e.g., `a/korak-1-common-net`, `a/korak-2-original-master`.
* For Member B: prefix `b/`. Fixes within a step: `a/korak-<number>-fix-<description>`.

### 4.2 Single-Task Workflow

1. Before starting: `git fetch --all --prune`, then `git checkout development && git pull`.
2. A new branch always branches off the latest `development` (except for Step 0, which is already created).
3. Work in small, logical commits (see 4.3). Push frequently: `git push -u origin <branch>`.
4. Before opening a PR: `git fetch && git merge origin/development` (or rebase, if the user prefers) and verify that the `x64 Debug` build compiles.
5. Open a Pull Request targeting `development` (not `main`). Include in the description: what was done, what was tested, which files owned by the other member were touched (ideally none), and what B needs to review.
6. Another person performs the merge after review. You do not merge your own PR or force-push to `main`/`development`.
7. `development` → `main` happens only at milestones (`M0`–`M5`), via PR, with user confirmation.

### 4.3 Commit Messages

Format: `<type>(<scope>): <short description in imperative mood>`
Types: `feat`, `fix`, `docs`, `test`, `refactor`, `chore`, `build`.
Examples: `feat(common): add Sync.h critical section and event wrappers`, `fix(clientlib): align Connect signature between .h and .cpp`, `docs(contract): add frame and message body definitions`.

* One commit = one logical change. Do not bundle unrelated changes.
* Commit and push new files immediately (avoids `.vcxproj` conflicts).
* Never commit: `Debug/`, `Release/`, `x64/`, `.vs/`, `*.sdf`, `*.VC.db`, `*.user`, binary files, and log files. Check/update `.gitignore`.

### 4.4 Prohibitions

* No `git push --force` to `main` and `development`.
* No direct commits to `main` and `development`.
* No `git reset --hard`, branch deletion, or history rewriting without explicit user permission.
* No merging others' branches into yours without reason.

## 5. Code Style

* **Code and comment language:** Identifiers in English; short comments in Serbian or English (consistent within a file).
* Every public function has a short comment: what it does, who owns the memory (allocates/frees), and what it returns on error.
* **Return values:** Explicit error codes; do not ignore return values of WinSock/Win32 calls.
* **Memory:** For every `malloc`/`new`, it must be clear where it is freed. No silent leaks.
* Header guard or `#pragma once`, consistent with existing files.
* Start with the simplest working solution (walking skeleton); optimize later according to the plan.

## 6. Testing

* Fake/stub tests (`ASSERT_TRUE(true)`) are forbidden. Every new component gets real tests.
* Before submitting any change: verify the `x64 Debug` build of the entire solution. If you cannot run the build, state that clearly and list what was not verified.
* Do not claim that "everything works" if it has not been built and tested.

## 7. How to Work with the User

* Work step by step. Propose a short plan first, then implement.
* When something in the documents is unclear or contradictory, ask — do not guess.
* At the end of each task, provide: list of modified files, build/test results, list of open questions, and a suggested PR text.
* Do not do work that belongs to later steps in the plan, even if it seems obvious.

## 8. Step Plan (Reference)

| Step | Focus |
| --- | --- |
| 0 | Preparation and contract freeze (build, Git workflow, `Sync.h`, signature fixes, contract document) |
| 1 | Core libraries (A: `Common`/`Net`; B: data structures/`Storage`) |
| 2 | Master processes and pairing |
| 3 | Walking skeleton: `DATA` → `ACK` |
| 4 | Reliability and performance (window 64, retry, `LocalLog`, batch write) |
| 5 | Integrity update and `GetMessages` |
| 6 | Graceful shutdown and leaks |
| 7 | Stress tests and measurements |
| 8 | Documentation |
| 9 | Finalization and defense |

**Milestones:** `M0` (build + frozen contract), `M1` (`Connect` to pair), `M2` (`DATA`→`ACK`, 100 messages), `M3` (10×1000 with disconnect/restart), `M4` (integrity update), `M5` (shutdown, UMDH, stress).