#ifndef HMI_H
#define HMI_H

#include <stdbool.h>

#define HMI_REMOTE_START    "RemoteStart"
#define HMI_REMOTE_STOP     "RemoteStop"
#define HMI_CARD_REFUSED    "CardRefused"

/* Passes a command to wallboxHMI. Returns false at once when the HMI is not listening. */
bool Hmi_Send(const char *command);

/*
 * Writes the status of the connector and the state of the connection to a file. The HMI reads it
 * and trusts it only while it is new, so this has to be called all the time.
 */
void Hmi_PublishStatus(const char *status, bool isOnline);

#endif /* HMI_H */
