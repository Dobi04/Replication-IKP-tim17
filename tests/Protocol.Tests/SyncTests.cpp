#include "../TestFramework.h"
#include "Common/Sync.h"

#include <stdint.h>

struct CounterState
{
    CriticalSection section;
    uint32_t value;
};

static DWORD WINAPI IncrementCounter(LPVOID parameter)
{
    CounterState* state = static_cast<CounterState*>(parameter);
    for (uint32_t i = 0; i < 100000; ++i)
    {
        ScopedLock<CriticalSection> lock(state->section);
        ++state->value;
    }
    return 0;
}

TEST(SyncTwoThreadsIncrementCounter)
{
    CounterState state;
    state.value = 0;

    Thread first;
    Thread second;
    ASSERT_TRUE(first.Start(IncrementCounter, &state));
    ASSERT_TRUE(second.Start(IncrementCounter, &state));
    ASSERT_EQ(first.Join(), 0);
    ASSERT_EQ(second.Join(), 0);
    ASSERT_EQ(state.value, 200000);
    return true;
}

struct EventState
{
    Event* event;
    bool timedOut;
};

static DWORD WINAPI WaitAndSignal(LPVOID parameter)
{
    EventState* state = static_cast<EventState*>(parameter);
    state->timedOut = (state->event->Wait(10) == WAIT_TIMEOUT);
    return state->timedOut ? 0 : 1;
}

TEST(SyncEventTimeoutAndSignal)
{
    Event event(false, false);
    EventState state;
    state.event = &event;
    state.timedOut = false;

    Thread waiter;
    ASSERT_TRUE(waiter.Start(WaitAndSignal, &state));
    ASSERT_EQ(waiter.Join(), 0);
    ASSERT_TRUE(state.timedOut);

    ASSERT_EQ(event.Wait(10), WAIT_TIMEOUT);
    ASSERT_TRUE(event.Set());
    ASSERT_EQ(event.Wait(100), WAIT_OBJECT_0);
    return true;
}

static DWORD WINAPI JoinResult(LPVOID)
{
    Sleep(20);
    return 42;
}

TEST(SyncThreadJoinWaitsForCompletion)
{
    Thread thread;
    ASSERT_TRUE(thread.Start(JoinResult, NULL));
    ASSERT_EQ(thread.Join(), 42);
    ASSERT_TRUE(!thread.IsRunning());
    return true;
}

/** @brief Worker that waits for an event and then counts itself. */
class WaitingWorker : public JoinableWorker
{
public:
    WaitingWorker(Event* go, volatile LONG* runs, volatile LONG* deleted) : go_(go), runs_(runs), deleted_(deleted) {}
    ~WaitingWorker() override { InterlockedIncrement(deleted_); }

protected:
    void Run() override
    {
        (void)go_->Wait(INFINITE);
        InterlockedIncrement(runs_);
    }

private:
    Event* go_;
    volatile LONG* runs_;
    volatile LONG* deleted_;
};

TEST(SyncWorkerListJoinsMoreThan64Workers)
{
    DWORD handlesBefore = 0;
    ASSERT_TRUE(GetProcessHandleCount(GetCurrentProcess(), &handlesBefore) != FALSE);
    volatile LONG runs = 0;
    volatile LONG deleted = 0;
    {
        Event goFirst(true, false);
        Event goAll(true, false);
        WorkerList list;
        // Worker 70 finishes first, so releasing it removes an entry from the middle of the list.
        for (int i = 0; i < 150; ++i)
        {
            ASSERT_TRUE(list.Start(new WaitingWorker(i == 70 ? &goFirst : &goAll, &runs, &deleted)));
        }
        ASSERT_EQ(list.Count(), 150u);
        list.ReleaseFinished();   // nothing has finished: nothing is released, and the call does not wait
        ASSERT_EQ(list.Count(), 150u);

        ASSERT_TRUE(goFirst.Set());
        ASSERT_EQ(WaitForSingleObject(list.FinishedEvent(), 5000), (DWORD)WAIT_OBJECT_0);
        list.ReleaseFinished();
        ASSERT_EQ(list.Count(), 149u);
        ASSERT_EQ(deleted, 1);

        ASSERT_TRUE(goAll.Set());
        list.JoinAll();
        ASSERT_EQ(list.Count(), 0u);
        ASSERT_EQ(runs, 150);
        ASSERT_EQ(deleted, 150);
    }
    DWORD handlesAfter = 0;
    ASSERT_TRUE(GetProcessHandleCount(GetCurrentProcess(), &handlesAfter) != FALSE);
    ASSERT_EQ(handlesAfter, handlesBefore);   // every thread handle was closed
    return true;
}

TEST(SyncThreadRestartClosesOldHandle)
{
    Thread thread;
    ASSERT_TRUE(thread.Start(JoinResult, NULL));
    ASSERT_EQ(thread.Join(), 42);
    DWORD before = 0;
    ASSERT_TRUE(GetProcessHandleCount(GetCurrentProcess(), &before) != FALSE);
    for (int i = 0; i < 10; ++i)
    {
        ASSERT_TRUE(thread.Start(JoinResult, NULL));
        ASSERT_EQ(thread.Join(), 42);
    }
    DWORD after = 0;
    ASSERT_TRUE(GetProcessHandleCount(GetCurrentProcess(), &after) != FALSE);
    ASSERT_EQ(after, before);
    return true;
}
