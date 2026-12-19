# Leak Checks - OriginalMaster and OriginalQueueProc

Memory and handle leaks of the Original side are checked in three ways:

| Check | Covers | How |
|---|---|---|
| CRT leak check at process exit (Debug) | `new` / `malloc` blocks that were never released | Runs at every exit of a Debug build; a leak is listed on stderr and gives exit code 3 |
| Process counters | Growth of handles, private bytes and threads while running | Tests `NoGrowthOverDeviceConnections`, `NoGrowthOverCopyReconnects`; `run-umdh.ps1` records them too |
| UMDH | Heap growth with call stacks, including allocations made by Windows libraries | `run-umdh.ps1`, run by hand |

## UMDH Results

| Process | Result |
|---|---|
| `OriginalMaster.exe` | **not measured yet** |
| `OriginalQueueProc.exe` | **not measured yet** |

After a run, replace these lines with the totals from the last line of each `*-diff.txt`, the date, the build
configuration and the Git commit.

## Running the UMDH Check

1. UMDH and gflags belong to "Debugging Tools for Windows". If
   `C:\Program Files (x86)\Windows Kits\10\Debuggers\x64\umdh.exe` does not exist, add that feature with the
   Windows SDK installer (Settings > Apps > Windows Software Development Kit > Modify).
2. Build the solution: x64 Debug.
3. Close every `OriginalMaster.exe` and free ports 5000 and 6000.
4. Open PowerShell with "Run as administrator" (gflags writes to `HKLM`) and run, from the repository root:

   ```powershell
   powershell -ExecutionPolicy Bypass -File docs\leak-checks\run-umdh.ps1
   ```

   Use `-DebuggersDir <folder>` if the tools are installed elsewhere. `-CountersOnly` skips gflags and UMDH and
   needs neither the tools nor elevation.
5. The script prints the result folder, `docs\leak-checks\results\<time>`.
6. Check that the gflags setting is gone: `gflags /i OriginalMaster.exe` and `gflags /i OriginalQueueProc.exe`
   must not list `ust`. If the script was killed, remove it by hand:
   `gflags /i OriginalMaster.exe -ust` and `gflags /i OriginalQueueProc.exe -ust`.

## What the Script Does

| Step | Action |
|---|---|
| 1 | `gflags /i <exe> +ust` for both executables: Windows then stores a call stack for every heap block |
| 2 | Starts the workload: the real `OriginalMaster.exe`, one `OriginalQueueProc.exe`, and the fake Copy side of the tests |
| 3 | Warm-up: 200 device cycles and 10 Copy reconnects, then both processes are idle |
| 4 | First snapshot of both processes (`umdh -p:<pid>`), and counters |
| 5 | Load: 2000 device cycles and 10 Copy reconnects, then idle again |
| 6 | Second snapshot, and counters |
| 7 | `umdh -d` compares the snapshots of each process |
| 8 | Ctrl+Break; both processes must stop with exit code 0 |
| 9 | `gflags /i <exe> -ust`, also after an error |

One device cycle is: `CONNECT` to the master, connect to the queue process, handshake, one `DEVICE_DATA`, one
`GET_MESSAGES` with the complete answer, disconnect. The processes stay alive and idle until a snapshot has been
taken, so no block of a running request is counted.

## Reading the Result

Each entry in `*-diff.txt` starts with `+ <bytes> (<new> - <old>) <count> allocs`, followed by the call stack; the
last line is the total increase.

- A leak in our code grows with the load: about 2000 new blocks (one per device cycle) or 10 (one per reconnect),
  with functions of the process in the stack.
- A few blocks that do not depend on the number of cycles, with only `ntdll`, `mswsock`, `ws2_32` or `ucrtbase` in
  the stack, are caches of Windows (heap, thread pool, Winsock). Note them in the results; do not hide them.

| File in the result folder | Content |
|---|---|
| `counters.txt` | Handles, private bytes and threads of both processes at both snapshots, and the exit code of the workload |
| `<process>-1-warm.txt`, `<process>-2-load.txt` | UMDH snapshots |
| `<process>-diff.txt` | UMDH comparison |
| `workload.txt` | Output of the workload and of both processes |
