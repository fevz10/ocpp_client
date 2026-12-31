# ocpp_client
ocpp_client is a software that works compatible with OCPP 1.6j servers, developed using **libwebsocket** and **cJSON** library dependencies.

## Implemented Messages

All profiles of OCPP 1.6 are implemented: Core, FirmwareManagement, LocalAuthListManagement, RemoteTrigger,
Reservation and SmartCharging.

| Message | Direction | Notes |
| ------- | --------- | ----- |
| Authorize | Client to server | For cards when `Use_Card_Id` is set, and for remote starts when `AuthorizeRemoteTxRequests` is set |
| BootNotification | Client to server | Always sent first. `Pending` and `Rejected` are repeated after `interval` |
| Heartbeat | Client to server | After `HeartbeatInterval` seconds without another message |
| MeterValues | Client to server | Sampled and clock-aligned values |
| StartTransaction, StopTransaction | Client to server | Kept on the disk until the server has answered |
| StatusNotification | Client to server | For connector 0 (the station) and connector 1 |
| ChangeAvailability | Server to client | Survives a restart |
| ChangeConfiguration, GetConfiguration | Server to client | See [docs/OCPP.md](docs/OCPP.md) for the keys |
| ClearCache | Server to client | |
| DataTransfer | Server to client | Answered with `UnknownVendorId`, no vendor messages are defined |
| RemoteStartTransaction | Server to client | Rejected when wallboxHMI is not listening |
| RemoteStopTransaction | Server to client | Checks the `transactionId` |
| Reset | Server to client | `Soft` restarts the client, `Hard` needs the station script |
| UnlockConnector | Server to client | `NotSupported` without the station script |
| GetLocalListVersion, SendLocalList | Server to client | Up to 1000 tags, 300 in one message |
| ReserveNow, CancelReservation | Server to client | Survive a restart. Connector 0 cannot be reserved |
| UpdateFirmware, FirmwareStatusNotification | Both | Needs the station script |
| GetDiagnostics, DiagnosticsStatusNotification | Both | Uploads the latest log lines |
| TriggerMessage | Server to client | `BootNotification` is rejected after the server has accepted the station |
| SetChargingProfile, ClearChargingProfile, GetCompositeSchedule | Server to client | Need the station script and `Max_Power_W` |

Every other request is answered with `NotImplemented`. [docs/OCPP.md](docs/OCPP.md) describes the behaviour and
its limits.

## Structure

| File | Task |
| ---- | ---- |
| `src/CAN.c` | Reads the charge controller from `can0` |
| `src/Evse.c` | Latest state of the charge controller and the card reader |
| `src/Session.c` | Follows a charging session, decides who may charge |
| `src/Meter.c` | When meter values are taken |
| `src/Auth.c` | Authorization by the server, the local list or the cache |
| `src/Connector.c` | Availability and reservation of the connector |
| `src/Charging.c`, `src/Profile.c` | Charging profiles and the power limit |
| `src/Ocpp.c` | Queues, requests to the server and their answers |
| `src/Calls.c` | Checks and carries out the requests of the server |
| `src/Payload.c` | Content of the OCPP messages |
| `src/Settings.c` | OCPP configuration keys |
| `src/Station.c` | Reset and unlock through the station script |
| `src/Firmware.c` | Firmware update |
| `src/Diagnostics.c`, `src/Log.c` | Upload of the latest log lines |
| `src/Transfer.c` | Down- and upload with curl |
| `src/Process.c` | Runs other programs |
| `src/Client.c` | WebSocket connection |
| `src/Hmi.c` | Commands for [wallboxHMI](https://github.com/fevz10/wallboxHMI) through `/tmp/myfifo`, and the status for its screen in `/tmp/ocpp_status` |
| `src/Storage.c` | Open transaction in `/root/transaction_id.txt`, everything else in `/root/ocpp_state/` |

## Usage

### Prerequisites

 * libwebsockets 4 with its CMake files, and OpenSSL
 * CMake 3.10+
 * The program `curl` on the station, for firmware updates and diagnostics
 * A CAN interface named `can0`

On Debian and Ubuntu: `sudo apt install cmake gcc libwebsockets-dev libssl-dev libcap-dev`

### Building The Project

```bash
git clone https://github.com/fevz10/ocpp_client.git
cd ocpp_client
cmake -S . -B build
cmake --build build
sudo cmake --install build
```

### Configuration

The client reads `config.json` from the directory it is started in. Do not commit the values of a real station.

| Key | Required | Meaning |
| --- | -------- | ------- |
| `OCPP_Server_Host`, `OCPP_Server_Port` | Yes | Address of the server |
| `OCPP_Server_Path` | Yes | Path up to the charge point id, for example `/ocpp/` |
| `CP_ID` | Yes | Charge point id, added to the path |
| `ChargePointVendor`, `ChargePointModel` | Yes | Sent in BootNotification |
| `Serial_Number`, `Firmware_Version` | No | Sent in BootNotification |
| `DefaultIdTag` | No | Tag of sessions started at the station. Default: `38` |
| `Use_Card_Id` | No | `true` authorizes the RFID card (CAN message 0x001) and uses its id. Default: `false` |
| `Use_TLS` | No | `true` connects with `wss://`. Default: `false` |
| `AuthorizationKey` | No | 40 hexadecimal digits for HTTP Basic authentication. The server can replace it |
| `Station_Script` | No | Path of a script that controls the hardware, see [docs/OCPP.md](docs/OCPP.md) |
| `Max_Power_W` | No | Highest power of the station. Switches on smart charging, the script has to support `limit` |
| `Phases` | No | `1` or `3`, to convert between watts and amperes. Default: `3` |
| `CA_File` | No | Certificate authority of the server, if the system does not know it |

### Run The Project

```bash
ocpp_client
```

## Tests

The tests run the client against a small OCPP server. They need no CAN hardware.

```bash
sudo apt install python3-websockets curl
cmake -S . -B build-test -DOCPP_CLIENT_BUILD_TESTS=ON -DOCPP_CLIENT_SANITIZE=ON
cmake --build build-test
ctest --test-dir build-test --output-on-failure
```

With `OCPP_SCHEMAS=<folder>` every message is also checked against the JSON schemas of OCPP 1.6. They are part of
the specification of the Open Charge Alliance and of the Python package `ocpp` (folder `ocpp/v16/schemas`).

The code follows MISRA C:2012 where that is possible on Linux. See [docs/MISRA.md](docs/MISRA.md).

### TODO

- [ ] Adding multiple plugs
- [ ] OCPP 2.0.1 Integration
