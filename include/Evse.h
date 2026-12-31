#ifndef EVSE_H
#define EVSE_H

#include <stdbool.h>
#include <stdint.h>

/* Values reported by the charge controller in CAN message 0x600. */
#define EVSE_STATE_REMOTE_BUSY      1U
#define EVSE_STATE_PREPARING_FIRST  6U
#define EVSE_STATE_CHARGING         14U

#define EVSE_PLUG_DISCONNECTED      1U
#define EVSE_PLUG_CONNECTED         2U
#define EVSE_PLUG_READY             3U

#define EVSE_TAG_SIZE               21U     /* Card id as hexadecimal digits */

typedef struct
{
    bool    isValid;            /* The charge controller has reported its status */
    uint8_t chargeState;
    uint8_t plugState;
    uint8_t sessionResult;
    uint8_t stateOfCharge;      /* % */
    double  voltage;            /* V */
    double  current;            /* A */
    double  power;              /* W */
    double  energy;             /* kWh */
} EvseData_t;

/* The data is written by the CAN thread and read by the others, always as a whole copy. */
void Evse_GetData(EvseData_t *data);
void Evse_SetData(const EvseData_t *data);

/* The card reader. TakeTag() returns true once for every presented card. */
void Evse_PresentTag(const char *tag);
bool Evse_TakeTag(char tag[EVSE_TAG_SIZE]);

bool Evse_IsPlugged(const EvseData_t *data);
bool Evse_IsPreparing(const EvseData_t *data);

const char *Evse_GetErrorCode(uint8_t sessionResult);
const char *Evse_GetErrorDetail(uint8_t sessionResult);
const char *Evse_GetStopReason(uint8_t sessionResult);     /* Can be NULL */

#endif /* EVSE_H */
