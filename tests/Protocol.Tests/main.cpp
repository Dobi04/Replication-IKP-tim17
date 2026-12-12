#include "../TestFramework.h"
#include "QueueProcTestHelpers.h"

#include <stdio.h>

int main()
{
    int failed = 0;
    {
        // Every queue process started by a test without its own TestDataDir (e.g. by the Step 2
        // OriginalMaster tests) writes its LocalLog here instead of next to the executable.
        TestDataDir session;
        if (!session.IsReady())
        {
            printf("cannot prepare the session test data folder\n");
            return 1;
        }
        failed = RunAllTests();
    }   // the session folder is deleted here

    uint32_t leftovers = LeftoverDataDirCount();
    if (leftovers != 0)
    {
        printf("%u test data folder(s) could not be deleted\n", (unsigned int)leftovers);
        ++failed;
    }
    return failed;
}
