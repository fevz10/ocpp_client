#ifndef FIRMWARE_H
#define FIRMWARE_H

#include <stdbool.h>
#include <stdint.h>

/*
 * Firmware update (OCPP 1.6, chapter 5.19): waits for the retrieve date, downloads the file, waits
 * for the end of a running transaction, lets the station script install it and resets the station.
 */
typedef struct
{
    const char *location;
    int64_t     retrieveDate;       /* UTC */
    int32_t     retries;
    int32_t     retryInterval;      /* s */
} FirmwareRequest_t;

void Firmware_Initialize(void);
void Firmware_Destroy(void);
void Firmware_Process(void);

/* An installation is running and must not be disturbed. */
bool Firmware_IsInstalling(void);
/* Replaces an earlier request. Survives a restart until the installation begins. */
void Firmware_Request(const FirmwareRequest_t *request);

/* TriggerMessage: the current status, or Idle. */
void Firmware_TriggerStatus(void);

#endif /* FIRMWARE_H */
