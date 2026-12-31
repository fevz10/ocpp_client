#ifndef CONNECTOR_H
#define CONNECTOR_H

#include <stdbool.h>
#include <stdint.h>

#include "Config.h"

/*
 * Whether the connector may be used, and by whom. The station has one connector, so connector 0
 * (the whole station) and connector 1 are available together. The state survives a restart.
 */
typedef struct
{
    int32_t id;
    int64_t expiryDate;
    char    idTag[CONFIG_ID_TAG_SIZE];
    char    parentIdTag[CONFIG_ID_TAG_SIZE];    /* Empty: only the idTag may charge */
} Reservation_t;

void Connector_Initialize(void);

/* Returns the status of ChangeAvailability.conf. */
const char *Connector_ChangeAvailability(bool isOperative);
bool Connector_IsAvailable(void);
/* Takes the connector out of service for a while, for example for a firmware update. */
void Connector_SetBlocked(bool isWanted);

/* Returns the status of ReserveNow.conf. */
const char *Connector_Reserve(const Reservation_t *newReservation);
bool Connector_CancelReservation(int32_t id);
bool Connector_IsReserved(void);

/* True when nothing is reserved, or when it is reserved for this tag. The parent can be empty. */
bool Connector_IsAllowed(const char *idTag, const char *parentIdTag);
/* The reservation accepts a parent, so the parent of a tag has to be found out. */
bool Connector_IsParentNeeded(void);
/* Ends the reservation. Returns its id, or PAYLOAD_NO_RESERVATION. */
int32_t Connector_UseReservation(void);

/* Carries out a scheduled change and ends an expired reservation. Called while no transaction is running. */
void Connector_Process(void);

#endif /* CONNECTOR_H */
