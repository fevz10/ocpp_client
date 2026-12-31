#ifndef CONFIG_H
#define CONFIG_H

#include <stdbool.h>
#include <stdint.h>

#define CONFIG_HOST_SIZE    256U
#define CONFIG_PATH_SIZE    1024U
#define CONFIG_NAME_SIZE    64U
#define CONFIG_ID_TAG_SIZE  21U     /* OCPP 1.6 idToken: 20 characters */

typedef struct
{
    char     host[CONFIG_HOST_SIZE];
    uint16_t port;
    char     path[CONFIG_PATH_SIZE];        /* Server path followed by the charge point id */
    char     vendor[CONFIG_NAME_SIZE];
    char     model[CONFIG_NAME_SIZE];
    char     idTag[CONFIG_ID_TAG_SIZE];     /* Used when a session is started locally */
    bool     useTls;
    char     caFile[CONFIG_PATH_SIZE];      /* Empty: use the system certificates */
} Config_t;

/* Reads and checks the configuration. Returns false when a required value is missing or invalid. */
bool Config_Load(const char *fileName, Config_t *config);

#endif /* CONFIG_H */
