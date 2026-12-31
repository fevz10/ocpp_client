#ifndef CONNECTOR_H
#define CONNECTOR_H

#include <stdbool.h>

/*
 * Whether the connector may be used. The station has one connector, so connector 0 (the whole
 * station) and connector 1 share this state. It survives a restart.
 */
void Connector_Initialize(void);

/* Returns the status of ChangeAvailability.conf. */
const char *Connector_ChangeAvailability(bool isOperative);
bool Connector_IsAvailable(void);

/* Carries out a scheduled change. Called while no transaction is running. */
void Connector_Process(void);

#endif /* CONNECTOR_H */
