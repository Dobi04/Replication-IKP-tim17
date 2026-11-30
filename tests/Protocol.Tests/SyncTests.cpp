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
