#include "Calls.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "Auth.h"
#include "Charging.h"
#include "Clock.h"
#include "Config.h"
#include "Connector.h"
#include "Diagnostics.h"
#include "Firmware.h"
#include "Json.h"
#include "Log.h"
#include "Ocpp.h"
#include "Profile.h"
#include "Session.h"
#include "Settings.h"
#include "Station.h"
#include "Transfer.h"

#define CALLS_MAX_FIELDS        9U
#define CALLS_CONNECTOR_COUNT   1
#define CALLS_ID_TAG_LENGTH     (CONFIG_ID_TAG_SIZE - 1U)

/* Error codes of OCPP-J 1.6, table 7. The first name is spelled as in the specification. */
#define CALLS_MISSING_FIELD     "OccurenceConstraintViolation"
#define CALLS_WRONG_TYPE        "TypeConstraintViolation"
#define CALLS_WRONG_VALUE       "PropertyConstraintViolation"
#define CALLS_WRONG_FORMAT      "FormationViolation"
#define CALLS_NOT_IMPLEMENTED   "NotImplemented"
#define CALLS_NOT_SUPPORTED     "NotSupported"
#define CALLS_GENERIC_ERROR     "GenericError"

typedef enum
{
    FIELD_INTEGER,
    FIELD_NUMBER,
    FIELD_STRING,
    FIELD_TIME,
    FIELD_ARRAY,
    FIELD_OBJECT
} FieldType_t;

typedef struct
{
    const char *name;           /* NULL: no more fields */
    FieldType_t type;
    bool        isRequired;
    size_t      maxLength;      /* Strings only. 0: no limit */
} Field_t;

typedef struct
{
    const char *action;
    CallResult_t (*handle)(const char *id, const cJSON *request, cJSON *result, const char **errorCode);
    Field_t     fields[CALLS_MAX_FIELDS];
} Call_t;

static const char *Calls_CheckFields(const Field_t *fields, const cJSON *request);
static const char *Calls_CheckField(const Field_t *field, const cJSON *item);
static void Calls_SetStatus(cJSON *result, const char *status);
static void Calls_SetAccepted(cJSON *result, bool isAccepted);
static int32_t Calls_GetOptional(const cJSON *request, const char *key, int32_t fallback);

static CallResult_t Calls_ChangeAvailability(const char *id, const cJSON *request, cJSON *result,
                                             const char **errorCode);
static CallResult_t Calls_ChangeConfiguration(const char *id, const cJSON *request, cJSON *result,
                                              const char **errorCode);
static CallResult_t Calls_ClearCache(const char *id, const cJSON *request, cJSON *result,
                                     const char **errorCode);
static CallResult_t Calls_DataTransfer(const char *id, const cJSON *request, cJSON *result,
                                       const char **errorCode);
static CallResult_t Calls_GetConfiguration(const char *id, const cJSON *request, cJSON *result,
                                           const char **errorCode);
static CallResult_t Calls_RemoteStart(const char *id, const cJSON *request, cJSON *result,
                                      const char **errorCode);
static CallResult_t Calls_RemoteStop(const char *id, const cJSON *request, cJSON *result,
                                     const char **errorCode);
static CallResult_t Calls_Reset(const char *id, const cJSON *request, cJSON *result,
                                const char **errorCode);
static CallResult_t Calls_UnlockConnector(const char *id, const cJSON *request, cJSON *result,
                                          const char **errorCode);
static CallResult_t Calls_GetLocalListVersion(const char *id, const cJSON *request, cJSON *result,
                                              const char **errorCode);
static CallResult_t Calls_SendLocalList(const char *id, const cJSON *request, cJSON *result,
                                        const char **errorCode);
static CallResult_t Calls_CancelReservation(const char *id, const cJSON *request, cJSON *result,
                                            const char **errorCode);
static CallResult_t Calls_ReserveNow(const char *id, const cJSON *request, cJSON *result,
                                     const char **errorCode);
static CallResult_t Calls_GetDiagnostics(const char *id, const cJSON *request, cJSON *result,
                                         const char **errorCode);
static CallResult_t Calls_UpdateFirmware(const char *id, const cJSON *request, cJSON *result,
                                         const char **errorCode);
static CallResult_t Calls_TriggerMessage(const char *id, const cJSON *request, cJSON *result,
                                         const char **errorCode);
static CallResult_t Calls_ClearChargingProfile(const char *id, const cJSON *request, cJSON *result,
                                               const char **errorCode);
static CallResult_t Calls_GetCompositeSchedule(const char *id, const cJSON *request, cJSON *result,
                                               const char **errorCode);
static CallResult_t Calls_SetChargingProfile(const char *id, const cJSON *request, cJSON *result,
                                             const char **errorCode);
static const char *Calls_CheckProfile(const cJSON *json, Profile_t *profile, bool *isUsable);

static const Call_t calls[] =
{
    {
        "ChangeAvailability", Calls_ChangeAvailability,
        { { "connectorId", FIELD_INTEGER, true, 0U }, { "type", FIELD_STRING, true, 0U } }
    },
    {
        "ChangeConfiguration", Calls_ChangeConfiguration,
        { { "key", FIELD_STRING, true, 50U }, { "value", FIELD_STRING, true, 500U } }
    },
    { "ClearCache", Calls_ClearCache, { { NULL, FIELD_STRING, false, 0U } } },
    {
        "DataTransfer", Calls_DataTransfer,
        {
            { "vendorId", FIELD_STRING, true, 255U }, { "messageId", FIELD_STRING, false, 50U },
            { "data", FIELD_STRING, false, 0U }
        }
    },
    { "GetConfiguration", Calls_GetConfiguration, { { "key", FIELD_ARRAY, false, 0U } } },
    {
        "RemoteStartTransaction", Calls_RemoteStart,
        {
            { "idTag", FIELD_STRING, true, CALLS_ID_TAG_LENGTH }, { "connectorId", FIELD_INTEGER, false, 0U },
            { "chargingProfile", FIELD_OBJECT, false, 0U }
        }
    },
    { "RemoteStopTransaction", Calls_RemoteStop, { { "transactionId", FIELD_INTEGER, true, 0U } } },
    { "Reset", Calls_Reset, { { "type", FIELD_STRING, true, 0U } } },
    { "UnlockConnector", Calls_UnlockConnector, { { "connectorId", FIELD_INTEGER, true, 0U } } },
    { "GetLocalListVersion", Calls_GetLocalListVersion, { { NULL, FIELD_STRING, false, 0U } } },
    {
        "SendLocalList", Calls_SendLocalList,
        {
            { "listVersion", FIELD_INTEGER, true, 0U }, { "updateType", FIELD_STRING, true, 0U },
            { "localAuthorizationList", FIELD_ARRAY, false, 0U }
        }
    },
    { "CancelReservation", Calls_CancelReservation, { { "reservationId", FIELD_INTEGER, true, 0U } } },
    {
        "ReserveNow", Calls_ReserveNow,
        {
            { "connectorId", FIELD_INTEGER, true, 0U }, { "expiryDate", FIELD_TIME, true, 0U },
            { "idTag", FIELD_STRING, true, CALLS_ID_TAG_LENGTH },
            { "parentIdTag", FIELD_STRING, false, CALLS_ID_TAG_LENGTH }, { "reservationId", FIELD_INTEGER, true, 0U }
        }
    },
    {
        "GetDiagnostics", Calls_GetDiagnostics,
        {
            { "location", FIELD_STRING, true, TRANSFER_URL_SIZE - 1U }, { "retries", FIELD_INTEGER, false, 0U },
            { "retryInterval", FIELD_INTEGER, false, 0U }, { "startTime", FIELD_TIME, false, 0U },
            { "stopTime", FIELD_TIME, false, 0U }
        }
    },
    {
        "UpdateFirmware", Calls_UpdateFirmware,
        {
            { "location", FIELD_STRING, true, TRANSFER_URL_SIZE - 1U }, { "retries", FIELD_INTEGER, false, 0U },
            { "retrieveDate", FIELD_TIME, true, 0U }, { "retryInterval", FIELD_INTEGER, false, 0U }
        }
    },
    {
        "TriggerMessage", Calls_TriggerMessage,
        { { "requestedMessage", FIELD_STRING, true, 0U }, { "connectorId", FIELD_INTEGER, false, 0U } }
    },
    {
        "ClearChargingProfile", Calls_ClearChargingProfile,
        {
            { "id", FIELD_INTEGER, false, 0U }, { "connectorId", FIELD_INTEGER, false, 0U },
            { "chargingProfilePurpose", FIELD_STRING, false, 0U }, { "stackLevel", FIELD_INTEGER, false, 0U }
        }
    },
    {
        "GetCompositeSchedule", Calls_GetCompositeSchedule,
        {
            { "connectorId", FIELD_INTEGER, true, 0U }, { "duration", FIELD_INTEGER, true, 0U },
            { "chargingRateUnit", FIELD_STRING, false, 0U }
        }
    },
    {
        "SetChargingProfile", Calls_SetChargingProfile,
        { { "connectorId", FIELD_INTEGER, true, 0U }, { "csChargingProfiles", FIELD_OBJECT, true, 0U } }
    }
};

CallResult_t Calls_Handle(const char *id, const char *action, const cJSON *request,
                          cJSON *result, const char **errorCode)
{
    CallResult_t outcome = CALL_FAILED;
    const Call_t *call = NULL;

    for (size_t i = 0U; i < (sizeof(calls) / sizeof(calls[0])); i++)
    {
        if (strcmp(action, calls[i].action) == 0)
        {
            call = &calls[i];
        }
    }

    if (call == NULL)
    {
        *errorCode = CALLS_NOT_IMPLEMENTED;
    }
    else
    {
        *errorCode = Calls_CheckFields(call->fields, request);

        if (*errorCode == NULL)
        {
            outcome = call->handle(id, request, result, errorCode);
        }
    }

    return outcome;
}

/* ---------------------------------------------------------------- Checks */

/* Returns the error code, or NULL when the request follows the OCPP schema. */
static const char *Calls_CheckFields(const Field_t *fields, const cJSON *request)
{
    const char *errorCode = (cJSON_IsObject(request) != 0) ? NULL : CALLS_WRONG_FORMAT;

    for (size_t i = 0U; (i < CALLS_MAX_FIELDS) && (fields[i].name != NULL) && (errorCode == NULL); i++)
    {
        const cJSON *item = cJSON_GetObjectItemCaseSensitive(request, fields[i].name);

        if (item != NULL)
        {
            errorCode = Calls_CheckField(&fields[i], item);
        }
        else if (fields[i].isRequired)
        {
            errorCode = CALLS_MISSING_FIELD;
        }
        else
        {
            /* An optional field that is not used. */
        }
    }

    return errorCode;
}

static const char *Calls_CheckField(const Field_t *field, const cJSON *item)
{
    const char *errorCode = NULL;
    int64_t utc = 0;
    bool isTypeOk;

    switch (field->type)
    {
        case FIELD_INTEGER:
            isTypeOk = (cJSON_IsNumber(item) != 0) && (item->valuedouble >= (double)item->valueint) &&
                       (item->valuedouble <= (double)item->valueint);
            break;
        case FIELD_NUMBER:
            isTypeOk = (cJSON_IsNumber(item) != 0);
            break;
        case FIELD_ARRAY:
            isTypeOk = (cJSON_IsArray(item) != 0);
            break;
        case FIELD_OBJECT:
            isTypeOk = (cJSON_IsObject(item) != 0);
            break;
        case FIELD_STRING:
        case FIELD_TIME:
        default:
            isTypeOk = (cJSON_IsString(item) != 0);
            break;
    }

    if (!isTypeOk)
    {
        errorCode = CALLS_WRONG_TYPE;
    }
    else if ((field->maxLength > 0U) && (strlen(item->valuestring) > field->maxLength))
    {
        errorCode = CALLS_WRONG_VALUE;
    }
    else if ((field->type == FIELD_TIME) && (!Clock_Parse(item->valuestring, &utc)))
    {
        errorCode = CALLS_WRONG_VALUE;
    }
    else
    {
        /* The field is valid. */
    }

    return errorCode;
}

static void Calls_SetStatus(cJSON *result, const char *status)
{
    (void)cJSON_AddStringToObject(result, "status", status);
}

static void Calls_SetAccepted(cJSON *result, bool isAccepted)
{
    Calls_SetStatus(result, isAccepted ? "Accepted" : "Rejected");
}

/* A number that is not negative, or the fallback. */
static int32_t Calls_GetOptional(const cJSON *request, const char *key, int32_t fallback)
{
    int32_t value = fallback;

    (void)Json_GetInteger(request, key, &value);

    return (value < 0) ? fallback : value;
}

/* ---------------------------------------------------------- Core profile */

static CallResult_t Calls_ChangeAvailability(const char *id, const cJSON *request, cJSON *result,
                                             const char **errorCode)
{
    CallResult_t outcome = CALL_ANSWERED;
    int32_t connectorId = 0;
    const char *type = Json_GetString(request, "type");
    const bool isOperative = (strcmp(type, "Operative") == 0);

    (void)id;
    (void)Json_GetInteger(request, "connectorId", &connectorId);

    if ((!isOperative) && (strcmp(type, "Inoperative") != 0))
    {
        *errorCode = CALLS_WRONG_VALUE;
        outcome = CALL_FAILED;
    }
    else if ((connectorId < 0) || (connectorId > CALLS_CONNECTOR_COUNT))
    {
        Calls_SetStatus(result, "Rejected");
    }
    else
    {
        Calls_SetStatus(result, Connector_ChangeAvailability(isOperative));
    }

    return outcome;
}

static CallResult_t Calls_ChangeConfiguration(const char *id, const cJSON *request, cJSON *result,
                                              const char **errorCode)
{
    (void)id;
    (void)errorCode;
    Calls_SetStatus(result, Settings_Change(Json_GetString(request, "key"), Json_GetString(request, "value")));

    return CALL_ANSWERED;
}

static CallResult_t Calls_ClearCache(const char *id, const cJSON *request, cJSON *result,
                                     const char **errorCode)
{
    (void)id;
    (void)request;
    (void)errorCode;
    Calls_SetAccepted(result, Auth_ClearCache());

    return CALL_ANSWERED;
}

/* No vendor specific messages are defined yet. Add them here. */
static CallResult_t Calls_DataTransfer(const char *id, const cJSON *request, cJSON *result,
                                       const char **errorCode)
{
    (void)id;
    (void)request;
    (void)errorCode;
    Calls_SetStatus(result, "UnknownVendorId");

    return CALL_ANSWERED;
}

static CallResult_t Calls_GetConfiguration(const char *id, const cJSON *request, cJSON *result,
                                           const char **errorCode)
{
    CallResult_t outcome = CALL_ANSWERED;
    const cJSON *keys = cJSON_GetObjectItemCaseSensitive(request, "key");

    (void)id;

    if (cJSON_GetArraySize(keys) > Settings_GetInteger(SETTING_GET_CONFIGURATION_MAX_KEYS))
    {
        *errorCode = CALLS_MISSING_FIELD;
        outcome = CALL_FAILED;
    }
    else
    {
        Settings_Report(keys, result);
    }

    return outcome;
}

static CallResult_t Calls_RemoteStart(const char *id, const cJSON *request, cJSON *result,
                                      const char **errorCode)
{
    CallResult_t outcome = CALL_ANSWERED;
    int32_t connectorId = CALLS_CONNECTOR_COUNT;
    const cJSON *json = cJSON_GetObjectItemCaseSensitive(request, "chargingProfile");
    const bool hasProfile = (json != NULL) && Charging_IsSupported();
    static Profile_t profile;
    bool isUsable = true;

    (void)id;
    (void)Json_GetInteger(request, "connectorId", &connectorId);

    /* The specification wants a profile to be ignored when smart charging is not supported. */
    if (hasProfile)
    {
        *errorCode = Calls_CheckProfile(json, &profile, &isUsable);
        isUsable = isUsable && (profile.purpose == PROFILE_TRANSACTION) &&
                   (profile.transactionId == PROFILE_NO_TRANSACTION);
    }

    if (*errorCode != NULL)
    {
        outcome = CALL_FAILED;
    }
    else if (isUsable && (connectorId == CALLS_CONNECTOR_COUNT) &&
             Session_RemoteStart(Json_GetString(request, "idTag")))
    {
        if (hasProfile)
        {
            (void)Charging_Install(connectorId, &profile, json);
        }
        Calls_SetAccepted(result, true);
    }
    else
    {
        Calls_SetAccepted(result, false);
    }

    return outcome;
}

static CallResult_t Calls_RemoteStop(const char *id, const cJSON *request, cJSON *result,
                                     const char **errorCode)
{
    int32_t transactionId = 0;

    (void)id;
    (void)errorCode;
    (void)Json_GetInteger(request, "transactionId", &transactionId);
    Calls_SetAccepted(result, Session_RemoteStop(transactionId));

    return CALL_ANSWERED;
}

static CallResult_t Calls_Reset(const char *id, const cJSON *request, cJSON *result,
                                const char **errorCode)
{
    CallResult_t outcome = CALL_ANSWERED;
    const char *type = Json_GetString(request, "type");
    const bool isHard = (strcmp(type, "Hard") == 0);

    (void)id;

    if ((!isHard) && (strcmp(type, "Soft") != 0))
    {
        *errorCode = CALLS_WRONG_VALUE;
        outcome = CALL_FAILED;
    }
    else
    {
        Calls_SetAccepted(result, Station_RequestReset(isHard));
    }

    return outcome;
}

static CallResult_t Calls_UnlockConnector(const char *id, const cJSON *request, cJSON *result,
                                          const char **errorCode)
{
    CallResult_t outcome = CALL_DEFERRED;
    int32_t connectorId = 0;

    (void)errorCode;
    (void)Json_GetInteger(request, "connectorId", &connectorId);

    if ((connectorId != CALLS_CONNECTOR_COUNT) || (!Station_RequestUnlock(id)))
    {
        /* Also the answer for an unknown connector (OCPP 1.6 errata 3.87). */
        Calls_SetStatus(result, "NotSupported");
        outcome = CALL_ANSWERED;
    }

    return outcome;
}

/* ----------------------------------- Local authorization list management */

static CallResult_t Calls_GetLocalListVersion(const char *id, const cJSON *request, cJSON *result,
                                              const char **errorCode)
{
    (void)id;
    (void)request;
    (void)errorCode;
    (void)cJSON_AddNumberToObject(result, "listVersion", (double)Auth_GetListVersion());

    return CALL_ANSWERED;
}

static CallResult_t Calls_SendLocalList(const char *id, const cJSON *request, cJSON *result,
                                        const char **errorCode)
{
    CallResult_t outcome = CALL_ANSWERED;
    int32_t version = 0;
    const char *type = Json_GetString(request, "updateType");
    const bool isFull = (strcmp(type, "Full") == 0);

    (void)id;
    (void)Json_GetInteger(request, "listVersion", &version);

    if ((!isFull) && (strcmp(type, "Differential") != 0))
    {
        *errorCode = CALLS_WRONG_VALUE;
        outcome = CALL_FAILED;
    }
    else
    {
        Calls_SetStatus(result, Auth_UpdateList(version, isFull,
                                                cJSON_GetObjectItemCaseSensitive(request, "localAuthorizationList")));
    }

    return outcome;
}

/* ----------------------------------------------------------- Reservation */

static CallResult_t Calls_CancelReservation(const char *id, const cJSON *request, cJSON *result,
                                            const char **errorCode)
{
    int32_t reservationId = 0;

    (void)id;
    (void)errorCode;
    (void)Json_GetInteger(request, "reservationId", &reservationId);
    Calls_SetAccepted(result, Connector_CancelReservation(reservationId));

    return CALL_ANSWERED;
}

static CallResult_t Calls_ReserveNow(const char *id, const cJSON *request, cJSON *result,
                                     const char **errorCode)
{
    int32_t connectorId = 0;
    Reservation_t reservation = { 0 };
    const char *parentIdTag = Json_GetString(request, "parentIdTag");

    (void)id;
    (void)errorCode;
    (void)Json_GetInteger(request, "connectorId", &connectorId);
    (void)Json_GetInteger(request, "reservationId", &reservation.id);
    (void)Json_GetTime(request, "expiryDate", &reservation.expiryDate);
    (void)snprintf(reservation.idTag, sizeof(reservation.idTag), "%s", Json_GetString(request, "idTag"));
    (void)snprintf(reservation.parentIdTag, sizeof(reservation.parentIdTag), "%s",
                   (parentIdTag != NULL) ? parentIdTag : "");

    /* Connector 0 is not supported, see ReserveConnectorZeroSupported. */
    Calls_SetStatus(result, (connectorId == CALLS_CONNECTOR_COUNT) ? Connector_Reserve(&reservation) : "Rejected");

    return CALL_ANSWERED;
}

/* --------------------------------------------------- Firmware management */

static CallResult_t Calls_GetDiagnostics(const char *id, const cJSON *request, cJSON *result,
                                         const char **errorCode)
{
    CallResult_t outcome = CALL_ANSWERED;
    DiagnosticsRequest_t diagnostics =
    {
        .location = Json_GetString(request, "location"),
        .startTime = 0,
        .stopTime = INT64_MAX,
        .retries = Calls_GetOptional(request, "retries", TRANSFER_DEFAULT_RETRIES),
        .retryInterval = Calls_GetOptional(request, "retryInterval", TRANSFER_DEFAULT_INTERVAL_S)
    };

    (void)id;
    (void)Json_GetTime(request, "startTime", &diagnostics.startTime);
    (void)Json_GetTime(request, "stopTime", &diagnostics.stopTime);

    if (!Transfer_IsSupported(diagnostics.location))
    {
        *errorCode = CALLS_WRONG_VALUE;
        outcome = CALL_FAILED;
    }
    else
    {
        const char *fileName = Diagnostics_Request(&diagnostics);

        if (fileName != NULL)
        {
            (void)cJSON_AddStringToObject(result, "fileName", fileName);
        }
    }

    return outcome;
}

/* The answer has no status, so a refusal can only be an error. */
static CallResult_t Calls_UpdateFirmware(const char *id, const cJSON *request, cJSON *result,
                                         const char **errorCode)
{
    CallResult_t outcome = CALL_FAILED;
    FirmwareRequest_t firmware =
    {
        .location = Json_GetString(request, "location"),
        .retrieveDate = 0,
        .retries = Calls_GetOptional(request, "retries", TRANSFER_DEFAULT_RETRIES),
        .retryInterval = Calls_GetOptional(request, "retryInterval", TRANSFER_DEFAULT_INTERVAL_S)
    };

    (void)id;
    (void)result;
    (void)Json_GetTime(request, "retrieveDate", &firmware.retrieveDate);

    if (!Station_CanInstall())
    {
        *errorCode = CALLS_NOT_SUPPORTED;
    }
    else if (!Transfer_IsSupported(firmware.location))
    {
        *errorCode = CALLS_WRONG_VALUE;
    }
    else if (Firmware_IsInstalling())
    {
        *errorCode = CALLS_GENERIC_ERROR;
    }
    else
    {
        Firmware_Request(&firmware);
        outcome = CALL_ANSWERED;
    }

    return outcome;
}

/* -------------------------------------------------------- Remote trigger */

/* The answer leaves before the triggered message, because answers are always sent first. */
static CallResult_t Calls_TriggerMessage(const char *id, const cJSON *request, cJSON *result,
                                         const char **errorCode)
{
    const char *message = Json_GetString(request, "requestedMessage");
    int32_t connectorId = 0;
    const bool hasConnector = Json_GetInteger(request, "connectorId", &connectorId);
    const char *status = "Accepted";
    bool isPossible = true;

    (void)id;
    (void)errorCode;

    if (hasConnector && ((connectorId < 0) || (connectorId > CALLS_CONNECTOR_COUNT)))
    {
        isPossible = false;
    }
    else if (strcmp(message, "BootNotification") == 0)
    {
        isPossible = Ocpp_TriggerBoot();
    }
    else if (strcmp(message, "Heartbeat") == 0)
    {
        Ocpp_Trigger(OCPP_ACTION_HEARTBEAT, cJSON_CreateObject());
    }
    else if (strcmp(message, "StatusNotification") == 0)
    {
        isPossible = Session_TriggerStatus(connectorId);
        if (!hasConnector)
        {
            /* The status of the connector may not be known yet. */
            (void)Session_TriggerStatus(CALLS_CONNECTOR_COUNT);
        }
    }
    else if (strcmp(message, "MeterValues") == 0)
    {
        isPossible = ((!hasConnector) || (connectorId > 0)) && Session_TriggerMeterValues();
    }
    else if (strcmp(message, "FirmwareStatusNotification") == 0)
    {
        Firmware_TriggerStatus();
    }
    else if (strcmp(message, "DiagnosticsStatusNotification") == 0)
    {
        Diagnostics_TriggerStatus();
    }
    else
    {
        status = "NotImplemented";
    }

    Calls_SetStatus(result, isPossible ? status : "Rejected");

    return CALL_ANSWERED;
}

/* -------------------------------------------------------- Smart charging */

/* Returns the error code. A profile that is valid but too large for this client is not usable. */
static const char *Calls_CheckProfile(const cJSON *json, Profile_t *profile, bool *isUsable)
{
    static const Field_t profileFields[CALLS_MAX_FIELDS] =
    {
        { "chargingProfileId", FIELD_INTEGER, true, 0U }, { "transactionId", FIELD_INTEGER, false, 0U },
        { "stackLevel", FIELD_INTEGER, true, 0U }, { "chargingProfilePurpose", FIELD_STRING, true, 0U },
        { "chargingProfileKind", FIELD_STRING, true, 0U }, { "recurrencyKind", FIELD_STRING, false, 0U },
        { "validFrom", FIELD_TIME, false, 0U }, { "validTo", FIELD_TIME, false, 0U },
        { "chargingSchedule", FIELD_OBJECT, true, 0U }
    };
    static const Field_t scheduleFields[CALLS_MAX_FIELDS] =
    {
        { "duration", FIELD_INTEGER, false, 0U }, { "startSchedule", FIELD_TIME, false, 0U },
        { "chargingRateUnit", FIELD_STRING, true, 0U }, { "chargingSchedulePeriod", FIELD_ARRAY, true, 0U },
        { "minChargingRate", FIELD_NUMBER, false, 0U }
    };
    static const Field_t periodFields[CALLS_MAX_FIELDS] =
    {
        { "startPeriod", FIELD_INTEGER, true, 0U }, { "limit", FIELD_NUMBER, true, 0U },
        { "numberPhases", FIELD_INTEGER, false, 0U }
    };
    const cJSON *schedule = cJSON_GetObjectItemCaseSensitive(json, "chargingSchedule");
    const cJSON *periods = cJSON_GetObjectItemCaseSensitive(schedule, "chargingSchedulePeriod");
    const cJSON *period = (periods != NULL) ? periods->child : NULL;
    const char *errorCode = Calls_CheckFields(profileFields, json);

    if (errorCode == NULL)
    {
        errorCode = Calls_CheckFields(scheduleFields, schedule);
    }
    while ((errorCode == NULL) && (period != NULL))
    {
        errorCode = Calls_CheckFields(periodFields, period);
        period = period->next;
    }
    if (errorCode == NULL)
    {
        const ProfileResult_t parsed = Profile_Parse(json, profile);

        errorCode = (parsed == PROFILE_INVALID) ? CALLS_WRONG_VALUE : NULL;
        *isUsable = (parsed == PROFILE_OK);
    }

    return errorCode;
}

static CallResult_t Calls_SetChargingProfile(const char *id, const cJSON *request, cJSON *result,
                                             const char **errorCode)
{
    CallResult_t outcome = CALL_ANSWERED;
    static Profile_t profile;
    const cJSON *json = cJSON_GetObjectItemCaseSensitive(request, "csChargingProfiles");
    int32_t connectorId = 0;
    int32_t transactionId = PROFILE_NO_TRANSACTION;
    bool isUsable = false;

    (void)id;
    (void)Json_GetInteger(request, "connectorId", &connectorId);
    *errorCode = Charging_IsSupported() ? Calls_CheckProfile(json, &profile, &isUsable) : CALLS_NOT_SUPPORTED;

    if ((*errorCode == NULL) && ((connectorId < 0) || (connectorId > CALLS_CONNECTOR_COUNT)))
    {
        *errorCode = CALLS_WRONG_VALUE;
    }

    if (*errorCode != NULL)
    {
        outcome = CALL_FAILED;
    }
    else
    {
        if (profile.purpose == PROFILE_STATION_MAXIMUM)
        {
            isUsable = isUsable && (connectorId == 0);
        }
        else if (profile.purpose == PROFILE_TRANSACTION)
        {
            /* The server may leave out the transactionId, although it should not. */
            isUsable = isUsable && (connectorId > 0) && Session_IsCharging() &&
                       ((profile.transactionId == PROFILE_NO_TRANSACTION) ||
                        (Ocpp_GetTransactionId(&transactionId) && (transactionId == profile.transactionId)));
        }
        else
        {
            /* Default profiles are allowed for the station and for the connector. */
        }
        Calls_SetAccepted(result, isUsable && Charging_Install(connectorId, &profile, json));
    }

    return outcome;
}

static CallResult_t Calls_ClearChargingProfile(const char *id, const cJSON *request, cJSON *result,
                                               const char **errorCode)
{
    CallResult_t outcome = CALL_ANSWERED;
    ChargingFilter_t filter = { NULL, NULL, NULL, NULL };
    const char *purposeName = Json_GetString(request, "chargingProfilePurpose");
    ProfilePurpose_t purpose = PROFILE_DEFAULT;
    int32_t profileId = 0;
    int32_t connectorId = 0;
    int32_t stackLevel = 0;

    (void)id;

    if (!Charging_IsSupported())
    {
        *errorCode = CALLS_NOT_SUPPORTED;
        outcome = CALL_FAILED;
    }
    else if ((purposeName != NULL) && (!Profile_ParsePurpose(purposeName, &purpose)))
    {
        *errorCode = CALLS_WRONG_VALUE;
        outcome = CALL_FAILED;
    }
    else
    {
        filter.id = Json_GetInteger(request, "id", &profileId) ? &profileId : NULL;
        filter.connectorId = Json_GetInteger(request, "connectorId", &connectorId) ? &connectorId : NULL;
        filter.stackLevel = Json_GetInteger(request, "stackLevel", &stackLevel) ? &stackLevel : NULL;
        filter.purpose = (purposeName != NULL) ? &purpose : NULL;
        Calls_SetStatus(result, Charging_Clear(&filter) ? "Accepted" : "Unknown");
    }

    return outcome;
}

static CallResult_t Calls_GetCompositeSchedule(const char *id, const cJSON *request, cJSON *result,
                                               const char **errorCode)
{
    CallResult_t outcome = CALL_ANSWERED;
    const char *unit = Json_GetString(request, "chargingRateUnit");
    const bool isInAmperes = (unit != NULL) && (strcmp(unit, "A") == 0);
    int32_t connectorId = 0;
    int32_t duration = 0;

    (void)id;
    (void)Json_GetInteger(request, "connectorId", &connectorId);
    (void)Json_GetInteger(request, "duration", &duration);

    if (!Charging_IsSupported())
    {
        *errorCode = CALLS_NOT_SUPPORTED;
        outcome = CALL_FAILED;
    }
    else if ((unit != NULL) && (!isInAmperes) && (strcmp(unit, "W") != 0))
    {
        *errorCode = CALLS_WRONG_VALUE;
        outcome = CALL_FAILED;
    }
    else if ((connectorId < 0) || (connectorId > CALLS_CONNECTOR_COUNT) || (duration <= 0))
    {
        Calls_SetStatus(result, "Rejected");
    }
    else
    {
        /* With one connector, the limit of the station and of the connector are the same. */
        Calls_SetStatus(result, "Accepted");
        (void)cJSON_AddNumberToObject(result, "connectorId", (double)connectorId);
        Charging_AddSchedule(duration, isInAmperes, result);
    }

    return outcome;
}
