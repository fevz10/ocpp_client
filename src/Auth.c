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
#define AUTH_LIST_FILE      "auth_list.json"
#define AUTH_TAG_LENGTH     20U

/* The oldest entry comes first. Every entry has an idTag and its idTagInfo. */
static cJSON *cache;

/* Entries of the same form, changed only by SendLocalList. */
static cJSON *localList;
static int32_t localListVersion;

static const cJSON *Auth_FindInfo(const char *idTag);
static const cJSON *Auth_FindListInfo(const char *idTag);
static bool Auth_ApplyEntry(cJSON *list, const cJSON *entry, bool isFull);
static bool Auth_IsStatus(const char *status);
static void Auth_LoadList(void);
static void Auth_SaveList(void);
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
    Auth_LoadList();
}

void Auth_Destroy(void)
{
    cJSON_Delete(cache);
    cache = NULL;
    cJSON_Delete(localList);
    localList = NULL;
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
    const cJSON *listInfo = Auth_FindListInfo(idTag);

    if (listInfo != NULL)
    {
        /* Tags of the list are never put into the cache (chapter 3.5.3). */
        if (Auth_IsAccepted(listInfo) != Auth_IsAccepted(idTagInfo))
        {
            LOG_ERROR("[AUTH] The local list and the server disagree about a tag");
            Session_ReportListConflict();
        }
    }
    else if (Settings_GetBool(SETTING_AUTHORIZATION_CACHE_ENABLED) &&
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
    else
    {
        /* Nothing is remembered. */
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

int32_t Auth_GetListVersion(void)
{
    int32_t version = -1;

    if (Settings_GetBool(SETTING_LOCAL_AUTH_LIST_ENABLED))
    {
        version = (cJSON_GetArraySize(localList) > 0) ? localListVersion : 0;
    }

    return version;
}

const char *Auth_UpdateList(int32_t version, bool isFull, const cJSON *entries)
{
    const char *status = "Accepted";

    if (!Settings_GetBool(SETTING_LOCAL_AUTH_LIST_ENABLED))
    {
        status = "NotSupported";
    }
    else if ((version <= 0) || (cJSON_GetArraySize(entries) > Settings_GetInteger(SETTING_SEND_LOCAL_LIST_MAX_LENGTH)))
    {
        /* 0 and -1 have a special meaning in GetLocalListVersion (errata 3.52). */
        status = "Failed";
    }
    else if ((!isFull) && (version <= localListVersion))
    {
        status = "VersionMismatch";
    }
    else
    {
        cJSON *newList = isFull ? cJSON_CreateArray() : cJSON_Duplicate(localList, 1);
        const cJSON *entry = (entries != NULL) ? entries->child : NULL;
        bool isOk = true;

        while ((entry != NULL) && isOk)
        {
            isOk = Auth_ApplyEntry(newList, entry, isFull);
            entry = entry->next;
        }

        if (isOk && (cJSON_GetArraySize(newList) <= Settings_GetInteger(SETTING_LOCAL_AUTH_LIST_MAX_LENGTH)))
        {
            cJSON_Delete(localList);
            localList = newList;
            localListVersion = version;
            Auth_SaveList();
            LOG_INFO("[AUTH] Local list version %d with %d tags", version, cJSON_GetArraySize(localList));
        }
        else
        {
            cJSON_Delete(newList);
            status = "Failed";
        }
    }

    return status;
}

/* An entry without idTagInfo removes the tag, which is possible in a differential update only. */
static bool Auth_ApplyEntry(cJSON *list, const cJSON *entry, bool isFull)
{
    const char *idTag = Json_GetString(entry, "idTag");
    const cJSON *info = cJSON_GetObjectItemCaseSensitive(entry, "idTagInfo");
    bool isOk = (idTag != NULL) && (strlen(idTag) <= AUTH_TAG_LENGTH) &&
                ((info == NULL) ? (!isFull) : Auth_IsStatus(Json_GetString(info, "status")));

    if (isOk)
    {
        const int32_t index = Auth_FindIndex(list, idTag);

        if (index >= 0)
        {
            /* A tag may appear only once in a full list. */
            isOk = !isFull;
            cJSON_DeleteItemFromArray(list, index);
        }
        if (info != NULL)
        {
            cJSON_AddItemToArray(list, cJSON_Duplicate(entry, 1));
        }
    }

    return isOk;
}

static bool Auth_IsStatus(const char *status)
{
    static const char *const names[] = { "Accepted", "Blocked", "Expired", "Invalid", "ConcurrentTx" };
    bool isKnown = false;

    for (size_t i = 0U; (status != NULL) && (i < (sizeof(names) / sizeof(names[0]))); i++)
    {
        isKnown = isKnown || (strcmp(status, names[i]) == 0);
    }

    return isKnown;
}

static void Auth_LoadList(void)
{
    cJSON *file = Storage_Load(AUTH_LIST_FILE);

    localList = cJSON_DetachItemFromObjectCaseSensitive(file, "entries");
    if ((cJSON_IsArray(localList) == 0) || (!Json_GetInteger(file, "version", &localListVersion)))
    {
        cJSON_Delete(localList);
        localList = cJSON_CreateArray();
        localListVersion = 0;
    }
    cJSON_Delete(file);
}

static void Auth_SaveList(void)
{
    cJSON *file = cJSON_CreateObject();

    (void)cJSON_AddNumberToObject(file, "version", (double)localListVersion);
    cJSON_AddItemReferenceToObject(file, "entries", localList);
    (void)Storage_Save(AUTH_LIST_FILE, file);
    cJSON_Delete(file);
}

/* The local list has priority over the cache. */
static const cJSON *Auth_FindInfo(const char *idTag)
{
    const cJSON *info = Auth_FindListInfo(idTag);

    if ((info == NULL) && Settings_GetBool(SETTING_AUTHORIZATION_CACHE_ENABLED))
    {
        info = Auth_GetInfo(cache, Auth_FindIndex(cache, idTag));
    }

    return info;
}

static const cJSON *Auth_FindListInfo(const char *idTag)
{
    const cJSON *info = NULL;

    if (Settings_GetBool(SETTING_LOCAL_AUTH_LIST_ENABLED))
    {
        info = Auth_GetInfo(localList, Auth_FindIndex(localList, idTag));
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
