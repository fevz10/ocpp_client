#include "Connector.h"

#include "Json.h"
#include "Session.h"
#include "Storage.h"

#define CONNECTOR_FILE  "connector.json"

static bool isAvailable = true;
static bool isAvailableNext = true;

static void Connector_Save(void);

void Connector_Initialize(void)
{
    cJSON *file = Storage_Load(CONNECTOR_FILE);

    isAvailableNext = (cJSON_IsFalse(cJSON_GetObjectItemCaseSensitive(file, "isAvailable")) == 0);
    isAvailable = isAvailableNext;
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
    return isAvailable;
}

void Connector_Process(void)
{
    isAvailable = isAvailableNext;
}

static void Connector_Save(void)
{
    cJSON *file = cJSON_CreateObject();

    (void)cJSON_AddBoolToObject(file, "isAvailable", isAvailableNext ? 1 : 0);
    (void)Storage_Save(CONNECTOR_FILE, file);
    cJSON_Delete(file);
}
