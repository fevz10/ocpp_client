<div align="center">

# ocpp_client

**OCPP 1.6J client for EV charging stations, written in C for embedded Linux**

[![Build](https://github.com/fevz10/ocpp_client/actions/workflows/build.yml/badge.svg?branch=main)](https://github.com/fevz10/ocpp_client/actions/workflows/build.yml)
[![License: GPL v3](https://img.shields.io/badge/license-GPLv3-blue.svg)](LICENSE)
![C11](https://img.shields.io/badge/C-11-00599C?logo=c&logoColor=white)
![OCPP 1.6J](https://img.shields.io/badge/OCPP-1.6J-2EA44F)

[Features](#features) · [Getting started](#getting-started) · [Configuration](#configuration) · [Supported messages](#supported-messages) · [Testing](#testing) · [Documentation](#documentation)

</div>

ocpp_client connects a charging station with one connector to an OCPP 1.6J server. It reads the charge controller and
the RFID reader over CAN, reports sessions and meter values, and carries out the requests of the server. It is built on
[libwebsockets](https://libwebsockets.org/) and [cJSON](https://github.com/DaveGamble/cJSON).

The client does not send CAN messages. It needs [wallboxHMI](https://github.com/fevz10/wallboxHMI), the touchscreen
interface of the station, to start and stop a session.

## Features

- **All OCPP 1.6 profiles:** Core, FirmwareManagement, LocalAuthListManagement, RemoteTrigger, Reservation and
  SmartCharging. See [the limits](docs/OCPP.md).
- **Works through interruptions:** the client reconnects by itself, and the start and stop of a transaction stay on the
  disk until the server has answered.
- **Offline authorization** with the local list and the authorization cache.
- **Secure connection** with TLS and HTTP Basic authentication, both optional.
- **Adaptable hardware control:** a [station script](docs/OCPP.md#station-script) unlocks the connector, resets the
  station, limits the power and installs firmware.
- **Tested without hardware:** integration tests with a simulated CAN bus, sanitizers and a MISRA C:2012 check.

## How it works

```mermaid
flowchart LR
    Server["OCPP 1.6J server"] <-->|"WebSocket<br/>ws:// or wss://"| Client["ocpp_client"]
    Controller["Charge controller"] -->|"CAN (can0)"| Client
    Reader["RFID reader"] -->|"CAN (can0)"| Client
    Client -->|"/tmp/myfifo<br/>/tmp/ocpp_status"| HMI["wallboxHMI"]
    HMI -->|"CAN<br/>start / stop"| Controller
    Client -->|runs| Script["Station script<br/>(optional)"]
```

## Getting started

### Requirements

- Linux with a SocketCAN interface named `can0`
- CMake 3.10 or newer and a C11 compiler
- libwebsockets 4 with its CMake files, and OpenSSL
- `curl` on the station, for firmware updates and diagnostics
- [wallboxHMI](https://github.com/fevz10/wallboxHMI) on the same station. Update both programs together.

On Debian and Ubuntu:

```bash
sudo apt update
sudo apt install cmake gcc libwebsockets-dev libssl-dev libcap-dev curl
```

### Build and install

```bash
git clone https://github.com/fevz10/ocpp_client.git
cd ocpp_client
cmake -S . -B build
cmake --build build
sudo cmake --install build
```

### Run

1. Copy [`config.json`](config.json) to `/root/config.json` and replace the placeholders.
2. Bring up `can0` with the bit rate of your charge controller.
3. Start wallboxHMI, then start the client as root in the directory of the configuration:

```bash
cd /root
ocpp_client
```

The client runs in the foreground and stops with `Ctrl+C`. It keeps its state in `/root/ocpp_state/` and
`/root/transaction_id.txt`.

[`start_ocpp.sh`](start_ocpp.sh) is a simple example of a script that restarts the client when it has ended. It expects
the program as `/root/ocpp_client_cs`, so adjust the path to your installation.

## Configuration

The client reads `config.json` from the directory it is started in. wallboxHMI uses the same file as
`/root/config.json` and needs [some more keys](https://github.com/fevz10/wallboxHMI#configuration).

```json
{
    "OCPP_Server_Host": "ocpp.example.com",
    "OCPP_Server_Port": 443,
    "OCPP_Server_Path": "/ocpp/",
    "CP_ID": "CP001",
    "ChargePointVendor": "Example Vendor",
    "ChargePointModel": "Example Model",
    "Use_TLS": true,
    "Use_Card_Id": true
}
```

With this example, the client connects to `wss://ocpp.example.com:443/ocpp/CP001`.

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

The server can also change the standard configuration keys of OCPP, such as `HeartbeatInterval`.
[docs/OCPP.md](docs/OCPP.md#configuration-keys) lists them with their defaults.

### Security

- Set `Use_TLS` to `true` in production. Without it, all messages and the `AuthorizationKey` are sent unencrypted.
- Do not commit the configuration of a real station, and let only root read it.
- OCPP 1.6 does not protect firmware files. The station script has to
  [verify their signature](docs/OCPP.md#firmware-update).

## Supported messages

<details>
<summary><b>Show all messages</b></summary>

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

</details>

Every other request is answered with `NotImplemented`. [docs/OCPP.md](docs/OCPP.md) describes the behaviour and
its limits.

> [!NOTE]
> Unlocking the connector, hard resets, smart charging and firmware updates need a station script for your hardware.
> The repository contains only a [template](docs/OCPP.md#station-script).

## Testing

The integration tests run the client against a small OCPP server and simulate the CAN bus:

```bash
sudo apt install python3 python3-websockets curl
cmake -S . -B build-test -DOCPP_CLIENT_BUILD_TESTS=ON -DOCPP_CLIENT_SANITIZE=ON
cmake --build build-test
ctest --test-dir build-test --output-on-failure
```

With `OCPP_SCHEMAS=<folder>`, every message is also checked against the JSON schemas of OCPP 1.6. This needs
`python3-jsonschema`. The schemas are part of the specification of the Open Charge Alliance and of the Python package
[`ocpp`](https://pypi.org/project/ocpp/) (folder `ocpp/v16/schemas`).

The MISRA check needs `cppcheck`:

```bash
./tools/check_misra.sh
```

GitHub Actions runs the build, the tests and the MISRA check on every pull request and every push to `main`.

The tests do not replace a trial on the real station. Check the client with your charge controller and your server
before you put it into operation.

## Project structure

<details>
<summary><b>Show the source files</b></summary>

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

</details>

## Documentation

| Document | Content |
| -------- | ------- |
| [docs/OCPP.md](docs/OCPP.md) | Behaviour, limits, configuration keys and station script |
| [docs/MISRA.md](docs/MISRA.md) | MISRA C:2012 check and accepted deviations. This is a guideline, not a claim of compliance |

## Roadmap

- [ ] Support for more than one connector
- [ ] OCPP 2.0.1

## Contributing

Bug reports and suggestions are welcome as [issues](https://github.com/fevz10/ocpp_client/issues). For a pull request,
please keep the tests and the MISRA check green, and add a test for new behaviour.

## License

ocpp_client is licensed under the [GNU General Public License v3.0](LICENSE). The included cJSON is licensed under the
MIT License.
