#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
"""Drives the GPhoto driver in simulation mode, where there is no camera behind it.

The driver talks INDI over its standard input and output, so neither indiserver nor a network port is needed.
Simulation is switched on before connecting, so a camera attached to this computer is never opened.

Usage: test_simulation.py /path/to/indi_gphoto_ccd [unittest options]
"""
import base64
import os
import pathlib
import queue
import subprocess
import sys
import tempfile
import threading
import time
import unittest
import xml.etree.ElementTree as ET
from xml.sax.saxutils import quoteattr, escape

DRIVER = None
TIMEOUT = 15

# 32x16 pixels, RGB
JPEG = base64.b64decode("""
/9j/4AAQSkZJRgABAQAAAQABAAD/2wBDAA0JCgsKCA0LCgsODg0PEyAVExISEyccHhcgLikxMC4pLSwzOko+MzZGNywtQFdBRkxO
UlNSMj5aYVpQYEpRUk//2wBDAQ4ODhMREyYVFSZPNS01T09PT09PT09PT09PT09PT09PT09PT09PT09PT09PT09PT09PT09PT09P
T09PT09PT0//wAARCAAQACADASIAAhEBAxEB/8QAFgABAQEAAAAAAAAAAAAAAAAAAAQG/8QAFhABAQEAAAAAAAAAAAAAAAAAABNh
/8QAFQEBAQAAAAAAAAAAAAAAAAAAAAX/xAAWEQADAAAAAAAAAAAAAAAAAAAAFWH/2gAMAwEAAhEDEQA/AMxbS2oLFlhDC+6pfbS2
oLFhDA6p/9k=
""")


class Driver:
    """One run of the driver, as an INDI client sees it."""

    def __init__(self, home):
        # The configuration must be neither read from nor written to the one of the user
        env = dict(os.environ, HOME=str(home))
        env.pop('INDICONFIG', None)
        self.log = open(pathlib.Path(home) / 'driver.log', 'a+')
        self.process = subprocess.Popen([DRIVER], stdin=subprocess.PIPE, stdout=subprocess.PIPE, stderr=self.log, env=env)
        self.incoming = queue.Queue()
        self.properties = {}
        self.sequence = 0
        self.device = None
        threading.Thread(target=self._read, daemon=True).start()
        self._write('<getProperties version="1.7"/>')
        self.wait('SIMULATION')

    def _read(self):
        parser = ET.XMLPullParser(events=['start', 'end'])
        parser.feed('<stream>')
        depth = 0
        for line in self.process.stdout:
            if line.startswith(b'<?xml'):
                continue
            parser.feed(line)
            for event, element in parser.read_events():
                depth += 1 if event == 'start' else -1
                if event == 'end' and depth == 1:
                    self.incoming.put(element)
        self.incoming.put(None)

    def _write(self, text):
        self.process.stdin.write(text.encode())
        self.process.stdin.flush()

    def _pump(self, timeout):
        try:
            element = self.incoming.get(timeout=max(0.0, timeout))
        except queue.Empty:
            return
        if element is None:
            raise AssertionError(f'The driver ended with code {self.process.wait()}')
        if element.tag[:3] in ('def', 'set') and element.tag.endswith('Vector'):
            self.sequence += 1
            self.device = self.device or element.get('device')
            values = {child.get('name'): (child.text or '').strip() for child in element}
            self.properties[element.get('name')] = (self.sequence, element.get('state'), values)
        elif element.tag == 'delProperty':
            self.properties.pop(element.get('name'), None)

    def wait(self, name, after=0, states=None):
        deadline = time.monotonic() + TIMEOUT
        while time.monotonic() < deadline:
            found = self.properties.get(name)
            if found and found[0] > after and (states is None or found[1] in states):
                return found
            self._pump(deadline - time.monotonic())
        raise AssertionError(f'No answer for {name} in state {states}, last: {self.properties.get(name)}')

    def send(self, kind, name, values, states=('Ok',)):
        """Set a property and return its values once the driver answers with one of the states."""
        before = self.sequence
        body = ''.join(f'<one{kind} name={quoteattr(key)}>{escape(str(value))}</one{kind}>' for key, value in values.items())
        self._write(f'<new{kind}Vector device={quoteattr(self.device)} name={quoteattr(name)}>{body}</new{kind}Vector>')
        return self.wait(name, before, states)[2]

    def ping(self):
        """The driver still runs and answers."""
        self.send('Number', 'POLLING_PERIOD', {'PERIOD_MS': 500})

    def connect(self):
        self.send('Switch', 'SIMULATION', {'ENABLE': 'On'}, None)
        self.send('Switch', 'CONNECTION', {'CONNECT': 'On'})
        self.ping()

    def reconnect(self):
        self.send('Switch', 'CONNECTION', {'DISCONNECT': 'On'}, None)
        self.ping()
        self.send('Switch', 'CONNECTION', {'CONNECT': 'On'})
        # The camera's properties are defined after that
        self.ping()

    def close(self):
        self.process.stdin.close()
        try:
            self.process.wait(timeout=5)
        except subprocess.TimeoutExpired:
            self.process.kill()
            self.process.wait()
        self.process.stdout.close()
        self.log.close()


class SimulationTest(unittest.TestCase):
    def setUp(self):
        directory = tempfile.TemporaryDirectory()
        self.addCleanup(directory.cleanup)
        # The dots are on purpose: the image format is taken from the file's name, not from its folder
        self.home = pathlib.Path(directory.name) / 'home.d'
        self.home.mkdir()
        self.image = self.home / 'image.jpg'
        self.image.write_bytes(JPEG)

    def start(self):
        driver = Driver(self.home)
        self.addCleanup(driver.close)
        driver.connect()
        return driver

    def prepare_exposure(self, driver):
        driver.send('Number', 'CCD_INFO', {'CCD_MAX_X': 32, 'CCD_MAX_Y': 16, 'CCD_PIXEL_SIZE': 5, 'CCD_PIXEL_SIZE_X': 5,
                                           'CCD_PIXEL_SIZE_Y': 5, 'CCD_BITSPERPIXEL': 8})

    def expose(self, driver):
        before = driver.sequence
        driver.send('Number', 'CCD_EXPOSURE', {'CCD_EXPOSURE_VALUE': 0.1}, ('Ok', 'Alert'))
        self.assertEqual(driver.wait('CCD_EXPOSURE', before, ('Ok', 'Alert'))[1], 'Ok')

    def test_saved_configuration(self):
        driver = self.start()
        driver.send('Switch', 'CCD_ISO', {'ISO3': 'On'})
        driver.send('Number', 'CCD_DOWNLOAD_TIMEOUT', {'VALUE': 90})
        driver.send('Switch', 'CCD_FORCE_BLOB', {'Off': 'On'})
        driver.send('Switch', 'CONFIG_PROCESS', {'CONFIG_SAVE': 'On'})
        driver.ping()
        driver.close()

        # KStars asks for this after it connects
        driver = self.start()
        driver.send('Switch', 'CONFIG_PROCESS', {'CONFIG_LOAD': 'On'})
        driver.ping()
        self.assertEqual(driver.properties['CCD_DOWNLOAD_TIMEOUT'][2]['VALUE'], '90')
        self.assertEqual(driver.properties['CCD_FORCE_BLOB'][2]['Off'], 'On')
        self.assertEqual(driver.properties['CCD_ISO'][2]['ISO3'], 'On')

    def test_reconnect(self):
        driver = self.start()
        driver.reconnect()
        self.assertIn('CCD_ISO', driver.properties)

    def test_download_timeout(self):
        driver = self.start()
        self.assertEqual(driver.send('Number', 'CCD_DOWNLOAD_TIMEOUT', {'VALUE': 120})['VALUE'], '120')
        driver.ping()

    def test_auto_focus(self):
        driver = self.start()
        driver.send('Switch', 'Auto Focus', {'Set': 'On'}, ('Alert',))
        driver.ping()

    def test_sd_card_action(self):
        driver = self.start()
        for action in ('Ignore', 'Delete', 'Save'):
            with self.subTest(action):
                self.assertEqual(driver.send('Switch', 'CCD_SD_CARD_ACTION', {action: 'On'})[action], 'On')
        driver.ping()

    def test_capture_target(self):
        driver = self.start()
        # Ignoring the images selects the SD card. From then on, the target is defined on connecting.
        driver.send('Switch', 'CCD_SD_CARD_ACTION', {'Ignore': 'On'})
        driver.reconnect()
        self.assertEqual(driver.properties['CCD_CAPTURE_TARGET'][2]['SD Card'], 'On')
        self.assertEqual(driver.send('Switch', 'CCD_CAPTURE_TARGET', {'RAM': 'On'})['RAM'], 'On')
        driver.ping()

    def test_live_view(self):
        driver = self.start()
        driver.send('Switch', 'CCD_VIDEO_STREAM', {'STREAM_ON': 'On'}, ('Alert',))
        driver.ping()

    def test_exposure_fits(self):
        driver = self.start()
        self.prepare_exposure(driver)
        driver.send('Text', 'CCD_UPLOAD_FILE', {'PATH': self.image})
        self.expose(driver)
        image = base64.b64decode(driver.wait('CCD1')[2]['CCD1'])
        cards = {image[i:i + 8].decode().strip(): image[i + 10:i + 30].decode().strip() for i in range(0, 2880, 80)}
        self.assertEqual([cards[key] for key in ('SIMPLE', 'NAXIS1', 'NAXIS2')], ['T', '32', '16'])

    def test_exposure_native(self):
        driver = self.start()
        self.prepare_exposure(driver)
        driver.send('Text', 'CCD_UPLOAD_FILE', {'PATH': self.image})
        driver.send('Switch', 'CCD_TRANSFER_FORMAT', {'FORMAT_NATIVE': 'On'})
        self.expose(driver)
        self.assertEqual(base64.b64decode(driver.wait('CCD1')[2]['CCD1']), JPEG)

    def test_exposure_native_without_extension(self):
        driver = self.start()
        self.prepare_exposure(driver)
        image = self.home / 'image'
        image.write_bytes(JPEG)
        driver.send('Text', 'CCD_UPLOAD_FILE', {'PATH': image})
        driver.send('Switch', 'CCD_TRANSFER_FORMAT', {'FORMAT_NATIVE': 'On'})
        driver.send('Number', 'CCD_EXPOSURE', {'CCD_EXPOSURE_VALUE': 0.1}, ('Alert',))
        driver.ping()

    def test_exposure_without_file(self):
        for encoding in ('FORMAT_FITS', 'FORMAT_NATIVE'):
            with self.subTest(encoding):
                driver = self.start()
                self.prepare_exposure(driver)
                driver.send('Switch', 'CCD_TRANSFER_FORMAT', {encoding: 'On'})
                driver.send('Number', 'CCD_EXPOSURE', {'CCD_EXPOSURE_VALUE': 0.1}, ('Alert',))
                driver.ping()

    def test_exposure_ignored_image(self):
        driver = self.start()
        self.prepare_exposure(driver)
        driver.send('Switch', 'CCD_SD_CARD_ACTION', {'Ignore': 'On'})
        self.expose(driver)
        driver.ping()


if __name__ == '__main__':
    if len(sys.argv) < 2:
        sys.exit(__doc__)
    DRIVER = os.path.abspath(sys.argv.pop(1))
    unittest.main()
