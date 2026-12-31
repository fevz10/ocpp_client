# OCPP 1.6 behaviour

## What the client controls

The charge controller and wallboxHMI start and stop the charging. The client only sees the result on the CAN bus
and can ask the HMI for `RemoteStart` and `RemoteStop`. This has two consequences:

* A session that is not allowed (refused card, `Inoperative` connector, reserved for
  somebody else) is stopped right after its start. It
  cannot be prevented.
* When the HMI does not run, the client cannot stop a session. It tries again every 10 seconds.

## Transactions

* `StartTransaction` and `StopTransaction` stay on the disk until the server has answered. Meter values between
  them are kept in memory and written together with the next start or stop.
* A start that the server never confirms gets the `transactionId` -1, as the errata of OCPP 1.6 require.
* When `StopTransactionOnInvalidId` is `true` (default), a tag refused in the answer of StartTransaction ends the
  session. This also applies to `DefaultIdTag`: the server has to know it. With `false`, the session continues.
* Timestamps follow the clock of the server. The system clock is not changed.

## Reservation

A session started at the station uses `DefaultIdTag` unless `Use_Card_Id` is set. Without `Use_Card_Id`, only a
remote start with the right tag can use a reserved connector.

## Smart charging

Smart charging needs a station script that can limit the power, and `Max_Power_W` in `config.json`. The client
calculates the limit from the installed profiles and runs the script whenever it changes, also when no session is
running. Without a profile the limit is `Max_Power_W`. A script that fails is started again after 10 seconds.

* Amperes are converted with 230 V and the number of `Phases`.
* `minChargingRate` is not used.
* GetCompositeSchedule covers at most one week and 100 periods. `duration` in the answer tells how much it covers.
* When the limit is 0, a running session is reported as `SuspendedEVSE`. Most cars do not charge below 6 A for each
  phase, the script has to decide what to do then.
* When `StopTransactionOnInvalidId` is `false`, the limit is 0 for the rest of a transaction with a refused tag.

## Firmware update

The client downloads the file after `retrieveDate`, takes the connector out of service, waits for the end of a
running session and calls the station script with `install`. After a successful installation it reports `Installed`
and runs the script with `reset`.

**OCPP 1.6 does not protect the firmware.** Whoever controls the server or the download address decides what runs
on the station. The script has to verify a signature of the file and return an error if it is wrong.

## Diagnostics

The file contains the station data and the latest 500 log lines since the start of the client. It is added to the
`location` as a file name and sent with FTP or HTTP PUT. A `location` with a `?` is used as it is.

## Configuration keys

The server reads them with GetConfiguration and changes them with ChangeConfiguration. Changes survive a restart.

| Key | Default | |
| --- | ------- | - |
| `AllowOfflineTxForUnknownId` | `false` | |
| `AuthorizationCacheEnabled` | `true` | Up to 200 tags |
| `AuthorizeRemoteTxRequests` | `false` | |
| `ChargeProfileMaxStackLevel` | `10` | Read-only |
| `ChargingScheduleAllowedChargingRateUnit` | `Current,Power` | Read-only |
| `ChargingScheduleMaxPeriods` | `24` | Read-only |
| `ClockAlignedDataInterval` | `0` | Off |
| `ConnectionTimeOut` | `120` | |
| `ConnectorPhaseRotation` | `0.Unknown,1.Unknown` | |
| `GetConfigurationMaxKeys` | `100` | Read-only |
| `HeartbeatInterval` | `120` | Replaced by every accepted BootNotification |
| `LocalAuthListEnabled` | `true` | |
| `LocalAuthListMaxLength` | `1000` | Read-only |
| `LocalAuthorizeOffline` | `true` | |
| `LocalPreAuthorize` | `false` | |
| `MaxChargingProfilesInstalled` | `20` | Read-only |
| `MessageTimeout` | `30` | |
| `MeterValuesAlignedData` | `Energy.Active.Import.Register` | |
| `MeterValuesSampledData` | All five measurands | `Voltage`, `Current.Import`, `Power.Active.Import`, `Energy.Active.Import.Register`, `SoC` |
| `MeterValueSampleInterval` | `60` | |
| `NumberOfConnectors` | `1` | Read-only |
| `ReserveConnectorZeroSupported` | `false` | Read-only |
| `ResetRetries` | `1` | |
| `SendLocalListMaxLength` | `300` | Read-only |
| `StopTransactionMaxMeterValues` | `100` | Read-only |
| `StopTransactionOnEVSideDisconnect` | `true` | Read-only |
| `StopTransactionOnInvalidId` | `true` | |
| `StopTxnAlignedData`, `StopTxnSampledData` | Empty | |
| `SupportedFeatureProfiles` | | Read-only |
| `SupportedFileTransferProtocols` | `FTP,FTPS,HTTP,HTTPS` | Read-only |
| `TransactionMessageAttempts` | `10` | |
| `TransactionMessageRetryInterval` | `10` | |
| `UnlockConnectorOnEVSideDisconnect` | `false` | Read-only |
| `WebSocketPingInterval` | `0` | Used from the next connection on |

`AuthorizationKey` can be written, but is never reported.

## Station script

The client does not know how a certain station unlocks its connector or restarts. It runs the program named by
`Station_Script` in `config.json` with one of these arguments:

| Arguments | Task | Without the script |
| --------- | ---- | ------------------ |
| `unlock` | Unlock the connector | UnlockConnector is answered with `NotSupported` |
| `reset` | Restart the whole station | A hard reset is answered with `Rejected` |
| `limit <watts> <amperes>` | Limit the power. The current is meant for each phase | Smart charging is answered with the error `NotSupported` |
| `install <file>` | Check and install the firmware | UpdateFirmware is answered with the error `NotSupported` |

The exit code 0 means success. The script is stopped after 20 seconds
(`install`: 30 minutes) and must not run in the background.

```sh
#!/bin/sh
case "$1" in
    unlock) exit 1 ;;           # Add the command for the connector lock here.
    reset)  /sbin/reboot ;;
    limit)  exit 1 ;;           # Pass $2 (W) or $3 (A) to the charge controller. 0 pauses the charging.
    install) exit 1 ;;          # Verify the signature of "$2" first, then install it.
    *)      exit 1 ;;
esac
```
