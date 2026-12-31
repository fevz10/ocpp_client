#include "Settings.h"

#include <errno.h>
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "Json.h"
#include "Log.h"
#include "Payload.h"
#include "Storage.h"

#define SETTINGS_FILE           "settings.json"
#define SETTINGS_VALUE_SIZE     128U
#define SETTINGS_KEY_NAME       "AuthorizationKey"
#define SETTINGS_MAX_SECONDS    604800

typedef enum
{
    SETTING_TYPE_BOOL,
    SETTING_TYPE_INTEGER,
    SETTING_TYPE_MEASURANDS,
    SETTING_TYPE_PHASE_ROTATION,
    SETTING_TYPE_TEXT
} SettingType_t;

typedef struct
{
    const char   *key;
    const char   *value;            /* Until the server changes it */
    SettingType_t type;
    bool          isReadOnly;
    int32_t       minimum;          /* Integers only */
    int32_t       maximum;
    bool          needsReboot;
} SettingInfo_t;

#define SETTING_BOOL(name, value)               { (name), (value), SETTING_TYPE_BOOL, false, 0, 0, false }
#define SETTING_INTEGER(name, value, low, high) { (name), (value), SETTING_TYPE_INTEGER, false, (low), (high), false }
#define SETTING_MEASURANDS(name, value)         { (name), (value), SETTING_TYPE_MEASURANDS, false, 0, 0, false }
#define SETTING_READ_ONLY(name, value)          { (name), (value), SETTING_TYPE_TEXT, true, 0, 0, false }

static const SettingInfo_t settings[SETTING_COUNT] =
{
    [SETTING_ALLOW_OFFLINE_TX_FOR_UNKNOWN_ID] = SETTING_BOOL("AllowOfflineTxForUnknownId", "false"),
    [SETTING_AUTHORIZATION_CACHE_ENABLED] = SETTING_BOOL("AuthorizationCacheEnabled", "true"),
    [SETTING_AUTHORIZE_REMOTE_TX_REQUESTS] = SETTING_BOOL("AuthorizeRemoteTxRequests", "false"),
    [SETTING_CHARGE_PROFILE_MAX_STACK_LEVEL] = SETTING_READ_ONLY("ChargeProfileMaxStackLevel", "10"),
    [SETTING_CHARGING_SCHEDULE_ALLOWED_CHARGING_RATE_UNIT] =
        SETTING_READ_ONLY("ChargingScheduleAllowedChargingRateUnit", "Current,Power"),
    [SETTING_CHARGING_SCHEDULE_MAX_PERIODS] = SETTING_READ_ONLY("ChargingScheduleMaxPeriods", "24"),
    [SETTING_CLOCK_ALIGNED_DATA_INTERVAL] = SETTING_INTEGER("ClockAlignedDataInterval", "0", 0, 86400),
    [SETTING_CONNECTION_TIME_OUT] = SETTING_INTEGER("ConnectionTimeOut", "120", 1, 3600),
    [SETTING_CONNECTOR_PHASE_ROTATION] =
        { "ConnectorPhaseRotation", "0.Unknown,1.Unknown", SETTING_TYPE_PHASE_ROTATION, false, 0, 0, false },
    [SETTING_GET_CONFIGURATION_MAX_KEYS] = SETTING_READ_ONLY("GetConfigurationMaxKeys", "100"),
    [SETTING_HEARTBEAT_INTERVAL] = SETTING_INTEGER("HeartbeatInterval", "120", 1, SETTINGS_MAX_SECONDS),
    [SETTING_LOCAL_AUTH_LIST_ENABLED] = SETTING_BOOL("LocalAuthListEnabled", "true"),
    [SETTING_LOCAL_AUTH_LIST_MAX_LENGTH] = SETTING_READ_ONLY("LocalAuthListMaxLength", "1000"),
    [SETTING_LOCAL_AUTHORIZE_OFFLINE] = SETTING_BOOL("LocalAuthorizeOffline", "true"),
    [SETTING_LOCAL_PRE_AUTHORIZE] = SETTING_BOOL("LocalPreAuthorize", "false"),
    [SETTING_MAX_CHARGING_PROFILES_INSTALLED] = SETTING_READ_ONLY("MaxChargingProfilesInstalled", "20"),
    [SETTING_MESSAGE_TIMEOUT] = SETTING_INTEGER("MessageTimeout", "30", 1, 600),
    [SETTING_METER_VALUES_ALIGNED_DATA] =
        SETTING_MEASURANDS("MeterValuesAlignedData", "Energy.Active.Import.Register"),
    [SETTING_METER_VALUES_SAMPLED_DATA] =
        SETTING_MEASURANDS("MeterValuesSampledData",
                           "Voltage,Current.Import,Power.Active.Import,Energy.Active.Import.Register,SoC"),
    [SETTING_METER_VALUE_SAMPLE_INTERVAL] = SETTING_INTEGER("MeterValueSampleInterval", "60", 0, 86400),
    [SETTING_NUMBER_OF_CONNECTORS] = SETTING_READ_ONLY("NumberOfConnectors", "1"),
    [SETTING_RESERVE_CONNECTOR_ZERO_SUPPORTED] = SETTING_READ_ONLY("ReserveConnectorZeroSupported", "false"),
    [SETTING_RESET_RETRIES] = SETTING_INTEGER("ResetRetries", "1", 0, 10),
    [SETTING_SEND_LOCAL_LIST_MAX_LENGTH] = SETTING_READ_ONLY("SendLocalListMaxLength", "300"),
    [SETTING_STOP_TRANSACTION_MAX_METER_VALUES] = SETTING_READ_ONLY("StopTransactionMaxMeterValues", "100"),
    [SETTING_STOP_TRANSACTION_ON_EV_SIDE_DISCONNECT] =
        SETTING_READ_ONLY("StopTransactionOnEVSideDisconnect", "true"),
    [SETTING_STOP_TRANSACTION_ON_INVALID_ID] = SETTING_BOOL("StopTransactionOnInvalidId", "true"),
    [SETTING_STOP_TXN_ALIGNED_DATA] = SETTING_MEASURANDS("StopTxnAlignedData", ""),
    [SETTING_STOP_TXN_SAMPLED_DATA] = SETTING_MEASURANDS("StopTxnSampledData", ""),
    [SETTING_SUPPORTED_FEATURE_PROFILES] =
        SETTING_READ_ONLY("SupportedFeatureProfiles", "Core,FirmwareManagement,LocalAuthListManagement,RemoteTrigger,Reservation"),
    [SETTING_SUPPORTED_FILE_TRANSFER_PROTOCOLS] =
        SETTING_READ_ONLY("SupportedFileTransferProtocols", "FTP,FTPS,HTTP,HTTPS"),
    [SETTING_TRANSACTION_MESSAGE_ATTEMPTS] = SETTING_INTEGER("TransactionMessageAttempts", "10", 1, 100),
    [SETTING_TRANSACTION_MESSAGE_RETRY_INTERVAL] =
        SETTING_INTEGER("TransactionMessageRetryInterval", "10", 1, 3600),
    [SETTING_UNLOCK_CONNECTOR_ON_EV_SIDE_DISCONNECT] =
        SETTING_READ_ONLY("UnlockConnectorOnEVSideDisconnect", "false"),
    [SETTING_WEB_SOCKET_PING_INTERVAL] =
        { "WebSocketPingInterval", "0", SETTING_TYPE_INTEGER, false, 0, 3600, true }
};

static char values[SETTING_COUNT][SETTINGS_VALUE_SIZE];
static char authorizationKey[CONFIG_KEY_SIZE];

static size_t Settings_Find(const char *key);
static bool Settings_IsValid(const SettingInfo_t *info, const char *value);
static bool Settings_IsInteger(const char *value, int32_t minimum, int32_t maximum);
static bool Settings_ReadInteger(const char *text, int32_t *value);
static bool Settings_IsList(const char *value, bool (*isItem)(const char *item));
static bool Settings_IsPhaseRotation(const char *item);
static bool Settings_IsKey(const char *value);
static void Settings_Save(void);
static void Settings_AddKey(cJSON *list, size_t index);

void Settings_Initialize(const Config_t *config)
{
    cJSON *file = Storage_Load(SETTINGS_FILE);
    const char *key = Json_GetString(file, SETTINGS_KEY_NAME);

    for (size_t i = 0U; i < (size_t)SETTING_COUNT; i++)
    {
        const char *stored = settings[i].isReadOnly ? NULL : Json_GetString(file, settings[i].key);
        const bool isUsable = (stored != NULL) && Settings_IsValid(&settings[i], stored);

        (void)snprintf(values[i], sizeof(values[i]), "%s", isUsable ? stored : settings[i].value);
    }

    if (Config_CanLimitPower(config))
    {
        (void)snprintf(values[SETTING_SUPPORTED_FEATURE_PROFILES], SETTINGS_VALUE_SIZE, "%s,SmartCharging",
                       settings[SETTING_SUPPORTED_FEATURE_PROFILES].value);
    }

    /* A key set by the server replaces the one the station was delivered with. */
    if ((key == NULL) || (!Settings_IsKey(key)))
    {
        key = config->authorizationKey;
    }
    if (Settings_IsKey(key))
    {
        (void)snprintf(authorizationKey, sizeof(authorizationKey), "%s", key);
    }
    else if (key[0] != '\0')
    {
        LOG_ERROR("[SETTINGS] Ignored %s, it must have 40 hexadecimal digits", SETTINGS_KEY_NAME);
    }
    else
    {
        /* The server needs no authentication. */
    }

    cJSON_Delete(file);
}

bool Settings_GetBool(Setting_t setting)
{
    return Json_IsSameText(values[setting], "true");
}

int32_t Settings_GetInteger(Setting_t setting)
{
    int32_t value = 0;

    /* Only valid integers are stored. */
    (void)Settings_ReadInteger(values[setting], &value);

    return value;
}

const char *Settings_GetText(Setting_t setting)
{
    return values[setting];
}

const char *Settings_GetAuthorizationKey(void)
{
    return authorizationKey;
}

void Settings_SetHeartbeatInterval(int32_t seconds)
{
    (void)snprintf(values[SETTING_HEARTBEAT_INTERVAL], SETTINGS_VALUE_SIZE, "%d", seconds);
}

const char *Settings_Change(const char *key, const char *value)
{
    const char *status = "Rejected";
    const size_t index = Settings_Find(key);

    if (Json_IsSameText(key, SETTINGS_KEY_NAME))
    {
        if (Settings_IsKey(value))
        {
            (void)snprintf(authorizationKey, sizeof(authorizationKey), "%s", value);
            Settings_Save();
            status = "Accepted";
        }
    }
    else if (index >= (size_t)SETTING_COUNT)
    {
        status = "NotSupported";
    }
    else if ((!settings[index].isReadOnly) && Settings_IsValid(&settings[index], value))
    {
        (void)snprintf(values[index], sizeof(values[index]), "%s", value);
        Settings_Save();
        status = settings[index].needsReboot ? "RebootRequired" : "Accepted";
    }
    else
    {
        /* Read-only, or the value is not allowed. */
    }

    return status;
}

void Settings_Report(const cJSON *keys, cJSON *response)
{
    const int32_t count = cJSON_GetArraySize(keys);
    cJSON *known = cJSON_AddArrayToObject(response, "configurationKey");

    if (count == 0)
    {
        for (size_t i = 0U; i < (size_t)SETTING_COUNT; i++)
        {
            Settings_AddKey(known, i);
        }
    }
    else
    {
        cJSON *unknown = cJSON_AddArrayToObject(response, "unknownKey");

        for (int32_t i = 0; i < count; i++)
        {
            const cJSON *key = cJSON_GetArrayItem(keys, i);

            if (cJSON_IsString(key) != 0)
            {
                const size_t index = Settings_Find(key->valuestring);

                if (index < (size_t)SETTING_COUNT)
                {
                    Settings_AddKey(known, index);
                }
                else
                {
                    cJSON_AddItemToArray(unknown, cJSON_CreateString(key->valuestring));
                }
            }
        }
    }
}

/* Returns SETTING_COUNT when the key is unknown. */
static size_t Settings_Find(const char *key)
{
    size_t index = 0U;

    while ((index < (size_t)SETTING_COUNT) && (!Json_IsSameText(settings[index].key, key)))
    {
        index++;
    }

    return index;
}

static bool Settings_IsValid(const SettingInfo_t *info, const char *value)
{
    bool isValid = strlen(value) < SETTINGS_VALUE_SIZE;

    switch (info->type)
    {
        case SETTING_TYPE_BOOL:
            isValid = isValid && (Json_IsSameText(value, "true") || Json_IsSameText(value, "false"));
            break;
        case SETTING_TYPE_INTEGER:
            isValid = isValid && Settings_IsInteger(value, info->minimum, info->maximum);
            break;
        case SETTING_TYPE_MEASURANDS:
            isValid = isValid && Settings_IsList(value, Payload_IsMeasurand);
            break;
        case SETTING_TYPE_PHASE_ROTATION:
            isValid = isValid && Settings_IsList(value, Settings_IsPhaseRotation);
            break;
        case SETTING_TYPE_TEXT:
        default:
            /* Every text is allowed. */
            break;
    }

    return isValid;
}

static bool Settings_IsInteger(const char *value, int32_t minimum, int32_t maximum)
{
    int32_t number = 0;

    return Settings_ReadInteger(value, &number) && (number >= minimum) && (number <= maximum);
}

static bool Settings_ReadInteger(const char *text, int32_t *value)
{
    char *end = NULL;
    long number;
    bool isValid;

    errno = 0;
    number = strtol(text, &end, 10);
    isValid = (errno == 0) && (text[0] >= '0') && (text[0] <= '9') && (*end == '\0') &&
              (number <= (long)INT32_MAX);

    if (isValid)
    {
        *value = (int32_t)number;
    }

    return isValid;
}

/* A comma separated list. An empty list is allowed. */
static bool Settings_IsList(const char *value, bool (*isItem)(const char *item))
{
    bool isValid = true;
    char copy[SETTINGS_VALUE_SIZE];
    char *next = copy;

    (void)snprintf(copy, sizeof(copy), "%s", value);

    while (isValid && (next != NULL) && (copy[0] != '\0'))
    {
        const char *item = &next[strspn(next, " ")];
        char *comma = strchr(next, ',');

        if (comma != NULL)
        {
            *comma = '\0';
            comma = &comma[1];
        }
        isValid = isItem(item);
        next = comma;
    }

    return isValid;
}

/* For example "1.RST" */
static bool Settings_IsPhaseRotation(const char *item)
{
    static const char *const rotations[] =
    {
        "NotApplicable", "Unknown", "RST", "RTS", "SRT", "STR", "TRS", "TSR"
    };
    bool isValid = false;

    if (((item[0] == '0') || (item[0] == '1')) && (item[1] == '.'))
    {
        for (size_t i = 0U; i < (sizeof(rotations) / sizeof(rotations[0])); i++)
        {
            isValid = isValid || (strcmp(&item[2], rotations[i]) == 0);
        }
    }

    return isValid;
}

static bool Settings_IsKey(const char *value)
{
    return (strlen(value) == (CONFIG_KEY_SIZE - 1U)) &&
           (strspn(value, "0123456789abcdefABCDEF") == (CONFIG_KEY_SIZE - 1U));
}

static void Settings_Save(void)
{
    cJSON *file = cJSON_CreateObject();

    for (size_t i = 0U; i < (size_t)SETTING_COUNT; i++)
    {
        if (!settings[i].isReadOnly)
        {
            (void)cJSON_AddStringToObject(file, settings[i].key, values[i]);
        }
    }
    if (authorizationKey[0] != '\0')
    {
        (void)cJSON_AddStringToObject(file, SETTINGS_KEY_NAME, authorizationKey);
    }

    (void)Storage_Save(SETTINGS_FILE, file);
    cJSON_Delete(file);
}

static void Settings_AddKey(cJSON *list, size_t index)
{
    cJSON *item = cJSON_CreateObject();

    (void)cJSON_AddStringToObject(item, "key", settings[index].key);
    (void)cJSON_AddBoolToObject(item, "readonly", settings[index].isReadOnly ? 1 : 0);
    (void)cJSON_AddStringToObject(item, "value", values[index]);
    cJSON_AddItemToArray(list, item);
}
