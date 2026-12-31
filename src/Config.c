#include "Config.h"

#include <stddef.h>
#include <stdio.h>
#include <string.h>

#include "Log.h"
#include "cJSON.h"

#define CONFIG_FILE_SIZE        4096U
#define CONFIG_MAX_PORT         65535
#define CONFIG_DEFAULT_ID_TAG   "38"
#define CONFIG_MAX_POWER        1000000
#define CONFIG_DEFAULT_PHASES   3

static bool Config_ReadFile(const char *fileName, char *buffer, size_t size);
static bool Config_CopyString(const cJSON *json, const char *key, char *target, size_t size);
static bool Config_CopyOptionalString(const cJSON *json, const char *key, const char *fallback,
                                      char *target, size_t size);
static bool Config_CopyPort(const cJSON *json, uint16_t *port);
static bool Config_CopyPower(const cJSON *json, Config_t *config);
static bool Config_CopyPath(const cJSON *json, Config_t *config);
static bool Config_Parse(const cJSON *json, Config_t *config);

bool Config_Load(const char *fileName, Config_t *config)
{
    bool isLoaded = false;
    char buffer[CONFIG_FILE_SIZE];

    (void)memset(config, 0, sizeof(*config));

    if (Config_ReadFile(fileName, buffer, sizeof(buffer)))
    {
        cJSON *json = cJSON_Parse(buffer);

        if (json == NULL)
        {
            LOG_ERROR("[CONFIG] %s is not valid JSON", fileName);
        }
        else
        {
            isLoaded = Config_Parse(json, config);
            cJSON_Delete(json);
        }
    }

    return isLoaded;
}

bool Config_CanLimitPower(const Config_t *config)
{
    return (config->maxPower > 0) && (config->stationScript[0] != '\0');
}

static bool Config_ReadFile(const char *fileName, char *buffer, size_t size)
{
    bool isRead = false;
    FILE *file = fopen(fileName, "r");

    if (file == NULL)
    {
        LOG_ERROR("[CONFIG] Cannot open %s", fileName);
    }
    else
    {
        const size_t length = fread(buffer, 1U, size - 1U, file);

        buffer[length] = '\0';
        isRead = (ferror(file) == 0) && (length < (size - 1U));
        (void)fclose(file);

        if (!isRead)
        {
            LOG_ERROR("[CONFIG] Cannot read %s, or it is too large", fileName);
        }
    }

    return isRead;
}

static bool Config_Parse(const cJSON *json, Config_t *config)
{
    bool isValid = Config_CopyString(json, "OCPP_Server_Host", config->host, sizeof(config->host));

    isValid = Config_CopyPort(json, &config->port) && isValid;
    isValid = Config_CopyPath(json, config) && isValid;
    isValid = Config_CopyString(json, "ChargePointVendor", config->vendor, sizeof(config->vendor)) && isValid;
    isValid = Config_CopyString(json, "ChargePointModel", config->model, sizeof(config->model)) && isValid;
    isValid = Config_CopyOptionalString(json, "DefaultIdTag", CONFIG_DEFAULT_ID_TAG,
                                        config->idTag, sizeof(config->idTag)) && isValid;
    isValid = Config_CopyOptionalString(json, "CA_File", "",
                                        config->caFile, sizeof(config->caFile)) && isValid;
    isValid = Config_CopyOptionalString(json, "Serial_Number", "",
                                        config->serialNumber, sizeof(config->serialNumber)) && isValid;
    isValid = Config_CopyOptionalString(json, "Firmware_Version", "",
                                        config->firmwareVersion, sizeof(config->firmwareVersion)) && isValid;
    isValid = Config_CopyOptionalString(json, "AuthorizationKey", "",
                                        config->authorizationKey, sizeof(config->authorizationKey)) && isValid;
    isValid = Config_CopyOptionalString(json, "Station_Script", "",
                                        config->stationScript, sizeof(config->stationScript)) && isValid;
    isValid = Config_CopyPower(json, config) && isValid;
    config->useCardId = (cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(json, "Use_Card_Id")) != 0);
    config->useTls = (cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(json, "Use_TLS")) != 0);

    return isValid;
}

static bool Config_CopyString(const cJSON *json, const char *key, char *target, size_t size)
{
    bool isCopied = false;
    const cJSON *item = cJSON_GetObjectItemCaseSensitive(json, key);

    if ((cJSON_IsString(item) != 0) && (item->valuestring != NULL))
    {
        const int32_t length = snprintf(target, size, "%s", item->valuestring);

        isCopied = (length > 0) && ((size_t)length < size);
    }

    if (!isCopied)
    {
        LOG_ERROR("[CONFIG] %s is missing, empty or too long", key);
    }

    return isCopied;
}

static bool Config_CopyOptionalString(const cJSON *json, const char *key, const char *fallback,
                                      char *target, size_t size)
{
    bool isCopied = true;

    if (cJSON_GetObjectItemCaseSensitive(json, key) == NULL)
    {
        (void)snprintf(target, size, "%s", fallback);
    }
    else
    {
        isCopied = Config_CopyString(json, key, target, size);
    }

    return isCopied;
}

static bool Config_CopyPort(const cJSON *json, uint16_t *port)
{
    bool isValid = false;
    const cJSON *item = cJSON_GetObjectItemCaseSensitive(json, "OCPP_Server_Port");

    if ((cJSON_IsNumber(item) != 0) && (item->valueint > 0) && (item->valueint <= CONFIG_MAX_PORT))
    {
        *port = (uint16_t)item->valueint;
        isValid = true;
    }
    else
    {
        LOG_ERROR("[CONFIG] OCPP_Server_Port must be between 1 and %d", CONFIG_MAX_PORT);
    }

    return isValid;
}

static bool Config_CopyPower(const cJSON *json, Config_t *config)
{
    bool isValid = true;
    const cJSON *power = cJSON_GetObjectItemCaseSensitive(json, "Max_Power_W");
    const cJSON *phases = cJSON_GetObjectItemCaseSensitive(json, "Phases");

    config->phaseCount = CONFIG_DEFAULT_PHASES;

    if (power != NULL)
    {
        isValid = (cJSON_IsNumber(power) != 0) && (power->valueint > 0) && (power->valueint <= CONFIG_MAX_POWER);
        config->maxPower = isValid ? power->valueint : 0;
    }
    if (phases != NULL)
    {
        const bool isCountValid = (cJSON_IsNumber(phases) != 0) &&
                                  ((phases->valueint == 1) || (phases->valueint == CONFIG_DEFAULT_PHASES));

        config->phaseCount = isCountValid ? phases->valueint : CONFIG_DEFAULT_PHASES;
        isValid = isValid && isCountValid;
    }

    if (!isValid)
    {
        LOG_ERROR("[CONFIG] Max_Power_W must be between 1 and %d, Phases must be 1 or 3", CONFIG_MAX_POWER);
    }

    return isValid;
}

static bool Config_CopyPath(const cJSON *json, Config_t *config)
{
    bool isCopied = Config_CopyString(json, "OCPP_Server_Path", config->path, sizeof(config->path));

    isCopied = Config_CopyString(json, "CP_ID", config->chargePointId, sizeof(config->chargePointId)) && isCopied;

    if (isCopied)
    {
        const size_t used = strlen(config->path);
        const size_t size = sizeof(config->path) - used;
        const int32_t length = snprintf(&config->path[used], size, "%s", config->chargePointId);

        isCopied = (length > 0) && ((size_t)length < size);

        if (!isCopied)
        {
            LOG_ERROR("[CONFIG] OCPP_Server_Path and CP_ID are too long together");
        }
    }

    return isCopied;
}
