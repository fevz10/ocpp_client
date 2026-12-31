"""Runs ocpp_client_sim against a small OCPP 1.6J server.

Usage: test_client.py <path of ocpp_client_sim>
Needs the "websockets" package (Debian/Ubuntu: python3-websockets).
"""

import asyncio
import json
import os
import signal
import sys
import tempfile
import unittest

import websockets

CLIENT = ""
CHARGING = 14


class Server:
    def __init__(self):
        self.calls = []             # (message id, action, payload)
        self.answers = []           # CALLRESULT and CALLERROR messages of the client
        self.connections = 0
        self.socket = None
        self.muted = set()          # actions that get no answer
        self.boot_answers = []      # used first, then "Accepted"
        self.interval = 60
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
        try:
            async for text in socket:
                message = json.loads(text)
                if message[0] != 2:
                    self.answers.append(message)
                    continue
                self.calls.append((message[1], message[2], message[3]))
                if message[2] not in self.muted:
                    await socket.send(json.dumps([3, message[1], self.result(message[2])]))
        except websockets.ConnectionClosed:
            pass

    def result(self, action):
        if action == "BootNotification":
            status = self.boot_answers.pop(0) if self.boot_answers else "Accepted"
            interval = self.interval if status == "Accepted" else 1
            return {"status": status, "interval": interval, "currentTime": "2027-01-01T00:00:00Z"}
        if action == "StartTransaction":
            return {"transactionId": 42, "idTagInfo": {"status": "Accepted"}}
        if action == "Heartbeat":
            return {"currentTime": "2027-01-01T00:00:00Z"}
        return {}

    async def call(self, message_id, action, payload):
        await self.socket.send(json.dumps([2, message_id, action, payload]))

    def payloads(self, action):
        return [payload for _, name, payload in self.calls if name == action]

    def statuses(self):
        return [payload["status"] for payload in self.payloads("StatusNotification")]


async def until(condition, timeout=15):
    end = asyncio.get_running_loop().time() + timeout
    while not condition():
        if asyncio.get_running_loop().time() > end:
            raise AssertionError("timed out")
        await asyncio.sleep(0.05)


class ClientTest(unittest.IsolatedAsyncioTestCase):
    async def asyncSetUp(self):
        self.folder = tempfile.TemporaryDirectory()
        self.server = Server()
        await self.server.start()
        self.client = None
        os.mkfifo(self.path("hmi_fifo"))
        self.hmi = os.open(self.path("hmi_fifo"), os.O_RDONLY | os.O_NONBLOCK)

    async def asyncTearDown(self):
        os.close(self.hmi)
        await self.stop_client()
        await self.server.stop()
        self.folder.cleanup()

    def path(self, name):
        return os.path.join(self.folder.name, name)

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

    async def connect(self):
        await self.start_client()
        await self.evse(0, 1)
        await until(lambda: "Available" in self.server.statuses())

    async def start_session(self):
        await self.evse(6, 2)
        await until(lambda: "Preparing" in self.server.statuses())
        await self.evse(CHARGING, 3)
        await until(lambda: self.server.payloads("MeterValues"))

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
        self.assertEqual([call[1] for call in self.server.calls[:4]],
                         ["BootNotification"] * 3 + ["StatusNotification"])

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
        self.assertEqual(self.server.answers[0][:3], [4, "long", "NotImplemented"])
        await self.server.call("huge", "DataTransfer", {"vendorId": "x", "data": "A" * 200000})
        await until(lambda: self.server.connections == 2)

    async def test_invalid_messages(self):
        await self.connect()
        for text in ("", "x", "{}", "[]", "[2]", "[2,1,2,3]", '[2,"a"]', '[3,"unknown",{}]', '["a","b","c"]'):
            await self.server.socket.send(text)
        await self.server.call("reset", "Reset", {"type": "Soft"})
        await until(lambda: self.server.answers)
        self.assertEqual(self.server.answers, [[4, "reset", "NotImplemented", self.server.answers[0][3], {}]])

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
        await until(lambda: self.server.statuses().count("Available") == 2)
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

    async def test_invalid_configuration(self):
        for change in ({"CP_ID": None}, {"OCPP_Server_Port": 70000}, {"OCPP_Server_Host": ""},
                       {"OCPP_Server_Path": "/" * 2000}):
            await self.start_client(**change)
            self.assertEqual(await asyncio.wait_for(self.client.wait(), 5), 1, change)
        self.client = None


if __name__ == "__main__":
    CLIENT = os.path.abspath(sys.argv.pop(1))
    unittest.main(verbosity=2)
