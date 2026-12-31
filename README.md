# ocpp_client
ocpp_client is a software that works compatible with OCPP 1.6j servers, developed using **libwebsocket** and **cJSON** library dependencies.

## Implemented Messages

| Message | Direction | Notes |
| ------- | --------- | ----- |
| BootNotification | Client to server | Always sent first. `Pending` and `Rejected` are repeated after `interval` |
| Heartbeat | Client to server | Uses the `interval` of the BootNotification answer |
| StatusNotification | Client to server | |
| StartTransaction | Client to server | |
| MeterValues | Client to server | Every 10 s in the first minute, then every 60 s |
| StopTransaction | Client to server | |
| RemoteStartTransaction | Server to client | Rejected when wallboxHMI is not listening |
| RemoteStopTransaction | Server to client | Checks the `transactionId` |

Every other request of the server is answered with `NotImplemented`. The rest of the OCPP 1.6 Core profile
(Authorize, ChangeAvailability, ChangeConfiguration, ClearCache, DataTransfer, GetConfiguration, Reset and
UnlockConnector) is still missing.

Messages of a session are kept in memory while the connection is down and sent afterwards. They are lost if the
client stops during that time. Only the number of the open transaction is stored on disk.

## Structure

| File | Task |
| ---- | ---- |
| `src/CAN.c` | Reads the charge controller from `can0` |
| `src/Evse.c` | Latest state of the charge controller |
| `src/Session.c` | Follows a charging session |
| `src/Ocpp.c` | Queue, answers and requests of the server |
| `src/Payload.c` | Content of the OCPP messages |
| `src/Client.c` | WebSocket connection |
| `src/Hmi.c` | Commands for [wallboxHMI](https://github.com/fevz10/wallboxHMI) through `/tmp/myfifo` |
| `src/Storage.c` | Open transaction in `/root/transaction_id.txt` |

## Usage

### Prerequisites

 * libwebsockets 4 with its CMake files, and OpenSSL
 * CMake 3.10+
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
| `DefaultIdTag` | No | Tag of sessions started at the station. Default: `38` |
| `Use_TLS` | No | `true` connects with `wss://`. Default: `false` |
| `CA_File` | No | Certificate authority of the server, if the system does not know it |

### Run The Project

```bash
ocpp_client
```

## Tests

The tests run the client against a small OCPP server. They need no CAN hardware.

```bash
sudo apt install python3-websockets
cmake -S . -B build-test -DOCPP_CLIENT_BUILD_TESTS=ON -DOCPP_CLIENT_SANITIZE=ON
cmake --build build-test
ctest --test-dir build-test --output-on-failure
```

The code follows MISRA C:2012 where that is possible on Linux. See [docs/MISRA.md](docs/MISRA.md).

### TODO

- [ ] Adding multiple plugs
- [ ] Reservation Operation
- [ ] Update Firmware Operation
- [ ] Diagnostic Operation
- [ ] OCPP 2.0.1 Integration
