#include "Connector.h"

#include <stdio.h>

#include "Clock.h"
#include "Json.h"
#include "Log.h"
#include "Payload.h"
#include "Session.h"
#include "Storage.h"

#define CONNECTOR_FILE  "connector.json"

static bool isAvailable = true;
static bool isAvailableNext = true;

static bool isBlocked;
static bool isReserved;
static Reservation_t reservation;

static bool Connector_CopyTag(const cJSON *file, const char *key, char target[CONFIG_ID_TAG_SIZE]);
static void Connector_EndReservation(void);
static void Connector_Save(void);

void Connector_Initialize(void)
{
    cJSON *file = Storage_Load(CONNECTOR_FILE);

    isAvailableNext = (cJSON_IsFalse(cJSON_GetObjectItemCaseSensitive(file, "isAvailable")) == 0);
    isAvailable = isAvailableNext;
    isReserved = Json_GetInteger(file, "reservationId", &reservation.id) &&
                 Json_GetTime(file, "expiryDate", &reservation.expiryDate) &&
                 Connector_CopyTag(file, "idTag", reservation.idTag) &&
                 Connector_CopyTag(file, "parentIdTag", reservation.parentIdTag);
    cJSON_Delete(file);
}

const char *Connector_ChangeAvailability(bool isOperative)
{
    const char *status = "Accepted";

    if (isAvailableNext != isOperative)
    {
        isAvailableNext = isOperative;
        Connector_Save();
    }

    if ((isAvailable != isAvailableNext) && Session_IsCharging())
    {
        status = "Scheduled";
    }

    return status;
}

bool Connector_IsAvailable(void)
{
    return isAvailable && (!isBlocked);
}

void Connector_SetBlocked(bool isWanted)
{
    isBlocked = isWanted;
}

void Connector_Process(void)
{
    isAvailable = isAvailableNext;

    if (isReserved && ((!isAvailable) || (Clock_GetUtc() >= reservation.expiryDate)))
    {
        LOG_INFO("[CONNECTOR] Reservation %d has ended", reservation.id);
        Connector_EndReservation();
    }
}

const char *Connector_Reserve(const Reservation_t *newReservation)
{
    const char *status;

    if (isBlocked || (!isAvailableNext))
    {
        status = "Unavailable";
    }
    else if ((!Session_IsFree()) || (isReserved && (reservation.id != newReservation->id)))
    {
        status = "Occupied";
    }
    else if (Clock_GetUtc() >= newReservation->expiryDate)
    {
        status = "Rejected";
    }
    else
    {
        reservation = *newReservation;
        isReserved = true;
        Connector_Save();
        status = "Accepted";
    }

    return status;
}

bool Connector_CancelReservation(int32_t id)
{
    const bool isFound = isReserved && (reservation.id == id);

    if (isFound)
    {
        Connector_EndReservation();
    }

    return isFound;
}

bool Connector_IsReserved(void)
{
    return isReserved;
}

bool Connector_IsAllowed(const char *idTag, const char *parentIdTag)
{
    const bool isSameParent = Connector_IsParentNeeded() && Json_IsSameText(parentIdTag, reservation.parentIdTag);

    return (!isReserved) || Json_IsSameText(idTag, reservation.idTag) || isSameParent;
}

bool Connector_IsParentNeeded(void)
{
    return isReserved && (reservation.parentIdTag[0] != '\0');
}

int32_t Connector_UseReservation(void)
{
    int32_t id = PAYLOAD_NO_RESERVATION;

    if (isReserved)
    {
        id = reservation.id;
        Connector_EndReservation();
    }

    return id;
}

static void Connector_EndReservation(void)
{
    isReserved = false;
    Connector_Save();
}

static bool Connector_CopyTag(const cJSON *file, const char *key, char target[CONFIG_ID_TAG_SIZE])
{
    const char *text = Json_GetString(file, key);

    if (text != NULL)
    {
        (void)snprintf(target, CONFIG_ID_TAG_SIZE, "%s", text);
    }

    return text != NULL;
}

static void Connector_Save(void)
{
    cJSON *file = cJSON_CreateObject();

    (void)cJSON_AddBoolToObject(file, "isAvailable", isAvailableNext ? 1 : 0);
    if (isReserved)
    {
        char expiryDate[CLOCK_TEXT_SIZE];

        Clock_Format(reservation.expiryDate, expiryDate, sizeof(expiryDate));
        (void)cJSON_AddNumberToObject(file, "reservationId", (double)reservation.id);
        (void)cJSON_AddStringToObject(file, "expiryDate", expiryDate);
        (void)cJSON_AddStringToObject(file, "idTag", reservation.idTag);
        (void)cJSON_AddStringToObject(file, "parentIdTag", reservation.parentIdTag);
    }
    (void)Storage_Save(CONNECTOR_FILE, file);
    cJSON_Delete(file);
}
