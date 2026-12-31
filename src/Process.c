#include "Process.h"

#include <signal.h>
#include <spawn.h>
#include <stddef.h>
#include <string.h>
#include <sys/wait.h>

#include "Clock.h"
#include "Log.h"

extern char **environ;

bool Process_Start(Process_t *process, const char *const arguments[], int32_t timeout)
{
    posix_spawnattr_t attributes;
    sigset_t defaults;
    int32_t result;

    Process_Kill(process);

    /* The client ignores SIGPIPE, the program should not. */
    (void)sigemptyset(&defaults);
    (void)sigaddset(&defaults, SIGPIPE);
    (void)posix_spawnattr_init(&attributes);
    (void)posix_spawnattr_setsigdefault(&attributes, &defaults);
    /* A group of its own, so that Process_Kill() also reaches what the program started. */
    (void)posix_spawnattr_setpgroup(&attributes, 0);
    (void)posix_spawnattr_setflags(&attributes, (short)(POSIX_SPAWN_SETSIGDEF | POSIX_SPAWN_SETPGROUP));

    /* POSIX declares the arguments without const, but does not change them. */
    result = posix_spawnp(&process->id, arguments[0], NULL, &attributes, (char *const *)arguments, environ);
    (void)posix_spawnattr_destroy(&attributes);

    if (result == 0)
    {
        process->state = PROCESS_RUNNING;
        process->deadline = Clock_GetSeconds() + timeout;
    }
    else
    {
        process->state = PROCESS_FAILED;
        LOG_ERROR("[PROCESS] Cannot start %s: %s", arguments[0], strerror(result));
    }

    return result == 0;
}

ProcessState_t Process_Poll(Process_t *process)
{
    if (process->state == PROCESS_RUNNING)
    {
        int32_t status = 0;
        const pid_t result = waitpid(process->id, &status, WNOHANG);

        if (result == process->id)
        {
            const bool isOk = WIFEXITED(status) && (WEXITSTATUS(status) == 0);

            process->state = isOk ? PROCESS_SUCCEEDED : PROCESS_FAILED;
        }
        else if ((result < 0) || (Clock_GetSeconds() >= process->deadline))
        {
            LOG_ERROR("[PROCESS] Stopped a program that did not finish in time");
            Process_Kill(process);
            process->state = PROCESS_FAILED;
        }
        else
        {
            /* Still running. */
        }
    }

    return process->state;
}

void Process_Kill(Process_t *process)
{
    if (process->state == PROCESS_RUNNING)
    {
        (void)kill(-process->id, SIGKILL);
        (void)waitpid(process->id, NULL, 0);
    }
    process->state = PROCESS_IDLE;
}
