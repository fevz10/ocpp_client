#ifndef HMI_H
#define HMI_H

#include <stdbool.h>

#define HMI_REMOTE_START    "RemoteStart"
#define HMI_REMOTE_STOP     "RemoteStop"

/* Passes a command to wallboxHMI. Returns false at once when the HMI is not listening. */
bool Hmi_Send(const char *command);

#endif /* HMI_H */
