"""Runs ocpp_client_sim against a small OCPP 1.6J server.

Usage: test_client.py <path of ocpp_client_sim>
Needs the "websockets" package (Debian/Ubuntu: python3-websockets). When OCPP_SCHEMAS names the folder
with the JSON schemas of OCPP 1.6, every message is checked against them ("jsonschema" package).
"""

import asyncio
import base64
import datetime
import decimal
import json
import os
import signal
import sys
import tempfile
import unittest
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
from threading import Thread

import websockets

CLIENT = ""
CHARGING = 14
SCHEMAS = os.environ.get("OCPP_SCHEMAS", "")


def check_schema(name, payload):
    if SCHEMAS:
        import jsonschema
        with open(os.path.join(SCHEMAS, name + ".json"), encoding="utf-8-sig") as file:
            # Decimal numbers, because 10.1 is no multiple of 0.1 in binary.
            jsonschema.validate(json.loads(json.dumps(payload), parse_float=decimal.Decimal),
                                json.load(file, parse_float=decimal.Decimal))


def time_text(seconds=0):
    """The time in some seconds from now, as OCPP writes it."""
    time = datetime.datetime.now(datetime.timezone.utc) + datetime.timedelta(seconds=seconds)
    return time.strftime("%Y-%m-%dT%H:%M:%SZ")


def parse_time(text):
    return datetime.datetime.fromisoformat(text.replace("Z", "+00:00"))


class Server:
    def __init__(self):
        self.calls = []             # (message id, action, payload)
        self.answers = []           # CALLRESULT and CALLERROR messages of the client
        self.connections = 0
        self.socket = None
        self.muted = set()          # actions that get no answer
        self.boot_answers = []      # used first, then "Accepted"
        self.tags = {}              # idTag -> idTagInfo, all others are accepted
        self.refused = set()        # actions that are answered with a CALLERROR
        self.next_id = 0
        self.sent = {}              # message id -> action
        self.problems = []          # messages that do not follow the schema
        self.headers = None
        self.interval = 60
        self.pending_interval = 1
        self.server = None
        self.port = 0

    async def start(self):
        self.server = await websockets.serve(
            self.handle, "127.0.0.1", self.port, subprotocols=["ocpp1.6"])
        self.port = self.server.sockets[0].getsockname()[1]

    async def stop(self):
        if self.socket is not None:
            await self.socket.close()
        self.server.close()
        await self.server.wait_closed()

    async def handle(self, socket, *_):
        self.connections += 1
        self.socket = socket
        request = getattr(socket, "request", None)
        self.headers = request.headers if request is not None else socket.request_headers
        try:
            async for text in socket:
                message = json.loads(text)
                if message[0] != 2:
                    if message[0] == 3:
                        self.check(self.sent[message[1]] + "Response", message[2])
                    self.answers.append(message)
                    continue
                self.check(message[2], message[3])
                self.calls.append((message[1], message[2], message[3]))
                if message[2] in self.refused:
                    await socket.send(json.dumps([4, message[1], "InternalError", "", {}]))
                elif message[2] not in self.muted:
                    await socket.send(json.dumps([3, message[1], self.result(message[2], message[3])]))
        except websockets.ConnectionClosed:
            pass

    def check(self, name, payload):
        try:
            check_schema(name, payload)
        except Exception as error:  # reported at the end of the test
            self.problems.append(f"{name}: {error}")

    def result(self, action, payload):
        if action == "BootNotification":
            status = self.boot_answers.pop(0) if self.boot_answers else "Accepted"
            interval = self.interval if status == "Accepted" else self.pending_interval
            return {"status": status, "interval": interval, "currentTime": time_text()}
        if action == "StartTransaction":
            return {"transactionId": 42, "idTagInfo": self.tag_info(payload["idTag"])}
        if action == "Authorize":
            return {"idTagInfo": self.tag_info(payload["idTag"])}
        if action == "Heartbeat":
            return {"currentTime": time_text()}
        return {}

    def tag_info(self, tag):
        return self.tags.get(tag, {"status": "Accepted"})

    async def call(self, message_id, action, payload):
        self.sent[message_id] = action
        await self.socket.send(json.dumps([2, message_id, action, payload]))

    async def request(self, action, payload=None):
        """Sends a request and returns the payload of the answer, or the error code."""
        self.next_id += 1
        message_id = f"server-{self.next_id}"
        await self.call(message_id, action, payload or {})
        await until(lambda: any(answer[1] == message_id for answer in self.answers))
        return next(answer[2] for answer in self.answers if answer[1] == message_id)

    async def status_of(self, action, payload=None):
        answer = await self.request(action, payload)
        return answer["status"] if isinstance(answer, dict) else answer

    async def configure(self, key, value):
        return await self.status_of("ChangeConfiguration", {"key": key, "value": value})

    def payloads(self, action):
        return [payload for _, name, payload in self.calls if name == action]

    def statuses(self):
        return [payload["status"] for payload in self.payloads("StatusNotification") if payload["connectorId"] == 1]


async def until(condition, timeout=15):
    end = asyncio.get_running_loop().time() + timeout
    while not condition():
        if asyncio.get_running_loop().time() > end:
            raise AssertionError("timed out")
        await asyncio.sleep(0.05)


class FileServer(BaseHTTPRequestHandler):
    """Serves the firmware and takes the diagnostics."""
    files = {}
    failures = 0

    def do_GET(self):
        if type(self).failures > 0 or self.path not in self.files:
            type(self).failures -= 1
            self.send_error(404)
            return
        self.send_response(200)
        self.send_header("Content-Length", str(len(self.files[self.path])))
        self.end_headers()
        self.wfile.write(self.files[self.path])

    def do_PUT(self):
        self.files[self.path] = self.rfile.read(int(self.headers["Content-Length"]))
        self.send_response(201)
        self.send_header("Content-Length", "0")
        self.end_headers()

    def log_message(self, *_):
        pass


class ClientTest(unittest.IsolatedAsyncioTestCase):
    async def asyncSetUp(self):
        self.folder = tempfile.TemporaryDirectory()
        self.server = Server()
        await self.server.start()
        self.client = None
        os.mkfifo(self.path("hmi_fifo"))
        os.mkdir(self.path("state"))
        # Short times, so that the tests do not take long.
        self.write_state("settings.json", {"MessageTimeout": "2", "TransactionMessageRetryInterval": "1",
                                           "ConnectionTimeOut": "2"})
        self.hmi = os.open(self.path("hmi_fifo"), os.O_RDONLY | os.O_NONBLOCK)

    async def asyncTearDown(self):
        os.close(self.hmi)
        await self.stop_client()
        await self.server.stop()
        self.folder.cleanup()
        self.assertEqual(self.server.problems, [])

    def path(self, name):
        return os.path.join(self.folder.name, name)

    def write_state(self, name, content):
        with open(self.path(os.path.join("state", name)), "w", encoding="utf-8") as file:
            json.dump(content, file)

    def write_script(self):
        """A station script that writes its arguments to a file. It fails when script_fails exists."""
        with open(self.path("station.sh"), "w", encoding="utf-8") as file:
            file.write('#!/bin/sh\necho "$@" >> script.log\n[ ! -e script_fails ]\n')
        os.chmod(self.path("station.sh"), 0o755)
        return {"Station_Script": "./station.sh"}

    def script_calls(self):
        try:
            with open(self.path("script.log"), encoding="utf-8") as file:
                return file.read().splitlines()
        except FileNotFoundError:
            return []

    def hmi_commands(self):
        try:
            return os.read(self.hmi, 1000).decode().split("\0")[:-1]
        except BlockingIOError:
            return []

    def write_config(self, **changes):
        config = {
            "OCPP_Server_Host": "127.0.0.1", "OCPP_Server_Port": self.server.port,
            "OCPP_Server_Path": "/ocpp/", "CP_ID": "TEST",
            "ChargePointVendor": "Vendor", "ChargePointModel": "Model"}
        config.update(changes)
        with open(self.path("config.json"), "w", encoding="utf-8") as file:
            json.dump({key: value for key, value in config.items() if value is not None}, file)

    async def start_client(self, **config):
        self.write_config(**config)
        with open(self.path("client.log"), "ab") as log:
            self.client = await asyncio.create_subprocess_exec(
                CLIENT, cwd=self.folder.name, stdin=asyncio.subprocess.PIPE, stdout=log, stderr=log)

    async def stop_client(self):
        """Every test ends with a clean exit, so a crash or a leak fails the test."""
        if self.client is not None and self.client.returncode is None:
            self.client.stdin.close()
            self.client.send_signal(signal.SIGTERM)
            await asyncio.wait_for(self.client.wait(), 10)
        if self.client is not None:
            with open(self.path("client.log"), encoding="utf-8", errors="replace") as log:
                self.assertEqual(self.client.returncode, 0, log.read()[-4000:])

    async def evse(self, charge, plug, energy=0.0):
        self.client.stdin.write(f"{charge} {plug} {energy}\n".encode())
        await self.client.stdin.drain()

    async def card(self, tag):
        self.client.stdin.write(f"card {tag}\n".encode())
        await self.client.stdin.drain()

    async def connect(self, **config):
        await self.start_client(**config)
        await self.evse(0, 1)
        await until(lambda: "Available" in self.server.statuses())

    async def start_session(self):
        await self.evse(6, 2)
        await until(lambda: "Preparing" in self.server.statuses())
        await self.evse(CHARGING, 3)
        await until(lambda: self.server.payloads("MeterValues"))

    async def stop_session(self, energy=1.0):
        count = len(self.server.payloads("StopTransaction"))
        await self.evse(5, 2, energy)
        await until(lambda: len(self.server.payloads("StopTransaction")) > count)
        return self.server.payloads("StopTransaction")[-1]

    async def test_boot_comes_first_and_interval_is_used(self):
        self.server.interval = 1
        await self.connect()
        await until(lambda: len(self.server.payloads("Heartbeat")) >= 2)
        self.assertEqual(self.server.calls[0][1], "BootNotification")
        self.assertEqual(self.server.payloads("Heartbeat")[0], {})
        ids = [call[0] for call in self.server.calls]
        self.assertEqual(len(ids), len(set(ids)))

    async def test_waits_until_the_server_accepts(self):
        self.server.boot_answers = ["Pending", "Rejected"]
        await self.connect()
        self.assertEqual([call[1] for call in self.server.calls[:5]],
                         ["BootNotification"] * 3 + ["StatusNotification"] * 2)

    async def test_session(self):
        await self.connect()
        await self.start_session()
        await self.evse(5, 2, 12.3)
        await until(lambda: self.server.payloads("StopTransaction"))
        await self.evse(0, 1)
        await until(lambda: self.server.statuses().count("Available") == 2)
        await asyncio.sleep(0.5)

        start, = self.server.payloads("StartTransaction")
        stop, = self.server.payloads("StopTransaction")
        meter = self.server.payloads("MeterValues")[0]
        self.assertEqual((start["idTag"], start["meterStart"]), ("38", 0))
        self.assertEqual(meter["transactionId"], 42)
        for sample in meter["meterValue"][0]["sampledValue"]:
            self.assertEqual(sample["value"], sample["value"].strip())
        self.assertEqual((stop["transactionId"], stop["meterStop"]), (42, 12300))
        self.assertNotIn("connectorId", stop)
        self.assertEqual(self.server.statuses(),
                         ["Available", "Preparing", "Charging", "Finishing", "Available"])
        with open(self.path("transaction_id.txt"), encoding="ascii") as file:
            self.assertEqual(file.read(), "0")

    async def test_session_while_the_server_is_away(self):
        await self.connect()
        await self.server.stop()
        await self.evse(6, 2)
        await asyncio.sleep(0.5)
        await self.evse(CHARGING, 3)
        await asyncio.sleep(0.5)
        await self.evse(5, 2, 7.5)
        await asyncio.sleep(0.5)
        await self.server.start()
        await until(lambda: self.server.payloads("StopTransaction"), 30)
        names = [call[1] for call in self.server.calls]
        self.assertLess(names.index("StartTransaction"), names.index("StopTransaction"))
        self.assertEqual(self.server.payloads("StopTransaction")[0]["transactionId"], 42)

    async def test_open_transaction_is_closed_after_a_restart(self):
        with open(self.path("transaction_id.txt"), "w", encoding="ascii") as file:
            file.write("7")
        await self.start_client()
        await self.evse(0, 1, 3.0)
        await until(lambda: self.server.payloads("StopTransaction"))
        self.assertEqual(self.server.payloads("StopTransaction")[0]["transactionId"], 7)

    async def test_reconnects(self):
        await self.connect()
        for count in (2, 3):
            await self.server.socket.close()
            await until(lambda: self.server.connections == count)
        await self.evse(6, 2)
        await until(lambda: "Preparing" in self.server.statuses())
        self.assertEqual(len(self.server.payloads("BootNotification")), 1)

    async def test_reconnects_when_the_server_stops_answering(self):
        self.server.interval = 1
        await self.connect()
        self.server.muted = {"Heartbeat"}
        await until(lambda: self.server.connections >= 2, 20)

    async def test_unanswered_request_is_sent_again_with_the_same_id(self):
        self.server.muted = {"StartTransaction"}
        await self.connect()
        await self.evse(CHARGING, 3)
        await until(lambda: len(self.server.payloads("StartTransaction")) == 2)
        ids = {call[0] for call in self.server.calls if call[1] == "StartTransaction"}
        self.assertEqual(len(ids), 1)
        self.server.muted = set()
        await until(lambda: self.server.payloads("MeterValues"), 20)

    async def test_long_message(self):
        await self.connect()
        await self.server.call("long", "DataTransfer", {"vendorId": "x", "data": "A" * 20000})
        await until(lambda: self.server.answers)
        self.assertEqual(self.server.answers[0], [3, "long", {"status": "UnknownVendorId"}])
        await self.server.call("huge", "DataTransfer", {"vendorId": "x", "data": "A" * 200000})
        await until(lambda: self.server.connections == 2)

    async def test_invalid_messages(self):
        await self.connect()
        for text in ("", "x", "{}", "[]", "[2]", "[2,1,2,3]", '[2,"a"]', '[3,"unknown",{}]', '["a","b","c"]'):
            await self.server.socket.send(text)
        self.assertEqual(await self.server.request("Unknown"), "NotImplemented")
        for action, payload, error in (
                ("Reset", {}, "OccurenceConstraintViolation"), ("Reset", {"type": "Warm"}, "PropertyConstraintViolation"),
                ("Reset", {"type": 1}, "TypeConstraintViolation"), ("Reset", [1], "FormationViolation"),
                ("RemoteStartTransaction", {"idTag": "A" * 21}, "PropertyConstraintViolation"),
                ("RemoteStopTransaction", {"transactionId": 1.5}, "TypeConstraintViolation")):
            self.assertEqual(await self.server.request(action, payload), error, (action, payload))

    async def test_remote_start_and_stop(self):
        await self.connect()
        await self.server.call("1", "RemoteStartTransaction", {"idTag": "CARD1"})
        await until(lambda: len(self.server.answers) == 1)
        self.assertEqual(os.read(self.hmi, 100), b"RemoteStart\0")
        await self.evse(CHARGING, 3)
        await until(lambda: self.server.payloads("MeterValues"))
        self.assertEqual(self.server.payloads("StartTransaction")[0]["idTag"], "CARD1")

        await self.server.call("2", "RemoteStopTransaction", {"transactionId": 41})
        await self.server.call("3", "RemoteStopTransaction", {"transactionId": 42})
        await until(lambda: len(self.server.answers) == 3)
        self.assertEqual([answer[2]["status"] for answer in self.server.answers],
                         ["Accepted", "Rejected", "Accepted"])
        self.assertEqual(os.read(self.hmi, 100), b"RemoteStop\0")

    async def test_tag_of_an_unused_remote_start_is_forgotten(self):
        await self.connect()
        await self.server.call("1", "RemoteStartTransaction", {"idTag": "CARD1"})
        await until(lambda: self.server.statuses() == ["Available", "Preparing", "Available"])
        await self.evse(CHARGING, 3)
        await until(lambda: self.server.payloads("StartTransaction"))
        self.assertEqual(self.server.payloads("StartTransaction")[0]["idTag"], "38")

    async def test_remote_start_without_hmi_is_rejected(self):
        await self.connect()
        os.close(self.hmi)
        try:
            await self.server.call("1", "RemoteStartTransaction", {"idTag": "CARD1"})
            await until(lambda: self.server.answers)
            self.assertEqual(self.server.answers[0], [3, "1", {"status": "Rejected"}])
        finally:
            self.hmi = os.open(self.path("hmi_fifo"), os.O_RDONLY | os.O_NONBLOCK)

    async def test_requests_while_the_registration_is_pending(self):
        self.server.boot_answers = ["Pending"] * 100
        await self.start_client()
        await self.evse(0, 1)
        await until(lambda: self.server.calls)
        self.assertEqual(await self.server.configure("MeterValueSampleInterval", "30"), "Accepted")
        self.assertEqual(await self.server.status_of("RemoteStartTransaction", {"idTag": "A"}), "Rejected")
        self.server.boot_answers = ["Rejected"] * 100
        await until(lambda: len(self.server.boot_answers) < 100)
        await asyncio.sleep(0.2)
        await self.server.call("ignored", "GetConfiguration", {})
        await asyncio.sleep(0.5)
        self.assertNotIn("ignored", [answer[1] for answer in self.server.answers])
        self.assertEqual({call[1] for call in self.server.calls}, {"BootNotification"})

    async def test_configuration(self):
        await self.connect()
        everything = await self.server.request("GetConfiguration")
        keys = {item["key"]: item for item in everything["configurationKey"]}
        for key in ("AuthorizeRemoteTxRequests", "ClockAlignedDataInterval", "ConnectionTimeOut",
                    "ConnectorPhaseRotation", "GetConfigurationMaxKeys", "HeartbeatInterval",
                    "LocalAuthorizeOffline", "LocalPreAuthorize", "MeterValuesAlignedData",
                    "MeterValuesSampledData", "MeterValueSampleInterval", "NumberOfConnectors", "ResetRetries",
                    "StopTransactionOnEVSideDisconnect", "StopTransactionOnInvalidId", "StopTxnAlignedData",
                    "StopTxnSampledData", "SupportedFeatureProfiles", "TransactionMessageAttempts",
                    "TransactionMessageRetryInterval", "UnlockConnectorOnEVSideDisconnect"):
            self.assertIn(key, keys)
        self.assertTrue(keys["NumberOfConnectors"]["readonly"])

        some = await self.server.request("GetConfiguration", {"key": ["heartbeatinterval", "Nonsense"]})
        self.assertEqual(some, {"configurationKey": [{"key": "HeartbeatInterval", "readonly": False, "value": "60"}],
                                "unknownKey": ["Nonsense"]})

        for key, value, status in (
                ("HeartbeatInterval", "300", "Accepted"), ("HeartbeatInterval", "-1", "Rejected"),
                ("HeartbeatInterval", "12x", "Rejected"), ("HeartbeatInterval", "99999999999999999999", "Rejected"),
                ("NumberOfConnectors", "2", "Rejected"), ("Nonsense", "1", "NotSupported"),
                ("LocalPreAuthorize", "yes", "Rejected"), ("LocalPreAuthorize", "TRUE", "Accepted"),
                ("MeterValuesSampledData", "SoC,Voltage", "Accepted"), ("MeterValuesSampledData", "", "Accepted"),
                ("MeterValuesSampledData", "SoC,Temperature", "Rejected"), ("StopTxnSampledData", "SoC,", "Rejected"),
                ("ConnectorPhaseRotation", "0.RST,1.RST", "Accepted"), ("ConnectorPhaseRotation", "1.XYZ", "Rejected"),
                ("WebSocketPingInterval", "1", "RebootRequired"), ("AuthorizationKey", "secret", "Rejected")):
            self.assertEqual(await self.server.configure(key, value), status, (key, value))

        await self.stop_client()
        await self.start_client()
        await until(lambda: self.server.connections == 2)
        await until(lambda: len(self.server.payloads("BootNotification")) == 2)
        some = await self.server.request("GetConfiguration", {"key": ["ConnectorPhaseRotation"]})
        self.assertEqual(some["configurationKey"][0]["value"], "0.RST,1.RST")

    async def test_authorization_key(self):
        def password():
            scheme, value = self.server.headers["Authorization"].split(" ")
            self.assertEqual(scheme, "Basic")
            return base64.b64decode(value)

        await self.connect(AuthorizationKey="0001020304050607FFFFFFFFFFFFFFFFFFFFFFFF")
        self.assertEqual(password(), b"TEST:" + bytes(range(8)) + b"\xff" * 12)
        self.assertEqual(await self.server.configure("AuthorizationKey", "aB" * 20), "Accepted")
        answer = await self.server.request("GetConfiguration", {"key": ["AuthorizationKey"]})
        self.assertEqual(answer["unknownKey"], ["AuthorizationKey"])
        await self.server.socket.close()
        await until(lambda: self.server.connections == 2)
        self.assertEqual(password(), b"TEST:" + b"\xab" * 20)
        with open(self.path("client.log"), encoding="utf-8") as log:
            self.assertNotIn("aB" * 20, log.read())
        self.assertEqual(os.stat(self.path("state/settings.json")).st_mode & 0o777, 0o600)

    async def test_availability(self):
        await self.connect()
        change = {"connectorId": 1, "type": "Inoperative"}
        self.assertEqual(await self.server.status_of("ChangeAvailability", {**change, "connectorId": 2}), "Rejected")
        self.assertEqual(await self.server.status_of("ChangeAvailability", {**change, "type": "x"}),
                         "PropertyConstraintViolation")
        await self.start_session()
        self.assertEqual(await self.server.status_of("ChangeAvailability", change), "Scheduled")
        await self.stop_session()
        await until(lambda: self.server.statuses()[-1] == "Unavailable")
        await self.evse(0, 1)
        self.assertEqual(await self.server.status_of("RemoteStartTransaction", {"idTag": "A"}), "Rejected")

        await self.stop_client()
        await self.start_client()
        await self.evse(0, 1)
        await until(lambda: len(self.server.payloads("BootNotification")) == 2)
        await until(lambda: self.server.payloads("StatusNotification")[-1]["connectorId"] == 1)
        self.assertEqual([item["status"] for item in self.server.payloads("StatusNotification")[-2:]],
                         ["Unavailable"] * 2)
        self.hmi_commands()
        await self.evse(CHARGING, 3)
        await until(lambda: self.hmi_commands() == ["RemoteStop"])
        await self.stop_session()
        await self.evse(0, 1)
        self.assertEqual(await self.server.status_of("ChangeAvailability", {**change, "type": "Operative"}), "Accepted")
        await until(lambda: self.server.statuses()[-1] == "Available")

    async def test_card(self):
        self.server.tags = {"BAD": {"status": "Blocked"}}
        await self.connect(Use_Card_Id=True)
        await self.card("GOOD")
        await until(lambda: self.server.statuses()[-1] == "Preparing")
        self.assertEqual(self.hmi_commands(), ["RemoteStart"])
        await self.evse(CHARGING, 3)
        await until(lambda: self.server.payloads("StartTransaction"))
        self.assertEqual(self.server.payloads("Authorize"), [{"idTag": "GOOD"}])
        self.assertEqual(self.server.payloads("StartTransaction")[0]["idTag"], "GOOD")
        stop = await self.stop_session()
        self.assertNotIn("reason", stop)
        await self.evse(0, 1)
        await until(lambda: self.server.statuses()[-1] == "Available")

        await self.card("BAD")
        await until(lambda: self.hmi_commands() == ["CardRefused"])
        await self.evse(CHARGING, 3)
        await until(lambda: self.hmi_commands() == ["RemoteStop"])
        self.assertEqual((await self.stop_session())["reason"], "DeAuthorized")

    async def test_card_after_the_cable(self):
        await self.connect(Use_Card_Id=True)
        await self.evse(2, 2)
        await asyncio.sleep(0.3)
        await self.card("GOOD")
        await until(lambda: self.hmi_commands() == ["RemoteStart"])
        await self.evse(CHARGING, 3)
        await until(lambda: self.server.payloads("StartTransaction"))
        # Only the same card ends the session.
        await self.card("OTHER")
        await until(lambda: self.hmi_commands() == ["CardRefused"])
        await self.card("good")
        await until(lambda: self.hmi_commands() == ["RemoteStop"])
        self.assertEqual((await self.stop_session())["reason"], "Local")

    async def test_status_for_the_hmi(self):
        def status():
            with open(self.path("ocpp_status"), encoding="ascii") as file:
                return file.read()

        await self.connect(Use_Card_Id=True)
        await until(lambda: status() == "Available Online\n")
        first = os.stat(self.path("ocpp_status")).st_mtime
        await until(lambda: os.stat(self.path("ocpp_status")).st_mtime > first)
        await self.server.request("ChangeAvailability", {"connectorId": 0, "type": "Inoperative"})
        await until(lambda: status() == "Unavailable Online\n")
        await self.card("GOOD")
        await until(lambda: self.hmi_commands() == ["CardRefused"])
        self.assertEqual(self.server.payloads("Authorize"), [])
        await self.server.stop()
        await until(lambda: status() == "Unavailable Offline\n")

    async def test_tag_refused_by_start_transaction(self):
        self.server.tags = {"38": {"status": "Invalid"}}
        await self.connect()
        await self.evse(CHARGING, 3)
        await until(lambda: self.hmi_commands() == ["RemoteStop"])
        self.assertEqual((await self.stop_session())["reason"], "DeAuthorized")

        await self.evse(0, 1)
        await self.server.configure("StopTransactionOnInvalidId", "false")
        await self.evse(CHARGING, 3)
        await until(lambda: len(self.server.payloads("StartTransaction")) == 2)
        await asyncio.sleep(0.5)
        self.assertEqual(self.hmi_commands(), [])

    async def test_card_without_a_connection(self):
        self.server.tags = {"BAD": {"status": "Blocked"}, "OLD": {"status": "Accepted", "expiryDate": time_text(-60)}}
        await self.connect(Use_Card_Id=True)
        for count, tag in enumerate(("GOOD", "BAD", "OLD"), 1):
            await self.card(tag)
            await until(lambda: len(self.server.payloads("Authorize")) == count)
        await self.server.stop()
        self.hmi_commands()
        refused = ["CardRefused", "RemoteStop"]
        for tag, commands in (("GOOD", ["RemoteStart"]), ("BAD", refused), ("OLD", refused), ("NEW", refused)):
            await asyncio.sleep(0.3)
            await self.card(tag)
            await asyncio.sleep(0.3)
            await self.evse(CHARGING, 3)
            await asyncio.sleep(0.5)
            self.assertEqual(self.hmi_commands(), commands, tag)
            await self.evse(5, 2, 1.0)
            await asyncio.sleep(0.3)
            await self.evse(0, 1)
        await self.server.start()
        await until(lambda: len(self.server.payloads("StopTransaction")) == 4, 30)
        self.assertEqual([item["idTag"] for item in self.server.payloads("StartTransaction")],
                         ["GOOD", "BAD", "OLD", "NEW"])

    async def test_local_authorization_before_the_server(self):
        await self.connect(Use_Card_Id=True)
        await self.server.configure("LocalPreAuthorize", "true")
        await self.card("GOOD")
        await until(lambda: self.server.statuses()[-1] == "Preparing")
        await until(lambda: self.server.statuses()[-1] == "Available")
        self.assertEqual(len(self.server.payloads("Authorize")), 1)
        await self.card("OTHER")
        await until(lambda: len(self.server.payloads("Authorize")) == 2)
        await self.card("GOOD")
        await until(lambda: self.server.statuses()[-1] == "Preparing")
        self.assertEqual(len(self.server.payloads("Authorize")), 2)

        self.assertEqual(await self.server.status_of("ClearCache"), "Accepted")
        await self.card("OTHER")
        await until(lambda: len(self.server.payloads("Authorize")) == 3)
        await self.server.configure("AuthorizationCacheEnabled", "false")
        self.assertEqual(await self.server.status_of("ClearCache"), "Rejected")

    async def test_local_list(self):
        def entry(tag, status="Accepted"):
            return {"idTag": tag, "idTagInfo": {"status": status}} if status else {"idTag": tag}

        async def send(version, kind, *entries):
            return await self.server.status_of("SendLocalList", {
                "listVersion": version, "updateType": kind, "localAuthorizationList": list(entries)})

        async def version():
            return (await self.server.request("GetLocalListVersion"))["listVersion"]

        await self.connect(Use_Card_Id=True)
        self.assertEqual(await version(), 0)
        self.assertEqual(await send(5, "Full", entry("A"), entry("B", "Blocked"), entry("C")), "Accepted")
        self.assertEqual(await version(), 5)
        self.assertEqual(await send(5, "Differential", entry("D")), "VersionMismatch")
        self.assertEqual(await send(0, "Full", entry("D")), "Failed")
        self.assertEqual(await send(6, "Full", entry("D"), entry("d")), "Failed")
        self.assertEqual(await send(6, "Full", entry("D", None)), "Failed")
        self.assertEqual(await send(6, "Full", entry("D", "Unknown")), "Failed")
        self.assertEqual(await send(6, "Full", *(entry(str(i)) for i in range(301))), "Failed")
        self.assertEqual(await send(6, "Other"), "PropertyConstraintViolation")
        self.assertEqual(await version(), 5)
        self.assertEqual(await send(7, "Differential", entry("C", None), entry("b", "Accepted"), entry("D")), "Accepted")

        await self.stop_client()
        await self.start_client(Use_Card_Id=True)
        await self.evse(0, 1)
        await until(lambda: len(self.server.payloads("BootNotification")) == 2)
        self.assertEqual(await version(), 7)
        await self.server.configure("LocalPreAuthorize", "true")
        for tag, count in (("A", 0), ("B", 0), ("D", 0), ("C", 1)):
            await self.card(tag)
            await until(lambda: self.server.statuses()[-1] == "Preparing")
            self.assertEqual(len(self.server.payloads("Authorize")), count, tag)
            await until(lambda: self.server.statuses()[-1] == "Available")

        self.server.tags = {"A": {"status": "Blocked"}}
        await self.card("A")
        await self.evse(CHARGING, 3)
        await until(lambda: self.hmi_commands() == ["RemoteStop"])
        self.assertIn((0, "LocalListConflict"), [(item["connectorId"], item["errorCode"]) for item
                                                in self.server.payloads("StatusNotification")])
        self.assertEqual(await self.server.configure("LocalAuthListEnabled", "false"), "Accepted")
        self.assertEqual(await version(), -1)
        self.assertEqual(await send(9, "Full"), "NotSupported")

    def reservation(self, number, tag, seconds=60, **more):
        return {"connectorId": 1, "expiryDate": time_text(seconds), "idTag": tag, "reservationId": number, **more}

    async def test_reservation(self):
        await self.connect(Use_Card_Id=True)

        async def reserve(*args, **more):
            return await self.server.status_of("ReserveNow", self.reservation(*args, **more))

        self.assertEqual(await reserve(1, "A", connectorId=0), "Rejected")
        self.assertEqual(await reserve(1, "A", -5), "Rejected")
        self.assertEqual(await reserve(1, "A", expiryDate="tomorrow"), "PropertyConstraintViolation")
        self.assertEqual(await reserve(1, "A"), "Accepted")
        await until(lambda: self.server.statuses()[-1] == "Reserved")
        self.assertEqual(await reserve(2, "A"), "Occupied")
        self.assertEqual(await reserve(1, "B"), "Accepted")
        self.assertEqual(await self.server.status_of("RemoteStartTransaction", {"idTag": "A"}), "Rejected")

        # Somebody else tries it.
        await self.card("A")
        await until(lambda: self.server.payloads("Authorize"))
        await self.evse(CHARGING, 3)
        await until(lambda: self.hmi_commands() == ["RemoteStop"])
        self.assertEqual((await self.stop_session())["reason"], "DeAuthorized")
        await self.evse(0, 1)
        await until(lambda: self.server.statuses()[-1] == "Reserved")

        await self.stop_client()
        await self.start_client(Use_Card_Id=True)
        await self.evse(0, 1)
        await until(lambda: len(self.server.payloads("BootNotification")) == 2)
        await until(lambda: self.server.statuses()[-2:] == ["Reserved"] * 2)
        await self.card("B")
        await self.evse(CHARGING, 3)
        await until(lambda: len(self.server.payloads("StartTransaction")) == 2)
        refused, accepted = self.server.payloads("StartTransaction")
        self.assertNotIn("reservationId", refused)
        self.assertEqual((accepted["idTag"], accepted["reservationId"]), ("B", 1))
        self.assertEqual(await reserve(3, "A"), "Occupied")
        await self.stop_session()
        await self.evse(0, 1)
        await until(lambda: self.server.statuses()[-1] == "Available")
        self.assertEqual(self.hmi_commands(), [])

    async def test_end_of_a_reservation(self):
        await self.connect()
        for number, seconds in ((1, 60), (2, 2), (3, 60)):
            self.assertEqual(await self.server.status_of("ReserveNow", self.reservation(number, "A", seconds)), "Accepted")
            await until(lambda: self.server.statuses()[-1] == "Reserved")
            if number == 1:
                self.assertEqual(await self.server.status_of("CancelReservation", {"reservationId": 9}), "Rejected")
                self.assertEqual(await self.server.status_of("CancelReservation", {"reservationId": 1}), "Accepted")
            if number == 3:
                await self.server.request("ChangeAvailability", {"connectorId": 0, "type": "Inoperative"})
                await until(lambda: self.server.statuses()[-1] == "Unavailable")
                self.assertEqual(await self.server.status_of("ReserveNow", self.reservation(4, "A")), "Unavailable")
                await self.server.request("ChangeAvailability", {"connectorId": 0, "type": "Operative"})
            await until(lambda: self.server.statuses()[-1] == "Available")

    async def test_reservation_for_a_parent(self):
        self.server.tags = {"CHILD": {"status": "Accepted", "parentIdTag": "FAMILY"}}
        await self.connect()
        await self.server.request("ReserveNow", self.reservation(7, "A", parentIdTag="FAMILY"))
        self.assertEqual(await self.server.status_of("RemoteStartTransaction", {"idTag": "OTHER"}), "Accepted")
        await until(lambda: self.server.payloads("Authorize"))
        await asyncio.sleep(0.3)
        self.assertEqual(self.hmi_commands(), [])
        self.assertEqual(await self.server.status_of("RemoteStartTransaction", {"idTag": "CHILD"}), "Accepted")
        await until(lambda: self.hmi_commands() == ["RemoteStart"])
        await self.evse(CHARGING, 3)
        await until(lambda: self.server.payloads("StartTransaction"))
        self.assertEqual(self.server.payloads("StartTransaction")[0]["reservationId"], 7)

    def start_file_server(self):
        FileServer.files = {}
        FileServer.failures = 0
        server = ThreadingHTTPServer(("127.0.0.1", 0), FileServer)
        Thread(target=server.serve_forever, daemon=True).start()
        self.addCleanup(server.server_close)
        self.addCleanup(server.shutdown)
        return f"http://127.0.0.1:{server.server_address[1]}"

    def progress(self, action):
        return [item["status"] for item in self.server.payloads(action)]

    async def test_firmware_update(self):
        address = self.start_file_server()
        FileServer.files["/new.bin"] = b"firmware" * 1000
        update = {"location": address + "/new.bin", "retrieveDate": time_text(2), "retries": 1, "retryInterval": 1}
        await self.connect()
        self.assertEqual(await self.server.request("UpdateFirmware", update), "NotSupported")
        await self.stop_client()

        config = self.write_script()
        with open(self.path("station.sh"), "a", encoding="utf-8") as file:
            file.write('result=$?\n[ "$1" != install ] || cp "$2" installed.bin\nexit $result\n')
        await self.start_client(**config)
        await until(lambda: len(self.server.payloads("BootNotification")) == 2)
        await self.start_session()
        for location in ("file:///etc/passwd", "new.bin"):
            self.assertEqual(await self.server.request("UpdateFirmware", {**update, "location": location}),
                             "PropertyConstraintViolation")
        update["retrieveDate"] = time_text(2)
        FileServer.failures = 1
        self.assertEqual(await self.server.request("UpdateFirmware", update), {})
        await asyncio.sleep(0.5)
        self.assertEqual(self.progress("FirmwareStatusNotification"), [])
        await until(lambda: self.progress("FirmwareStatusNotification") == ["Downloading", "Downloaded"])
        await asyncio.sleep(0.5)
        self.assertEqual(self.script_calls(), [])

        await self.stop_session()
        await until(lambda: self.progress("FirmwareStatusNotification")[2:] == ["Installing", "Installed"])
        self.assertIn("Unavailable", self.server.statuses())
        await until(lambda: "reset" in self.script_calls())
        with open(self.path("installed.bin"), "rb") as file:
            self.assertEqual(file.read(), FileServer.files["/new.bin"])
        self.assertEqual(self.script_calls(), ["install state/firmware.bin", "reset"])
        self.assertFalse(os.path.exists(self.path("state/firmware.bin")))
        self.assertFalse(os.path.exists(self.path("state/firmware.json")))

    async def test_failed_firmware_update(self):
        address = self.start_file_server()
        FileServer.files["/new.bin"] = b"firmware"
        update = {"location": address + "/none.bin", "retrieveDate": time_text(3), "retries": 1, "retryInterval": 1}
        config = self.write_script()
        open(self.path("script_fails"), "w", encoding="ascii").close()
        await self.connect(**config)
        await self.server.request("UpdateFirmware", update)
        # The request survives a restart.
        await self.stop_client()
        await self.start_client(**config)
        await self.evse(0, 1)
        await until(lambda: self.progress("FirmwareStatusNotification") == ["Downloading", "DownloadFailed"])
        await self.server.request("UpdateFirmware", {**update, "location": address + "/new.bin"})
        await until(lambda: self.progress("FirmwareStatusNotification")[2:] ==
                    ["Downloading", "Downloaded", "Installing", "InstallationFailed"])
        await until(lambda: self.server.statuses()[-1] == "Available")
        self.assertEqual(self.script_calls(), ["install state/firmware.bin"])

    def profile(self, number, limits, purpose="TxDefaultProfile", kind="Absolute", level=0, start=-10, unit="W",
                **more):
        """The limits are pairs of start period and limit."""
        schedule = {"chargingRateUnit": unit,
                    "chargingSchedulePeriod": [{"startPeriod": begin, "limit": limit} for begin, limit in limits]}
        if start is not None:
            schedule["startSchedule"] = time_text(start)
        if "duration" in more:
            schedule["duration"] = more.pop("duration")
        return {"chargingProfileId": number, "stackLevel": level, "chargingProfilePurpose": purpose,
                "chargingProfileKind": kind, "chargingSchedule": schedule, **more}

    async def install(self, connector, *args, **more):
        return await self.server.status_of(
            "SetChargingProfile", {"connectorId": connector, "csChargingProfiles": self.profile(*args, **more)})

    async def composite(self, duration=100, unit="W", connector=1):
        """Pairs of start period and limit. The start can differ by one second."""
        answer = await self.server.request(
            "GetCompositeSchedule", {"connectorId": connector, "duration": duration, "chargingRateUnit": unit})
        self.assertEqual(answer["status"], "Accepted")
        self.assertEqual(answer["chargingSchedule"]["duration"], duration)
        return [(period["startPeriod"], period["limit"])
                for period in answer["chargingSchedule"]["chargingSchedulePeriod"]]

    def assert_schedule(self, actual, expected):
        self.assertEqual([limit for _, limit in actual], [limit for _, limit in expected], actual)
        for (first, _), (second, _) in zip(actual, expected):
            self.assertAlmostEqual(first, second, delta=2)

    def limits(self):
        return [int(call.split()[1]) for call in self.script_calls() if call.startswith("limit")]

    async def test_smart_charging_is_not_supported(self):
        await self.connect(**self.write_script())
        self.assertEqual(await self.install(1, 1, [(0, 5000)]), "NotSupported")
        self.assertEqual(await self.server.request("ClearChargingProfile"), "NotSupported")
        self.assertEqual(await self.server.request("GetCompositeSchedule", {"connectorId": 1, "duration": 9}),
                         "NotSupported")
        answer = await self.server.request("GetConfiguration", {"key": ["SupportedFeatureProfiles"]})
        self.assertNotIn("SmartCharging", answer["configurationKey"][0]["value"])
        # The profile of a remote start is ignored.
        self.assertEqual(await self.server.status_of("RemoteStartTransaction", {
            "idTag": "APP", "chargingProfile": self.profile(1, [(0, 5000)], "TxProfile")}), "Accepted")

    async def test_smart_charging(self):
        config = {**self.write_script(), "Max_Power_W": 22000}
        await self.connect(**config)
        await until(lambda: self.limits() == [22000])
        answer = await self.server.request("GetConfiguration", {"key": ["SupportedFeatureProfiles"]})
        self.assertIn("SmartCharging", answer["configurationKey"][0]["value"])
        self.assert_schedule(await self.composite(), [(0, 22000)])

        self.assertEqual(await self.install(0, 1, [(0, 11000), (60, 7000)]), "Accepted")
        await until(lambda: self.limits()[-1] == 11000)
        self.assert_schedule(await self.composite(), [(0, 11000), (50, 7000)])
        # 16 A * 230 V * 3 phases. One profile for the connector, one level higher and only for 40 seconds.
        self.assertEqual(await self.install(1, 2, [(0, 16), (20, 10)], unit="A", level=1, duration=40), "Accepted")
        self.assert_schedule(await self.composite(), [(0, 11040), (10, 6900), (30, 11000), (50, 7000)])
        self.assert_schedule(await self.composite(unit="A"), [(0, 16), (10, 10), (30, 15.9), (50, 10.1)])
        # The limit of the station is the upper bound.
        self.assertEqual(await self.install(0, 3, [(0, 9000)], "ChargePointMaxProfile"), "Accepted")
        self.assert_schedule(await self.composite(connector=0), [(0, 9000), (10, 6900), (30, 9000), (50, 7000)])

        # The same id or the same place replaces a profile. The profiles survive a restart.
        self.assertEqual(await self.install(1, 2, [(0, 8000)], level=2), "Accepted")
        self.assert_schedule(await self.composite(), [(0, 8000)])
        self.assertEqual(await self.install(1, 4, [(0, 8500)], level=2), "Accepted")
        await self.stop_client()
        await self.start_client(**config)
        await self.evse(0, 1)
        await until(lambda: self.server.connections == 2 and len(self.server.payloads("StatusNotification")) >= 4)
        self.assert_schedule(await self.composite(), [(0, 8500)])
        await until(lambda: self.limits()[-1] == 8500)

        async def clear(**fields):
            return await self.server.status_of("ClearChargingProfile", fields)

        self.assertEqual(await clear(id=2), "Unknown")
        self.assertEqual(await clear(stackLevel=2, connectorId=0), "Unknown")
        self.assertEqual(await clear(id=4, connectorId=0), "Accepted")
        self.assertEqual(await clear(chargingProfilePurpose="ChargePointMaxProfile", stackLevel=0), "Accepted")
        self.assertEqual(await clear(chargingProfilePurpose="Other"), "PropertyConstraintViolation")
        self.assertEqual(await clear(), "Accepted")
        self.assertEqual(await clear(), "Unknown")
        self.assert_schedule(await self.composite(), [(0, 22000)])

    async def test_kinds_of_charging_profiles(self):
        await self.connect(**self.write_script(), Max_Power_W=22000, Phases=1)
        day = 86400
        # Started 10 days ago, 30 seconds before this time of the day.
        self.assertEqual(await self.install(0, 1, [(0, 3000), (60, 4000)], kind="Recurring", recurrencyKind="Daily",
                                            start=-10 * day - 30, duration=90), "Accepted")
        self.assert_schedule(await self.composite(day + 40),
                             [(0, 3000), (30, 4000), (60, 22000), (day - 30, 3000), (day + 30, 4000)])
        self.assertEqual(await self.install(0, 1, [(0, 3000)], kind="Recurring", recurrencyKind="Weekly",
                                            start=-7 * day + 20, duration=30), "Accepted")
        self.assert_schedule(await self.composite(), [(0, 22000), (20, 3000), (50, 22000)])
        self.assertEqual(await self.install(0, 1, [(0, 32)], unit="A", validFrom=time_text(10),
                                            validTo=time_text(30)), "Accepted")
        self.assert_schedule(await self.composite(), [(0, 22000), (10, 7360), (30, 22000)])
        answer = await self.server.request("GetCompositeSchedule", {"connectorId": 1, "duration": 2 ** 31 - 1})
        self.assertEqual(answer["chargingSchedule"]["duration"], 7 * day)
        # A relative profile begins with the next transaction.
        self.assertEqual(await self.install(0, 1, [(0, 5000), (40, 6000)], kind="Relative", start=None), "Accepted")
        await asyncio.sleep(1.5)
        self.assert_schedule(await self.composite(), [(0, 5000), (40, 6000)])

    async def test_invalid_charging_profiles(self):
        await self.connect(**self.write_script(), Max_Power_W=22000)
        wrong = "PropertyConstraintViolation"
        self.assertEqual(await self.install(2, 1, [(0, 1)]), wrong)
        self.assertEqual(await self.install(1, 1, [(0, 1)], unit="V"), wrong)
        self.assertEqual(await self.install(1, 1, [(0, 1)], purpose="Other"), wrong)
        self.assertEqual(await self.install(1, 1, [(0, 1)], kind="Recurring"), wrong)
        self.assertEqual(await self.install(1, 1, [(5, 1)]), wrong)
        self.assertEqual(await self.install(1, 1, [(0, 1), (0, 2)]), wrong)
        self.assertEqual(await self.install(1, 1, [(0, -1)]), wrong)
        self.assertEqual(await self.install(1, 1, []), wrong)
        self.assertEqual(await self.install(1, 1, [(0, "1")]), "TypeConstraintViolation")
        self.assertEqual(await self.server.request("SetChargingProfile", {
            "connectorId": 1, "csChargingProfiles": {"chargingProfileId": 1}}), "OccurenceConstraintViolation")
        self.assertEqual(await self.install(1, 1, [(0, 1)], "ChargePointMaxProfile"), "Rejected")
        self.assertEqual(await self.install(1, 1, [(0, 1)], "TxProfile"), "Rejected")
        self.assertEqual(await self.install(1, 1, [(0, 1)], level=11), "Rejected")
        self.assertEqual(await self.install(1, 1, [(i, i) for i in range(25)]), "Rejected")
        for i in range(20):
            self.assertEqual(await self.install(i % 2, i, [(0, 9000)], level=i // 2), "Accepted")
        self.assertEqual(await self.install(1, 30, [(0, 1)], level=10), "Rejected")
        self.assertEqual(await self.server.status_of("GetCompositeSchedule", {"connectorId": 2, "duration": 9}),
                         "Rejected")
        self.assertEqual(await self.server.request("GetCompositeSchedule", {
            "connectorId": 1, "duration": 9, "chargingRateUnit": "V"}), wrong)

    async def test_profile_of_a_transaction(self):
        await self.connect(**self.write_script(), Max_Power_W=22000)
        await self.install(0, 1, [(0, 10000)])
        start = {"idTag": "APP", "chargingProfile": self.profile(2, [(0, 7000)], "TxProfile", "Relative", start=None)}
        wrong = {**start, "chargingProfile": self.profile(2, [(0, 7000)])}
        self.assertEqual(await self.server.status_of("RemoteStartTransaction", wrong), "Rejected")
        self.assertEqual(await self.server.status_of("RemoteStartTransaction", start), "Accepted")
        await until(lambda: self.limits()[-1] == 7000)
        # Nobody plugs in, so the profile is forgotten.
        await until(lambda: self.limits()[-1] == 10000)

        self.assertEqual(await self.server.status_of("RemoteStartTransaction", start), "Accepted")
        await self.start_session()
        await until(lambda: self.limits()[-1] == 7000)
        self.assertEqual(await self.install(1, 3, [(0, 0)], "TxProfile", transactionId=41), "Rejected")
        self.assertEqual(await self.install(1, 3, [(0, 0)], "TxProfile", transactionId=42), "Accepted")
        await until(lambda: self.server.statuses()[-1] == "SuspendedEVSE")
        self.assertEqual(await self.install(1, 3, [(0, 12000)], "TxProfile", transactionId=42), "Accepted")
        await until(lambda: self.server.statuses()[-1] == "Charging")
        await self.stop_session()
        await until(lambda: self.limits()[-1] == 10000)

    async def test_refused_tag_gets_no_energy(self):
        await self.connect(**self.write_script(), Max_Power_W=22000)
        await self.server.configure("StopTransactionOnInvalidId", "false")
        self.server.tags["38"] = {"status": "Invalid"}
        await self.start_session()
        await until(lambda: self.server.statuses()[-1] == "SuspendedEVSE")
        self.assertEqual(self.limits()[-1], 0)
        self.assertEqual(self.server.payloads("StopTransaction"), [])
        await self.stop_session()
        await until(lambda: self.limits()[-1] == 22000)

    async def test_trigger(self):
        self.server.boot_answers = ["Pending"]
        self.server.pending_interval = 5
        await self.start_client()
        await self.evse(0, 1)
        await until(lambda: self.server.calls)
        await asyncio.sleep(0.5)

        async def trigger(message, connector=None):
            payload = {"requestedMessage": message}
            if connector is not None:
                payload["connectorId"] = connector
            del self.server.calls[:]
            return await self.server.status_of("TriggerMessage", payload)

        async def sent(action, count=1):
            await until(lambda: len(self.server.payloads(action)) == count)
            return self.server.payloads(action)

        # Allowed while the registration is pending.
        self.assertEqual(await trigger("Heartbeat"), "Accepted")
        await sent("Heartbeat")
        self.assertEqual(await trigger("StatusNotification"), "Accepted")
        self.assertEqual([item["connectorId"] for item in await sent("StatusNotification", 2)], [0, 1])
        self.assertEqual(await trigger("BootNotification"), "Accepted")
        await sent("BootNotification")
        await sent("StatusNotification", 2)
        self.assertEqual(await trigger("BootNotification"), "Rejected")

        self.assertEqual(await trigger("StatusNotification", 1), "Accepted")
        self.assertEqual([item["connectorId"] for item in await sent("StatusNotification")], [1])
        self.assertEqual(await trigger("FirmwareStatusNotification"), "Accepted")
        self.assertEqual(await sent("FirmwareStatusNotification"), [{"status": "Idle"}])
        self.assertEqual(await trigger("DiagnosticsStatusNotification"), "Accepted")
        self.assertEqual(await sent("DiagnosticsStatusNotification"), [{"status": "Idle"}])
        self.assertEqual(await trigger("MeterValues", 1), "Accepted")
        meter, = await sent("MeterValues")
        self.assertNotIn("transactionId", meter)
        self.assertEqual({item["context"] for item in meter["meterValue"][0]["sampledValue"]}, {"Trigger"})
        self.assertEqual(await trigger("MeterValues", 2), "Rejected")
        self.assertEqual(await trigger("Authorize"), "NotImplemented")

        await self.start_session()
        self.assertEqual(await trigger("MeterValues"), "Accepted")
        meter, = await sent("MeterValues")
        self.assertEqual(meter["transactionId"], 42)

    async def test_diagnostics(self):
        address = self.start_file_server()
        await self.connect(Serial_Number="SN-1")
        answer = await self.server.request("GetDiagnostics", {"location": address + "/upload"})
        await until(lambda: self.progress("DiagnosticsStatusNotification") == ["Uploading", "Uploaded"])
        text = FileServer.files["/upload/" + answer["fileName"]].decode()
        self.assertIn("Serial number: SN-1", text)
        self.assertIn("BootNotification", text)

        await self.server.request("GetDiagnostics", {"location": address + "/one?token=a", "startTime": time_text(60)})
        await until(lambda: "/one?token=a" in FileServer.files)
        self.assertNotIn("BootNotification", FileServer.files["/one?token=a"].decode())

        await self.server.request("GetDiagnostics", {"location": "http://127.0.0.1:1/", "retries": 0})
        await until(lambda: self.progress("DiagnosticsStatusNotification")[-1] == "UploadFailed")
        self.assertEqual(await self.server.request("GetDiagnostics", {"location": "-o/tmp/x"}),
                         "PropertyConstraintViolation")

    async def test_remote_start_with_authorization(self):
        self.server.tags = {"BAD": {"status": "Blocked"}}
        await self.connect()
        await self.server.configure("AuthorizeRemoteTxRequests", "true")
        self.assertEqual(await self.server.status_of("RemoteStartTransaction", {"idTag": "BAD"}), "Accepted")
        await until(lambda: self.server.payloads("Authorize") == [{"idTag": "BAD"}])
        await asyncio.sleep(0.3)
        self.assertEqual(self.hmi_commands(), [])
        self.assertEqual(await self.server.status_of("RemoteStartTransaction", {"idTag": "GOOD"}), "Accepted")
        await until(lambda: self.hmi_commands() == ["RemoteStart"])

    async def test_meter_values(self):
        await self.connect()
        for key, value in (("MeterValueSampleInterval", "1"), ("MeterValuesSampledData", "SoC,Voltage"),
                           ("StopTxnSampledData", "Energy.Active.Import.Register"), ("StopTxnAlignedData", "SoC"),
                           ("ClockAlignedDataInterval", "2")):
            self.assertEqual(await self.server.configure(key, value), "Accepted")
        await until(lambda: self.server.payloads("MeterValues"))
        aligned = self.server.payloads("MeterValues")[0]
        self.assertNotIn("transactionId", aligned)
        self.assertEqual([item["context"] for item in aligned["meterValue"][0]["sampledValue"]], ["Sample.Clock"])
        self.assertEqual(parse_time(aligned["meterValue"][0]["timestamp"]).second % 2, 0)

        await self.start_session()
        await asyncio.sleep(3)
        stop = await self.stop_session()
        sampled = [item for payload in self.server.payloads("MeterValues") for item in payload["meterValue"]
                   if item["sampledValue"][0]["context"] == "Sample.Periodic"]
        self.assertGreaterEqual(len(sampled), 3)
        self.assertEqual({item["measurand"] for item in sampled[0]["sampledValue"]}, {"SoC", "Voltage"})
        contexts = [item["sampledValue"][0]["context"] for item in stop["transactionData"]]
        self.assertEqual((contexts[0], contexts[-1]), ("Transaction.Begin", "Transaction.End"))
        self.assertLessEqual({"Sample.Periodic", "Sample.Clock"}, set(contexts))

    async def test_time_of_the_server_is_used(self):
        original = self.server.result
        self.server.result = lambda action, payload: (
            {**original(action, payload), "currentTime": "2031-05-06T10:00:00+03:00"}
            if action == "BootNotification" else original(action, payload))
        await self.connect()
        time = parse_time(self.server.payloads("StatusNotification")[-1]["timestamp"])
        difference = time - parse_time("2031-05-06T07:00:00Z")
        self.assertLess(abs(difference.total_seconds()), 5)

    async def test_transactions_survive_a_restart(self):
        await self.connect()
        await self.server.stop()
        for energy in (1.0, 2.0):
            await self.evse(CHARGING, 3)
            await asyncio.sleep(0.4)
            await self.evse(5, 2, energy)
            await asyncio.sleep(0.4)
            await self.evse(0, 1)
            await asyncio.sleep(0.4)
        await self.stop_client()
        await self.server.start()
        await self.start_client()
        await until(lambda: len(self.server.payloads("StopTransaction")) == 2)
        names = [call[1] for call in self.server.calls if call[1] in ("StartTransaction", "StopTransaction")]
        self.assertEqual(names, ["StartTransaction", "StopTransaction"] * 2)
        self.assertEqual([item["meterStop"] for item in self.server.payloads("StopTransaction")], [1000, 2000])

    async def test_start_that_the_server_never_confirms(self):
        await self.connect()
        await self.server.configure("TransactionMessageAttempts", "2")
        self.server.refused = {"StartTransaction"}
        await self.start_session()
        await self.stop_session()
        self.assertEqual(len(self.server.payloads("StartTransaction")), 2)
        self.assertEqual(self.server.payloads("StopTransaction")[0]["transactionId"], -1)

    async def test_soft_reset(self):
        await self.connect()
        await self.start_session()
        self.assertEqual(await self.server.status_of("Reset", {"type": "Hard"}), "Rejected")
        self.assertEqual(await self.server.status_of("Reset", {"type": "Soft"}), "Accepted")
        await until(lambda: self.hmi_commands() == ["RemoteStop"])
        self.assertEqual((await self.stop_session())["reason"], "SoftReset")
        await until(lambda: len(self.server.payloads("BootNotification")) == 2)
        await self.evse(0, 1)
        await until(lambda: self.server.statuses()[-1] == "Available")

    async def test_hard_reset(self):
        await self.connect(**self.write_script())
        open(self.path("script_fails"), "w", encoding="ascii").close()
        self.assertEqual(await self.server.status_of("Reset", {"type": "Hard"}), "Accepted")
        await until(lambda: len(self.server.payloads("BootNotification")) == 2)
        self.assertEqual(self.script_calls(), ["reset", "reset"])

    async def test_unlock(self):
        await self.connect()
        self.assertEqual(await self.server.status_of("UnlockConnector", {"connectorId": 1}), "NotSupported")
        await self.stop_client()
        await self.start_client(**self.write_script())
        await self.evse(0, 1)
        await until(lambda: len(self.server.payloads("BootNotification")) == 2)
        self.assertEqual(await self.server.status_of("UnlockConnector", {"connectorId": 2}), "NotSupported")
        self.assertEqual(await self.server.status_of("UnlockConnector", {"connectorId": 1}), "Unlocked")
        self.server.calls.clear()
        await self.start_session()
        await self.server.call("unlock", "UnlockConnector", {"connectorId": 1})
        await until(lambda: self.hmi_commands() == ["RemoteStop"])
        self.assertEqual(self.script_calls(), ["unlock"])
        self.assertEqual((await self.stop_session())["reason"], "UnlockCommand")
        await until(lambda: self.server.answers[-1] == [3, "unlock", {"status": "Unlocked"}])
        open(self.path("script_fails"), "w", encoding="ascii").close()
        self.assertEqual(await self.server.status_of("UnlockConnector", {"connectorId": 1}), "UnlockFailed")

    async def test_invalid_configuration(self):
        for change in ({"CP_ID": None}, {"OCPP_Server_Port": 70000}, {"OCPP_Server_Host": ""},
                       {"OCPP_Server_Path": "/" * 2000}):
            await self.start_client(**change)
            self.assertEqual(await asyncio.wait_for(self.client.wait(), 5), 1, change)
        self.client = None


if __name__ == "__main__":
    CLIENT = os.path.abspath(sys.argv.pop(1))
    unittest.main(verbosity=2)
