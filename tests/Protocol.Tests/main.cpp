#include "../TestFramework.h"
#include "QueueProcTestHelpers.h"
#include "TestChild.h"

#include <stdio.h>
#include <string.h>

int main(int argc, char* argv[])
{
    if (argc == 3 && strcmp(argv[1], TEST_ARG_LEAK_WORKLOAD) == 0)
    {
        return RunLeakWorkload(argv[2]);
    }
    if (argc > 1)
    {
        return RunTestChild(argc, argv);   // started by a test as a misbehaving queue process
    }

    (void)setvbuf(stdout, NULL, _IONBF, 0);   // keep the output of earlier tests if a test crashes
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
