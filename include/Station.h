#ifndef STATION_H
#define STATION_H

#include <stdbool.h>

#include "Config.h"
#include "Process.h"

/*
 * Actions on the hardware of the station. How to unlock a connector or reboot differs between
 * stations, so the client runs the script named by Station_Script in the configuration:
 *
 *   <script> unlock    unlock the connector
 *   <script> reset     restart the whole station
 *   <script> limit <watts> <amperes>   limit the power, 0 pauses the charging
 *   <script> install <file>    check and install the firmware, without a restart
 *
 * The exit code 0 means success. Actions that need the script are refused without it.
 */
void Station_Initialize(const Config_t *config);
void Station_Destroy(void);
void Station_Process(void);

/* Stops a running transaction first. Returns false when the station cannot do it. */
bool Station_RequestReset(bool isHard);
/* The answer to the server follows when the script has finished. */
bool Station_RequestUnlock(const char *callId);

/* Runs the script with "install". The caller polls the process. */
bool Station_CanInstall(void);
bool Station_StartInstallation(Process_t *process, const char *path);

/* Runs the script with "limit". The caller polls the process. The current is meant for each phase. */
bool Station_StartLimit(Process_t *process, int32_t watts, int32_t amperes);

/* The client has to be started again. */
bool Station_IsRestartWanted(void);

#endif /* STATION_H */
