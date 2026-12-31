#ifndef SETTINGS_H
#define SETTINGS_H

#include <stdbool.h>
#include <stdint.h>

#include "Config.h"
#include "cJSON.h"

/*
 * The standard configuration keys of OCPP 1.6, chapter 9. The server reads them with
 * GetConfiguration and changes them with ChangeConfiguration. Changes survive a restart.
 */
typedef enum
{
    SETTING_ALLOW_OFFLINE_TX_FOR_UNKNOWN_ID,
    SETTING_AUTHORIZATION_CACHE_ENABLED,
    SETTING_AUTHORIZE_REMOTE_TX_REQUESTS,
    SETTING_CHARGE_PROFILE_MAX_STACK_LEVEL,
    SETTING_CHARGING_SCHEDULE_ALLOWED_CHARGING_RATE_UNIT,
    SETTING_CHARGING_SCHEDULE_MAX_PERIODS,
    SETTING_CLOCK_ALIGNED_DATA_INTERVAL,
    SETTING_CONNECTION_TIME_OUT,
    SETTING_CONNECTOR_PHASE_ROTATION,
    SETTING_GET_CONFIGURATION_MAX_KEYS,
    SETTING_HEARTBEAT_INTERVAL,
    SETTING_LOCAL_AUTH_LIST_ENABLED,
    SETTING_LOCAL_AUTH_LIST_MAX_LENGTH,
    SETTING_LOCAL_AUTHORIZE_OFFLINE,
    SETTING_LOCAL_PRE_AUTHORIZE,
    SETTING_MAX_CHARGING_PROFILES_INSTALLED,
    SETTING_MESSAGE_TIMEOUT,
    SETTING_METER_VALUES_ALIGNED_DATA,
    SETTING_METER_VALUES_SAMPLED_DATA,
    SETTING_METER_VALUE_SAMPLE_INTERVAL,
    SETTING_NUMBER_OF_CONNECTORS,
    SETTING_RESERVE_CONNECTOR_ZERO_SUPPORTED,
    SETTING_RESET_RETRIES,
    SETTING_SEND_LOCAL_LIST_MAX_LENGTH,
    SETTING_STOP_TRANSACTION_MAX_METER_VALUES,
    SETTING_STOP_TRANSACTION_ON_EV_SIDE_DISCONNECT,
    SETTING_STOP_TRANSACTION_ON_INVALID_ID,
    SETTING_STOP_TXN_ALIGNED_DATA,
    SETTING_STOP_TXN_SAMPLED_DATA,
    SETTING_SUPPORTED_FEATURE_PROFILES,
    SETTING_SUPPORTED_FILE_TRANSFER_PROTOCOLS,
    SETTING_TRANSACTION_MESSAGE_ATTEMPTS,
    SETTING_TRANSACTION_MESSAGE_RETRY_INTERVAL,
    SETTING_UNLOCK_CONNECTOR_ON_EV_SIDE_DISCONNECT,
    SETTING_WEB_SOCKET_PING_INTERVAL,
    SETTING_COUNT
} Setting_t;

void Settings_Initialize(const Config_t *config);

bool Settings_GetBool(Setting_t setting);
int32_t Settings_GetInteger(Setting_t setting);
const char *Settings_GetText(Setting_t setting);

/* 40 hexadecimal digits, or an empty text when no key is used. */
const char *Settings_GetAuthorizationKey(void);

/* The server sends the heartbeat interval with every accepted BootNotification. */
void Settings_SetHeartbeatInterval(int32_t seconds);

/* Return the status of ChangeConfiguration.conf and the payload of GetConfiguration.conf. */
const char *Settings_Change(const char *key, const char *value);
void Settings_Report(const cJSON *keys, cJSON *response);

#endif /* SETTINGS_H */
