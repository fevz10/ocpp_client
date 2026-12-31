#include "Client.h"

#include <pthread.h>
#include <stdatomic.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include <libwebsockets.h>

#include "Clock.h"
#include "Log.h"
#include "Ocpp.h"

#define CLIENT_PROTOCOL             "ocpp1.6"
#define CLIENT_TICK_NS              100000000L
#define CLIENT_MAX_MESSAGE_SIZE     65536U
#define CLIENT_FIRST_RETRY_S        2
#define CLIENT_LAST_RETRY_S         60

typedef struct
{
    char  *text;
    size_t length;
} ClientMessage_t;

static const Config_t *clientConfig;
static struct lws_context *clientContext;
static struct lws *clientSocket;
static bool isEstablished;
static int64_t nextConnectAt;
static int32_t retryDelay = CLIENT_FIRST_RETRY_S;
static ClientMessage_t received;

static pthread_t tickThread;
static atomic_bool isTicking;

static int Client_Callback(struct lws *socket, enum lws_callback_reasons reason,
                           void *user, void *in, size_t length);
static void *Client_TickThread(void *param);
static void Client_Connect(void);
static void Client_OnClosed(void);
static bool Client_Receive(struct lws *socket, const char *data, size_t length);
static bool Client_SendNext(struct lws *socket);
static void Client_ClearMessage(void);

/* libwebsockets keeps a pointer to this table as long as the context lives. */
static const struct lws_protocols clientProtocols[2] =
{
    { .name = CLIENT_PROTOCOL, .callback = Client_Callback },
    { .name = NULL, .callback = NULL }
};

bool Client_Initialize(const Config_t *config)
{
    bool isReady = false;
    struct lws_context_creation_info info;

    clientConfig = config;
    (void)memset(&info, 0, sizeof(info));
    info.port = CONTEXT_PORT_NO_LISTEN;
    info.protocols = clientProtocols;

    if (config->useTls)
    {
        info.options = LWS_SERVER_OPTION_DO_SSL_GLOBAL_INIT;
        info.client_ssl_ca_filepath = (config->caFile[0] != '\0') ? config->caFile : NULL;
    }

    clientContext = lws_create_context(&info);

    if (clientContext == NULL)
    {
        LOG_ERROR("[CLIENT] Cannot create the libwebsockets context");
    }
    else
    {
        atomic_store(&isTicking, true);
        isReady = (pthread_create(&tickThread, NULL, Client_TickThread, NULL) == 0);

        if (!isReady)
        {
            LOG_ERROR("[CLIENT] Cannot start the tick thread");
            lws_context_destroy(clientContext);
            clientContext = NULL;
        }
    }

    return isReady;
}

void Client_Process(void)
{
    if ((clientSocket == NULL) && (Clock_GetSeconds() >= nextConnectAt))
    {
        Client_Connect();
    }

    if (isEstablished)
    {
        (void)lws_callback_on_writable(clientSocket);
    }

    (void)lws_service(clientContext, 0);
}

void Client_Destroy(void)
{
    atomic_store(&isTicking, false);
    (void)pthread_join(tickThread, NULL);
    lws_context_destroy(clientContext);
    clientContext = NULL;
    Client_ClearMessage();
}

/* Since libwebsockets 3.2, lws_service() sleeps until something happens. This wakes it up. */
static void *Client_TickThread(void *param)
{
    const struct timespec tick = { .tv_sec = 0, .tv_nsec = CLIENT_TICK_NS };

    (void)param;

    while (atomic_load(&isTicking))
    {
        (void)nanosleep(&tick, NULL);
        lws_cancel_service(clientContext);
    }

    return NULL;
}

static void Client_Connect(void)
{
    struct lws_client_connect_info info;

    (void)memset(&info, 0, sizeof(info));
    info.context = clientContext;
    info.address = clientConfig->host;
    info.port = clientConfig->port;
    info.path = clientConfig->path;
    info.host = clientConfig->host;
    info.origin = clientConfig->host;
    info.protocol = CLIENT_PROTOCOL;
    info.local_protocol_name = CLIENT_PROTOCOL;
    info.ssl_connection = clientConfig->useTls ? (int)LCCSCF_USE_SSL : 0;
    info.pwsi = &clientSocket;

    LOG_INFO("[CLIENT] Connecting to %s:%u", clientConfig->host, (uint32_t)clientConfig->port);

    /* A failure can be reported here, through the callback, or both. */
    if ((lws_client_connect_via_info(&info) == NULL) && (Clock_GetSeconds() >= nextConnectAt))
    {
        Client_OnClosed();
    }
}

static int Client_Callback(struct lws *socket, enum lws_callback_reasons reason,
                           void *user, void *in, size_t length)
{
    bool isOk = true;

    (void)user;

    switch (reason)
    {
        case LWS_CALLBACK_CLIENT_ESTABLISHED:
            LOG_INFO("[CLIENT] Connected to the OCPP server");
            isEstablished = true;
            retryDelay = CLIENT_FIRST_RETRY_S;
            Ocpp_OnConnected();
            (void)lws_callback_on_writable(socket);
            break;
        case LWS_CALLBACK_CLIENT_RECEIVE:
            isOk = Client_Receive(socket, (const char *)in, length);
            break;
        case LWS_CALLBACK_CLIENT_WRITEABLE:
            isOk = Client_SendNext(socket);
            break;
        case LWS_CALLBACK_CLIENT_CONNECTION_ERROR:
            LOG_ERROR("[CLIENT] Connection failed: %s", (in != NULL) ? (const char *)in : "unknown reason");
            Client_OnClosed();
            break;
        case LWS_CALLBACK_CLIENT_CLOSED:
            LOG_ERROR("[CLIENT] Connection closed");
            Client_OnClosed();
            break;
        default:
            /* The other events are not needed. */
            break;
    }

    /* Any other value than 0 closes the connection. */
    return isOk ? 0 : -1;
}

static void Client_OnClosed(void)
{
    clientSocket = NULL;
    isEstablished = false;
    Client_ClearMessage();
    Ocpp_OnDisconnected();

    LOG_INFO("[CLIENT] Next attempt in %d s", retryDelay);
    nextConnectAt = Clock_GetSeconds() + retryDelay;
    retryDelay = ((retryDelay * 2) < CLIENT_LAST_RETRY_S) ? (retryDelay * 2) : CLIENT_LAST_RETRY_S;
}

/* One message can arrive in several parts. */
static bool Client_Receive(struct lws *socket, const char *data, size_t length)
{
    bool isOk = false;

    if ((received.length + length) > CLIENT_MAX_MESSAGE_SIZE)
    {
        LOG_ERROR("[CLIENT] Message too long, closing the connection");
    }
    else
    {
        char *text = realloc(received.text, received.length + length + 1U);

        if (text == NULL)
        {
            LOG_ERROR("[CLIENT] Out of memory");
        }
        else
        {
            (void)memcpy(&text[received.length], data, length);
            received.text = text;
            received.length += length;
            received.text[received.length] = '\0';
            isOk = true;

            if ((lws_is_final_fragment(socket) != 0) && (lws_remaining_packet_payload(socket) == 0U))
            {
                LOG_RX("[SERVER] %s", received.text);
                Ocpp_OnMessage(received.text);
                Client_ClearMessage();
            }
        }
    }

    return isOk;
}

static bool Client_SendNext(struct lws *socket)
{
    bool isOk = true;

    if (Ocpp_IsServerSilent())
    {
        LOG_ERROR("[CLIENT] The server does not answer, closing the connection");
        isOk = false;
    }
    else
    {
        char *frame = Ocpp_TakeFrame();

        if (frame != NULL)
        {
            const size_t length = strlen(frame);
            /* libwebsockets writes its header into the LWS_PRE bytes before the text. */
            uint8_t *buffer = malloc((size_t)LWS_PRE + length);

            isOk = false;

            if (buffer != NULL)
            {
                LOG_TX("[CLIENT] %s", frame);
                (void)memcpy(&buffer[LWS_PRE], frame, length);
                isOk = (lws_write(socket, &buffer[LWS_PRE], length, LWS_WRITE_TEXT) >= (int32_t)length);
                free(buffer);
            }
            free(frame);
            (void)lws_callback_on_writable(socket);
        }
    }

    return isOk;
}

static void Client_ClearMessage(void)
{
    free(received.text);
    received.text = NULL;
    received.length = 0U;
}
