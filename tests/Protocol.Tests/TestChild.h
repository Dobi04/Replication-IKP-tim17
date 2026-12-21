#pragma once

// Protocol.Tests.exe doubles as a misbehaving queue process. ProcessLauncher (or an OriginalMaster.exe next to a
// copy named OriginalQueueProc.exe) starts it with the normal queue process arguments; the queue name selects
// what it does. It always ends when its parent process ends, so nothing is left behind.

/** @brief Queue name: never report a port; ignore the stop event and console events. */
#define TEST_CHILD_NEVER_READY "child-never-ready"
/** @brief Queue name: report a port, then ignore the stop event and console events. */
#define TEST_CHILD_IGNORES_STOP "child-ignores-stop"

/** @brief Argument that starts the workload for the UMDH leak check: --leak-workload <folder>. */
#define TEST_ARG_LEAK_WORKLOAD "--leak-workload"

/**
 * @brief Workload for docs/leak-checks/run-umdh.ps1: real master and queue process, fake Copy. Both processes are
 * idle, and stay alive, while snapshots are taken. Signal files in folder: the workload creates "warm" (with
 * the two process IDs) after the warm-up and "done" after the load; it waits for "go" and "stop".
 * @return 0 if everything worked and both processes stopped gracefully.
 */
int RunLeakWorkload(const char* folder);

/** @brief Run as such a child (called by main if there are arguments). @return the process exit code. */
int RunTestChild(int argc, char* argv[]);
