#ifndef DIAGNOSTICS_H
#define DIAGNOSTICS_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "Config.h"

/* Writes the latest log lines to a file and uploads it (OCPP 1.6, chapter 5.9). */
typedef struct
{
    const char *location;           /* Address of a directory */
    int64_t     startTime;          /* UTC */
    int64_t     stopTime;
    int32_t     retries;
    int32_t     retryInterval;      /* s */
} DiagnosticsRequest_t;

void Diagnostics_Initialize(const Config_t *config);
void Diagnostics_Destroy(void);
void Diagnostics_Process(void);

/* Replaces an earlier request. Returns the name of the file, or NULL when it cannot be written. */
const char *Diagnostics_Request(const DiagnosticsRequest_t *request);

/* TriggerMessage: the current status, or Idle. */
void Diagnostics_TriggerStatus(void);

#endif /* DIAGNOSTICS_H */
