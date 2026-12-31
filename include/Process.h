#ifndef PROCESS_H
#define PROCESS_H

#include <stdbool.h>
#include <stdint.h>
#include <sys/types.h>

typedef enum
{
    PROCESS_IDLE,
    PROCESS_RUNNING,
    PROCESS_SUCCEEDED,
    PROCESS_FAILED
} ProcessState_t;

/* A program that runs next to the client. Initialize it with zeros. */
typedef struct
{
    ProcessState_t state;
    pid_t          id;
    int64_t        deadline;
} Process_t;

/*
 * Starts a program without a shell. The arguments end with NULL, the first one is the name of the
 * program. The program is killed after the timeout.
 */
bool Process_Start(Process_t *process, const char *const arguments[], int32_t timeout);

/* Never waits. The result stays until the next start. */
ProcessState_t Process_Poll(Process_t *process);
void Process_Kill(Process_t *process);

#endif /* PROCESS_H */
