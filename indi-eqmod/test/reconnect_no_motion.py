#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
# Copyright (C) 2026 Jasem Mutlaq
"""Regression test: a goto interrupted by a client disconnect must not resume at the next connect.

Before the fix, EQMod::Disconnect() left gotoparams.completed false. At the next connection
ReadScopeStatus() found the motors stopped, took it as the end of a goto step ("Iterative Goto (1)")
and slewed the mount to the old target without any request.

The driver runs its built-in simulator (SIMULATION on) under a private indiserver on a free port,
with HOME and INDICONFIG in a temporary directory: no serial port, no network, no user files.

usage: reconnect_no_motion.py <indi_eqmod_telescope> [indiserver]
"""
import os
import pathlib
import re
import shutil
import socket
import subprocess
import sys
import tempfile
import threading
import time
import xml.etree.ElementTree as ET

DEVICE = 'EQMod Mount'
SOURCE = pathlib.Path(__file__).resolve().parent.parent
SKELETONS = ['indi_eqmod_sk.xml', 'simulator/indi_eqmod_simulator_sk.xml', 'align/indi_align_sk.xml',
             'scope-limits/indi_eqmod_scope_limits_sk.xml']
# The driver polls once per second; the bug showed at the first poll after the connection.
OBSERVE_SECONDS = 4.0


class Client:
    def __init__(self, port):
        deadline = time.monotonic() + 10
        while True:
            try:
                self.sock = socket.create_connection(('127.0.0.1', port), timeout=0.5)
                break
            except OSError:
                if time.monotonic() > deadline:
                    raise
                time.sleep(0.05)
        self.sock.settimeout(None)
        self.lock = threading.Lock()
        self.props = {}
        self.updates = {}
        self.messages = []
        self.parser = ET.XMLPullParser(['start', 'end'])
        self.parser.feed('<stream>')
        self.depth = 0
        threading.Thread(target=self._read, daemon=True).start()
        self.send('<getProperties version="1.7"/>')

    def send(self, text):
        self.sock.sendall(text.encode())

    def _read(self):
        while True:
            try:
                data = self.sock.recv(65536)
            except OSError:
                return
            if not data:
                return
            self.parser.feed(data.decode(errors='replace'))
            for event, element in self.parser.read_events():
                if event == 'start':
                    self.depth += 1
                    continue
                self.depth -= 1
                if self.depth == 1:
                    self._handle(element)
                    element.clear()

    def _handle(self, element):
        name = element.get('name')
        with self.lock:
            if element.get('message'):
                self.messages.append(element.get('message'))
            if element.get('device') != DEVICE or name is None:
                return
            if element.tag == 'delProperty':
                self.props.pop(name, None)
                return
            prop = self.props.setdefault(name, {'state': None, 'values': {}})
            if element.get('state'):
                prop['state'] = element.get('state')
            for child in element:
                prop['values'][child.get('name')] = (child.text or '').strip()
            self.updates[name] = self.updates.get(name, 0) + 1

    def prop(self, name):
        with self.lock:
            prop = self.props.get(name)
            return None if prop is None else {'state': prop['state'], 'values': dict(prop['values'])}

    def message_count(self):
        with self.lock:
            return len(self.messages)

    def messages_since(self, index):
        with self.lock:
            return list(self.messages[index:])

    def log_commands(self):
        """Have the driver report each command it sends to the motor controller."""
        self.switch('DEBUG', 'ENABLE')
        # The level the driver calls "Serial Port".
        for name, level in (('DEBUG_LEVEL', 'DBG_EXTRA_3'), ('LOGGING_LEVEL', 'LOG_EXTRA_3')):
            self.wait(lambda: self.prop(name) is not None, 5, name)
            self.switch(name, level)
        self.wait(lambda: self.commands_since(0, 'j'), 5, 'the commands to be reported')

    def commands_since(self, index, letters):
        """The commands of these kinds sent since then (skywatcher.h: G mode, I speed, J start, K stop, j position)."""
        return [m for m in self.messages_since(index) if re.search('dispatch_command: ":[%s]' % letters, m)]

    def wait(self, condition, timeout, what):
        deadline = time.monotonic() + timeout
        while time.monotonic() < deadline:
            if condition():
                return
            time.sleep(0.05)
        raise AssertionError('timeout waiting for ' + what)

    def switch(self, name, element):
        self.send('<newSwitchVector device="%s" name="%s"><oneSwitch name="%s">On</oneSwitch></newSwitchVector>'
                  % (DEVICE, name, element))

    def number(self, name, values):
        body = ''.join('<oneNumber name="%s">%s</oneNumber>' % item for item in values.items())
        self.send('<newNumberVector device="%s" name="%s">%s</newNumberVector>' % (DEVICE, name, body))

    def update_count(self, name):
        with self.lock:
            return self.updates.get(name, 0)

    def wait_update(self, name, timeout=10):
        count = self.update_count(name)
        self.wait(lambda: self.update_count(name) > count, timeout, 'an update of ' + name)

    def encoders(self):
        prop = self.prop('CURRENTSTEPPERS')
        return float(prop['values']['RAStepsCurrent']), float(prop['values']['DEStepsCurrent'])

    def connect(self):
        self.switch('CONNECTION', 'CONNECT')
        self.wait(lambda: self.prop('CURRENTSTEPPERS') is not None, 20, 'connection')
        # The definition carries the skeleton or last values: wait for a reading from the mount
        self.wait_update('CURRENTSTEPPERS', 10)

    def disconnect(self):
        self.switch('CONNECTION', 'DISCONNECT')
        self.wait(lambda: self.prop('CURRENTSTEPPERS') is None, 20, 'disconnection')

    def goto(self, ra, dec):
        self.switch('ON_COORD_SET', 'TRACK')
        self.number('EQUATORIAL_EOD_COORD', {'RA': '%.6f' % ra, 'DEC': '%.6f' % dec})

    def lst(self):
        return float(self.prop('TIME_LST')['values']['LST'])


def free_port():
    with socket.socket() as probe:
        probe.bind(('127.0.0.1', 0))
        return probe.getsockname()[1]


def main():
    driver = os.path.abspath(sys.argv[1])
    indiserver = sys.argv[2] if len(sys.argv) > 2 else 'indiserver'
    with tempfile.TemporaryDirectory(prefix='eqmod-reconnect-') as directory:
        work = pathlib.Path(directory)
        (work / '.indi').mkdir()
        for skeleton in SKELETONS:
            shutil.copy(SOURCE / skeleton, work)
        port = free_port()
        env = dict(os.environ, HOME=directory, INDICONFIG=str(work / 'eqmod_config.xml'))
        env.pop('INDISKEL', None)
        log = open(work / 'server.log', 'w+')
        server = subprocess.Popen([indiserver, '-u', '/tmp/eqmod-reconnect-%d' % os.getpid(), '-p', str(port), driver],
                                  cwd=directory, env=env, stdout=log, stderr=log)
        try:
            client = Client(port)
            client.wait(lambda: client.prop('SIMULATION') and client.prop('DEVICE_AUTO_SEARCH'), 15, 'driver')
            client.switch('DEVICE_AUTO_SEARCH', 'INDI_DISABLED')
            client.wait(lambda: client.prop('DEVICE_AUTO_SEARCH')['values'].get('INDI_DISABLED') == 'On', 5, 'no search')
            client.switch('SIMULATION', 'ENABLE')
            client.wait(lambda: client.prop('SIMULATION')['values'].get('ENABLE') == 'On', 5, 'simulation')
            client.connect()
            client.wait(lambda: client.prop('TIME_LST') is not None, 10, 'LST')
            # A site where the targets below are well above the horizon
            client.number('GEOGRAPHIC_COORD', {'LAT': 29.1, 'LONG': 48.0, 'ELEV': 10})
            client.wait(lambda: abs(float(client.prop('GEOGRAPHIC_COORD')['values']['LAT']) - 29.1) < 0.01, 5,
                        'site location')
            park = client.prop('TELESCOPE_PARK')
            if park and park['values'].get('PARK') == 'On':
                client.switch('TELESCOPE_PARK', 'UNPARK')
                client.wait(lambda: client.prop('TELESCOPE_PARK')['values'].get('UNPARK') == 'On', 5, 'unpark')

            # 1. Start a long goto from the home position (pole) and disconnect while it runs.
            start = client.encoders()
            index = client.message_count()
            client.goto((client.lst() - 2) % 24, 30)
            client.wait(lambda: client.prop('EQUATORIAL_EOD_COORD')['state'] == 'Busy', 5, 'goto to be accepted')
            client.wait(lambda: client.encoders() != start, 10, 'goto to start moving')
            refused = [m for m in client.messages_since(index) if 'WARNING' in m or 'ERROR' in m]
            assert not refused, 'goto was not started cleanly: %s' % refused
            assert client.prop('EQUATORIAL_EOD_COORD')['state'] == 'Busy', 'goto ended before the disconnect'
            client.disconnect()

            # 2. Reconnect: nothing may move and no goto may be in progress.
            first = client.message_count()
            client.connect()
            positions = set()
            deadline = time.monotonic() + OBSERVE_SECONDS
            while time.monotonic() < deadline:
                positions.add(client.encoders())
                time.sleep(0.1)
            after = client.messages_since(first)
            resumed = [m for m in after if 'Iterative Goto' in m or 'Iterative goto' in m]
            state = client.prop('EQUATORIAL_EOD_COORD')['state']
            assert not resumed, 'goto resumed after reconnect: %s' % resumed
            assert len(positions) == 1, 'mount moved after reconnect: %s' % sorted(positions)
            assert state != 'Busy', 'EQUATORIAL_EOD_COORD is Busy after reconnect'

            # 3. A new goto after the reconnect still runs to completion.
            client.goto((client.lst() - 1) % 24, 40)
            client.wait(lambda: client.prop('EQUATORIAL_EOD_COORD')['state'] == 'Busy', 5, 'new goto to start')
            client.wait(lambda: client.prop('EQUATORIAL_EOD_COORD')['state'] == 'Ok', 60, 'new goto to finish')
            client.disconnect()
            print('PASS: no motion after reconnect, new goto completed')
        except BaseException:
            log.flush()
            log.seek(0)
            sys.stderr.write(log.read()[-4000:])
            raise
        finally:
            server.terminate()
            try:
                server.wait(timeout=5)
            except subprocess.TimeoutExpired:
                server.kill()


if __name__ == '__main__':
    main()
