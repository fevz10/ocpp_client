#ifndef CONFIG_H
#define CONFIG_H

#include <stdbool.h>
#include <stdint.h>

#define CONFIG_HOST_SIZE    256U
#define CONFIG_PATH_SIZE    1024U
#define CONFIG_NAME_SIZE    64U
#define CONFIG_ID_TAG_SIZE  21U     /* OCPP 1.6 idToken: 20 characters */
#define CONFIG_KEY_SIZE     41U     /* 20 bytes as hexadecimal digits */

typedef struct
{
    char     host[CONFIG_HOST_SIZE];
    uint16_t port;
    char     path[CONFIG_PATH_SIZE];        /* Server path followed by the charge point id */
    char     chargePointId[CONFIG_NAME_SIZE];
    char     vendor[CONFIG_NAME_SIZE];
    char     model[CONFIG_NAME_SIZE];
    char     idTag[CONFIG_ID_TAG_SIZE];     /* Used when a session is started locally */
    bool     useTls;
    char     caFile[CONFIG_PATH_SIZE];      /* Empty: use the system certificates */
    bool     useCardId;                     /* Use the id of the RFID card instead of idTag */
    char     serialNumber[CONFIG_NAME_SIZE];        /* Optional */
    char     firmwareVersion[CONFIG_NAME_SIZE];     /* Optional */
    char     authorizationKey[CONFIG_KEY_SIZE];     /* Optional, for HTTP Basic authentication */
    char     stationScript[CONFIG_PATH_SIZE];       /* Optional, controls the hardware */
    int32_t  maxPower;                      /* W. 0: the script cannot limit the power */
    int32_t  phaseCount;                    /* 1 or 3 */
} Config_t;

/* Reads and checks the configuration. Returns false when a required value is missing or invalid. */
bool Config_Load(const char *fileName, Config_t *config);

/* The station script can limit the power, as smart charging needs it. */
bool Config_CanLimitPower(const Config_t *config);

#endif /* CONFIG_H */
