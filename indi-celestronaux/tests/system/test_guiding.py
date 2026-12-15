"""
Guiding tests: long-pulse chunking, Abort during a pulse, and the firmware gate.

A recording proxy sits between the driver and the simulator. It records every
AUX packet the driver sends, and can rewrite the motor controllers' GET_VER
replies to pretend the mount has older firmware.

The driver reads the mount type from its config file at start-up, and pulse
guiding only runs on EQ mounts, so these tests start their own indiserver with
a config file that sets the mount type to EQ GEM.
"""

import asyncio
import os
import subprocess
import tempfile
import time
import unittest

from .conftest import DEVICE_NAME, DRIVER_EXEC, SIM_PORT, is_port_open
from .indi_client import INDIClient

PROXY_PORT = 2001
INDI_PORT = 7625

MC_SET_POS_GUIDERATE = 0x06
MC_SET_NEG_GUIDERATE = 0x07
MC_AUX_GUIDE = 0x26
GET_VER = 0xFE
AZM, ALT, APP = 0x10, 0x11, 0x20

# Mount type is read by index: ALT_AZ, EQ_FORK, EQ_GEM.
EQ_GEM_CONFIG = f"""<INDIDriver>
<newSwitchVector device="{DEVICE_NAME}" name="MOUNT_TYPE">
  <oneSwitch name="MOUNT_AZALT">Off</oneSwitch>
  <oneSwitch name="MOUNT_EQ_FORK">Off</oneSwitch>
  <oneSwitch name="MOUNT_EQ_GEM">On</oneSwitch>
</newSwitchVector>
</INDIDriver>
"""


def checksum(packet):
    # Same as AUXCommand::checksum: two's complement of the sum of len..data.
    return (-sum(packet[1:-1])) & 0xFF


def split_packets(buf):
    """Split a byte stream into complete AUX packets; return (packets, rest)."""
    packets = []
    while True:
        start = buf.find(b"\x3b")
        if start < 0:
            return packets, b""
        buf = buf[start:]
        if len(buf) < 2 or len(buf) < buf[1] + 3:
            return packets, buf
        n = buf[1] + 3
        packets.append(bytearray(buf[:n]))
        buf = buf[n:]


class AuxRecordingProxy:
    """Forwards driver <-> simulator traffic and records driver commands."""

    def __init__(self, listen_port, sim_port):
        self.listen_port = listen_port
        self.sim_port = sim_port
        self.sent = []  # (time, src, dst, cmd, data) for every driver packet
        self.motor_version = None  # e.g. (6, 10, 0, 0) to fake old firmware
        self.server = None

    async def start(self):
        self.server = await asyncio.start_server(self._handle, "localhost", self.listen_port)

    async def stop(self):
        self.server.close()
        await self.server.wait_closed()

    def guide_packets(self):
        return [p for p in self.sent if p[3] == MC_AUX_GUIDE]

    async def _handle(self, drv_reader, drv_writer):
        sim_reader, sim_writer = await asyncio.open_connection("localhost", self.sim_port)
        await asyncio.gather(
            self._pump(drv_reader, sim_writer, self._from_driver),
            self._pump(sim_reader, drv_writer, self._from_mount),
            return_exceptions=True,
        )

    async def _pump(self, reader, writer, handle):
        # Bytes are forwarded as they arrive; packets are parsed from a copy, so a
        # misframed packet can only spoil the record, never the connection.
        rest = b""
        try:
            while data := await reader.read(4096):
                packets, rest = split_packets(rest + data)
                for p in packets:
                    if len(p) >= 6:
                        data = handle(p, data)
                writer.write(data)
                await writer.drain()
        finally:
            writer.close()

    def _from_driver(self, p, data):
        self.sent.append((time.monotonic(), p[2], p[3], p[4], bytes(p[5:-1])))
        return data

    def _from_mount(self, p, data):
        # Rewrite motor firmware replies (GET_VER from AZM/ALT to APP).
        if (self.motor_version and len(p) == 10 and p[4] == GET_VER
                and p[2] in (AZM, ALT) and p[3] == APP):
            fake = bytearray(p)
            fake[5:9] = bytes(self.motor_version)
            fake[-1] = checksum(fake)
            data = data.replace(bytes(p), bytes(fake), 1)
        return data


class GuidingTest(unittest.IsolatedAsyncioTestCase):

    @classmethod
    def setUpClass(cls):
        if not is_port_open(SIM_PORT):
            raise unittest.SkipTest(f"No simulator on port {SIM_PORT}")
        cls.config = tempfile.NamedTemporaryFile("w", suffix=".xml", delete=False)
        cls.config.write(EQ_GEM_CONFIG)
        cls.config.close()
        env = dict(os.environ, INDICONFIG=cls.config.name)
        cls.log = open("/tmp/indi_celestron_aux_guiding.log", "w")
        cls.server = subprocess.Popen(
            ["indiserver", "-vv", "-p", str(INDI_PORT), "-r", "0", DRIVER_EXEC],
            env=env, stdout=cls.log, stderr=cls.log)
        time.sleep(3)

    @classmethod
    def tearDownClass(cls):
        cls.server.terminate()
        cls.server.wait(timeout=5)
        cls.log.close()
        os.unlink(cls.config.name)

    async def asyncSetUp(self):
        self.proxy = AuxRecordingProxy(PROXY_PORT, SIM_PORT)
        await self.proxy.start()
        self.client = INDIClient(port=INDI_PORT)
        await self.client.connect()

    async def asyncTearDown(self):
        await self.client.set_switch(DEVICE_NAME, "TELESCOPE_ABORT_MOTION", ["ABORT"])
        await self.client.set_switch(DEVICE_NAME, "CONNECTION", ["DISCONNECT"])
        await asyncio.sleep(1)
        await self.client.disconnect()
        await self.proxy.stop()

    async def connect_driver(self, motor_version=None, mode="PULSE_MODE_PULSE"):
        self.proxy.motor_version = motor_version
        c = self.client
        await c.wait_for_property(DEVICE_NAME, "CONNECTION")
        await c.set_switch(DEVICE_NAME, "CONNECTION_MODE", ["CONNECTION_TCP"])
        await c.set_text(DEVICE_NAME, "DEVICE_ADDRESS", {"ADDRESS": "localhost", "PORT": str(PROXY_PORT)})
        await c.set_switch(DEVICE_NAME, "CONNECTION", ["CONNECT"])
        await c.wait_for_state(DEVICE_NAME, "CONNECTION", "Ok", timeout=15)
        await c.set_switch(DEVICE_NAME, "DEBUG", ["ENABLE"])
        await c.wait_for_property(DEVICE_NAME, "PULSE_MODE", timeout=10)
        await c.set_switch(DEVICE_NAME, "PULSE_MODE", [mode])
        await c.set_switch(DEVICE_NAME, "TELESCOPE_PARK", ["UNPARK"])
        await c.set_switch(DEVICE_NAME, "TELESCOPE_TRACK_STATE", ["TRACK_ON"])
        await asyncio.sleep(2)
        # Pulses are only continued while tracking, so make sure it is on.
        track = c.get_property(DEVICE_NAME, "TELESCOPE_TRACK_STATE")
        self.assertEqual(track["values"].get("TRACK_ON"), "On", "mount is not tracking")
        self.proxy.sent.clear()

    async def guide_west(self, ms):
        await self.client.set_number(DEVICE_NAME, "TELESCOPE_TIMED_GUIDE_WE",
                                     {"TIMED_GUIDE_W": ms, "TIMED_GUIDE_E": 0})

    async def test_long_pulse_is_sent_in_chunks(self):
        await self.connect_driver()
        await self.guide_west(6000)
        await asyncio.sleep(7.5)

        guides = self.proxy.guide_packets()
        self.assertEqual([g[4][1] for g in guides], [255, 255, 90])  # 2.55 + 2.55 + 0.90 s
        self.assertTrue(all(g[2] == AZM for g in guides))
        # Each chunk goes out when the previous one ends, about 2.55 s apart.
        gaps = [b[0] - a[0] for a, b in zip(guides, guides[1:])]
        for gap in gaps:
            self.assertAlmostEqual(gap, 2.55, delta=0.3)

    async def test_abort_stops_remaining_chunks(self):
        await self.connect_driver()
        await self.guide_west(10000)
        await asyncio.sleep(1.0)
        await self.client.set_switch(DEVICE_NAME, "TELESCOPE_ABORT_MOTION", ["ABORT"])
        sent_before_abort = len(self.proxy.guide_packets())
        await asyncio.sleep(10)

        self.assertEqual(sent_before_abort, 1)
        self.assertEqual(len(self.proxy.guide_packets()), 1)
        prop = self.client.get_property(DEVICE_NAME, "TELESCOPE_TIMED_GUIDE_WE")
        self.assertEqual(prop["state"], "Idle")

    async def test_old_firmware_falls_back_to_rate_shift(self):
        await self.connect_driver(motor_version=(6, 11, 0, 0))  # just below the 6.12 cutoff
        await self.guide_west(1000)
        await asyncio.sleep(2)

        self.assertEqual(self.proxy.guide_packets(), [])
        rate_cmds = [p for p in self.proxy.sent
                     if p[3] in (MC_SET_POS_GUIDERATE, MC_SET_NEG_GUIDERATE) and p[2] == AZM]
        self.assertTrue(rate_cmds, "expected a rate-shift command to AZM")

    async def test_cutoff_firmware_uses_aux_guide(self):
        await self.connect_driver(motor_version=(6, 12, 0, 0))
        await self.guide_west(1000)
        await asyncio.sleep(2)

        guides = self.proxy.guide_packets()
        self.assertEqual([g[4][1] for g in guides], [100])  # one 1.0 s pulse


if __name__ == "__main__":
    unittest.main()
