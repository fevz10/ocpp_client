#include "Auth.h"

#include <stddef.h>
#include <stdint.h>
#include <string.h>

#include "Clock.h"
#include "Json.h"
#include "Log.h"
#include "Ocpp.h"
#include "Session.h"
#include "Settings.h"
#include "Storage.h"

#define AUTH_CACHE_FILE     "auth_cache.json"
#define AUTH_CACHE_LENGTH   200

/* The oldest entry comes first. Every entry has an idTag and its idTagInfo. */
static cJSON *cache;

static const cJSON *Auth_FindInfo(const char *idTag);
static int32_t Auth_FindIndex(const cJSON *list, const char *idTag);
static const cJSON *Auth_GetInfo(const cJSON *list, int32_t index);
static void Auth_DecideOffline(const char *idTag, const cJSON *info);
static void Auth_MakeRoom(void);

void Auth_Initialize(void)
{
    cache = Storage_Load(AUTH_CACHE_FILE);

    if (cJSON_IsArray(cache) == 0)
    {
        cJSON_Delete(cache);
        cache = cJSON_CreateArray();
    }
}

void Auth_Destroy(void)
{
    cJSON_Delete(cache);
    cache = NULL;
}

void Auth_Begin(const char *idTag)
{
    const cJSON *info = Auth_FindInfo(idTag);

    if (!Ocpp_IsOnline())
    {
        Auth_DecideOffline(idTag, info);
    }
    else if (Settings_GetBool(SETTING_LOCAL_PRE_AUTHORIZE) && Auth_IsAccepted(info))
    {
        Session_OnAuthorized(idTag, info, true);
    }
    else
    {
        Ocpp_QueueAuthorize(idTag);
    }
}

void Auth_OnAnswer(const char *idTag, const cJSON *idTagInfo)
{
    if (idTagInfo != NULL)
    {
        Auth_Update(idTag, idTagInfo);
        Session_OnAuthorized(idTag, idTagInfo, Auth_IsAccepted(idTagInfo));
    }
    else
    {
        Auth_DecideOffline(idTag, Auth_FindInfo(idTag));
    }
}

void Auth_Update(const char *idTag, const cJSON *idTagInfo)
{
    if (Settings_GetBool(SETTING_AUTHORIZATION_CACHE_ENABLED) &&
        (Json_GetString(idTagInfo, "status") != NULL))
    {
        const int32_t index = Auth_FindIndex(cache, idTag);
        const bool isChanged = (cJSON_Compare(Auth_GetInfo(cache, index), idTagInfo, 1) == 0);

        /* Nothing is written while the same card comes back with the same answer. */
        if (isChanged)
        {
            cJSON *entry = cJSON_CreateObject();

            if (index >= 0)
            {
                cJSON_DeleteItemFromArray(cache, index);
            }
            Auth_MakeRoom();
            (void)cJSON_AddStringToObject(entry, "idTag", idTag);
            cJSON_AddItemToObject(entry, "idTagInfo", cJSON_Duplicate(idTagInfo, 1));
            cJSON_AddItemToArray(cache, entry);
            (void)Storage_Save(AUTH_CACHE_FILE, cache);
        }
    }
}

/* Accepted and not expired in the meantime. */
bool Auth_IsAccepted(const cJSON *idTagInfo)
{
    const char *status = Json_GetString(idTagInfo, "status");
    int64_t expiryDate = 0;
    bool isAccepted = (status != NULL) && (strcmp(status, "Accepted") == 0);

    if (isAccepted && Json_GetTime(idTagInfo, "expiryDate", &expiryDate))
    {
        isAccepted = (Clock_GetUtc() < expiryDate);
    }

    return isAccepted;
}

bool Auth_ClearCache(void)
{
    const bool isEnabled = Settings_GetBool(SETTING_AUTHORIZATION_CACHE_ENABLED);

    if (isEnabled)
    {
        cJSON_Delete(cache);
        cache = cJSON_CreateArray();
        (void)Storage_Save(AUTH_CACHE_FILE, cache);
    }

    return isEnabled;
}

static const cJSON *Auth_FindInfo(const char *idTag)
{
    const cJSON *info = NULL;

    if (Settings_GetBool(SETTING_AUTHORIZATION_CACHE_ENABLED))
    {
        info = Auth_GetInfo(cache, Auth_FindIndex(cache, idTag));
    }

    return info;
}

/* Returns -1 when the tag is not in the list. */
static int32_t Auth_FindIndex(const cJSON *list, const char *idTag)
{
    int32_t index = 0;
    int32_t found = -1;
    const cJSON *entry = list->child;

    while ((entry != NULL) && (found < 0))
    {
        const char *entryTag = Json_GetString(entry, "idTag");

        if ((entryTag != NULL) && Json_IsSameText(entryTag, idTag))
        {
            found = index;
        }
        index++;
        entry = entry->next;
    }

    return found;
}

static const cJSON *Auth_GetInfo(const cJSON *list, int32_t index)
{
    return (index < 0) ? NULL : cJSON_GetObjectItemCaseSensitive(cJSON_GetArrayItem(list, index), "idTagInfo");
}

static void Auth_DecideOffline(const char *idTag, const cJSON *info)
{
    bool isAccepted;

    if (info != NULL)
    {
        isAccepted = Settings_GetBool(SETTING_LOCAL_AUTHORIZE_OFFLINE) && Auth_IsAccepted(info);
    }
    else
    {
        isAccepted = Settings_GetBool(SETTING_ALLOW_OFFLINE_TX_FOR_UNKNOWN_ID);
    }

    LOG_INFO("[AUTH] The server cannot be asked, the tag is %s", isAccepted ? "accepted" : "refused");
    Session_OnAuthorized(idTag, info, isAccepted);
}

/* Removes the tags that may not charge first, then the oldest one. */
static void Auth_MakeRoom(void)
{
    if (cJSON_GetArraySize(cache) >= AUTH_CACHE_LENGTH)
    {
        for (int32_t i = AUTH_CACHE_LENGTH - 1; i >= 0; i--)
        {
            if (!Auth_IsAccepted(Auth_GetInfo(cache, i)))
            {
                cJSON_DeleteItemFromArray(cache, i);
            }
        }
    }
    while (cJSON_GetArraySize(cache) >= AUTH_CACHE_LENGTH)
    {
        cJSON_DeleteItemFromArray(cache, 0);
    }
}
