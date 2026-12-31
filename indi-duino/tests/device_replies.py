#!/usr/bin/env python3
# SPDX-FileCopyrightText: 2026 Jasem Mutlaq <mutlaqja@ikarustech.com>
# SPDX-License-Identifier: GPL-2.0-or-later
"""Replies and addresses that are longer than the drivers expect, and texts of a device that look like a format.

The driver runs on its own, without an indiserver: the test is its client. The device is a web server on the local
host, a pseudo terminal or a Firmata board on a TCP port. Its replies have the format of the firmware in
devices/Firmwares (weatherradio, powerbox) and of the Firmata protocol.

usage: device_replies.py <driver> <case>
"""
import http.server
import json
import os
import pathlib
import pty
import re
import socket
import subprocess
import sys
import tempfile
import threading
import time
import tty

FORMAT = 'humidity 100%s%s%s%s%n%n%n%n'
# As sent by a station with many sensors: valid, and longer than the 512 characters there was room for
LONG_CONFIG = {'Sensor%02d' % i: {'pin': i, 'type': 'BME280', 'enabled': True} for i in range(40)}
STATUS = {'status': {'Switch 1': {'power': 'on'}, 'Switch 2': {'power': 'off'},
                     'PWM 1': {'power': 'off', 'duty cycle': 10}, 'PWM 2': {'power': 'off', 'duty cycle': 20}}}


def line(data):
    return json.dumps(data, separators=(',', ':')).encode() + b'\n'


def station(case):
    """Replies of a weather station to the commands v(ersion), c(onfig) and w(eather)."""
    replies = {'v': line({'version': '1.17'}), 'c': line({'config': {'Sensor01': {'pin': 1}}}),
               'w': line({'weather': {'BME280': {'init': True, 'Temp': 12.5}}})}
    if case == 'long':
        replies['c'] = line({'config': LONG_CONFIG})
        assert 1500 < len(replies['c']) < 4000
    elif case == 'huge':
        replies['w'] = b'{"weather":"' + b'A' * 100000 + b'"}\n'
    elif case == 'message':
        replies['c'] += line({'message': {'type': 'info', 'text': FORMAT}})
    return replies


def web_server(replies):
    class Handler(http.server.BaseHTTPRequestHandler):
        def do_GET(self):
            body = replies.get(self.path[1:2], b'')
            self.send_response(200)
            self.send_header('Content-Length', str(len(body)))
            self.end_headers()
            try:
                self.wfile.write(body)
            except OSError:
                pass  # The driver stops reading a reply that is too long

        def log_message(self, *args):
            pass

    server = http.server.ThreadingHTTPServer(('127.0.0.1', 0), Handler)
    threading.Thread(target=server.serve_forever, daemon=True).start()
    return server.server_address[1]


def serial_device(replies):
    """A device on a pseudo terminal that replies to lines. The first character of a line is the command."""
    master, slave = pty.openpty()
    tty.setraw(master)
    tty.setraw(slave)

    def serve():
        data = b''
        while True:
            data += os.read(master, 100)
            while b'\n' in data:
                command, data = data.split(b'\n', 1)
                reply = replies.get(command[:1].decode(), b'')
                while reply:
                    reply = reply[os.write(master, reply[:1000]):]

    threading.Thread(target=serve, daemon=True).start()
    return os.ttyname(slave)


def firmata_board(name):
    listener = socket.create_server(('127.0.0.1', 0))
    pins = 20
    replies = {0x79: bytes([0xF0, 0x79, 2, 5]) + b''.join(bytes([c & 0x7F, c >> 7]) for c in name.encode()) + b'\xF7',
               0x6B: bytes([0xF0, 0x6C]) + bytes([0, 1, 1, 1, 0x7F]) * pins + b'\xF7',
               0x69: bytes([0xF0, 0x6A]) + bytes([0x7F]) * pins + b'\xF7'}

    def serve():
        connection = listener.accept()[0]
        data = b''
        while True:
            chunk = connection.recv(1000)
            if not chunk:
                return
            data += chunk
            while b'\xF7' in data:
                message, data = data.split(b'\xF7', 1)
                message = message[message.rfind(b'\xF0'):]
                if message[1] == 0x6D:  # state of a pin
                    connection.sendall(bytes([0xF0, 0x6E, message[2], 0, 0, 0xF7]))
                elif message[1] in replies:
                    connection.sendall(replies[message[1]])

    threading.Thread(target=serve, daemon=True).start()
    return listener.getsockname()[1]


class Driver:
    running = None

    def __init__(self, executable, name, folder, **environment):
        self.name = name
        self.output = ''
        self.log = open(pathlib.Path(folder) / 'driver.log', 'w+')
        env = dict(os.environ, HOME=folder, INDICONFIG=folder + '/config.xml', INDIDEV=name, **environment)
        self.process = subprocess.Popen([executable], env=env, cwd=folder, stdin=subprocess.PIPE,
                                        stdout=subprocess.PIPE, stderr=self.log)
        Driver.running = self
        threading.Thread(target=self.read, daemon=True).start()
        self.send('<getProperties version="1.7"/>')
        self.wait("name='CONNECTION'")

    def read(self):
        for data in iter(lambda: self.process.stdout.read1(65536), b''):
            self.output += data.decode(errors='replace')

    def send(self, text):
        self.process.stdin.write(text.encode())
        self.process.stdin.flush()

    def set(self, kind, name, **values):
        """Send new values and return where in the output the answer starts."""
        start = len(self.output)
        self.send('<new%sVector device="%s" name="%s">%s</new%sVector>' % (kind, self.name, name, ''.join(
            '<one%s name="%s">%s</one%s>' % (kind, key, value, kind) for key, value in values.items()), kind))
        return start

    def wait(self, text, start=0, timeout=20):
        deadline = time.monotonic() + timeout
        while text not in self.output[start:]:
            assert self.process.poll() is None, 'the driver ended with %s' % self.process.poll()
            assert time.monotonic() < deadline, 'timeout waiting for ' + text
            time.sleep(.02)

    def connect_tcp(self, port, before=lambda: None):
        self.set('Switch', 'CONNECTION_MODE', CONNECTION_TCP='On')
        self.wait("name='DEVICE_ADDRESS'")
        before()
        self.set('Text', 'DEVICE_ADDRESS', ADDRESS='127.0.0.1', PORT=port)
        return self.set('Switch', 'CONNECTION', CONNECT='On')

    def connect_serial(self, port):
        self.wait("name='DEVICE_AUTO_SEARCH'")
        self.set('Switch', 'DEVICE_AUTO_SEARCH', INDI_DISABLED='On')
        self.set('Text', 'DEVICE_PORT', PORT=port)
        return self.set('Switch', 'CONNECTION', CONNECT='On')

    def check_alive(self):
        """The driver still answers."""
        start = len(self.output)
        self.send('<getProperties version="1.7"/>')
        self.wait("name='CONNECTION'", start)


def weather_radio(executable, folder, connection, case):
    driver = Driver(executable, 'Weather Radio', folder)
    replies = station(case)

    def long_address():
        if case == 'address':
            driver.set('Text', 'DEVICE_ADDRESS', ADDRESS='A' * 60000, PORT='1' * 60000)
            driver.check_alive()

    if connection == 'http':
        driver.connect_tcp(web_server(replies), long_address)
    else:
        driver.connect_serial(serial_device(replies))
    # This is the last reply before the driver is connected
    driver.wait('Firmware config: Sensor01::pin = 1')
    if case == 'long':
        driver.wait('Firmware config: Sensor39::type = BME280')
    elif case == 'message':
        driver.wait(FORMAT)
    elif case == 'huge':
        driver.wait('HTTP request to 127.0.0.1 failed' if connection == 'http' else 'Ignoring a response')
    else:
        driver.wait('12.5')
    return driver


def power_box(executable, folder):
    driver = Driver(executable, 'Arduino Power Box', folder)
    replies = {'i': line(STATUS), 's': b'{"status":"' + b'A' * 20000 + b'"}\n'}
    driver.connect_serial(serial_device(replies))
    driver.wait("name='POWER_PORT_1'")
    driver.set('Switch', 'POWER_PORT_1', POWER_OFF='On')
    driver.wait('Ignoring a response')
    return driver


def arduino(executable, folder):
    skeleton = pathlib.Path(__file__).resolve().parent.parent / 'devices' / 'simple_switcher_sk.xml'
    driver = Driver(executable, 'Arduino', folder, INDISKEL=str(skeleton))
    driver.set('Switch', 'DEBUG', ENABLE='On')
    driver.wait("name='DEBUG_LEVEL'")
    driver.set('Switch', 'DEBUG_LEVEL', DBG_DEBUG='On')
    driver.connect_tcp(firmata_board(FORMAT))
    driver.wait('FIRMWARE:' + FORMAT)
    driver.wait('Arduino board connected')
    return driver


def main():
    executable, case = os.path.abspath(sys.argv[1]), sys.argv[2]
    with tempfile.TemporaryDirectory(prefix='duino-') as folder:
        os.mkdir(folder + '/.indi')
        try:
            if case == 'powerbox':
                power_box(executable, folder)
            elif case == 'arduino':
                arduino(executable, folder)
            else:
                weather_radio(executable, folder, *case.split('-'))
            Driver.running.check_alive()
            print('PASS: ' + case)
        except (AssertionError, OSError) as error:
            driver = Driver.running
            time.sleep(.2)
            print('FAIL: %s: %s (exit code %s)' % (case, error, driver.process.poll()))
            print('\n'.join(re.findall(r"message='([^']{0,200})", driver.output)[-10:]))
            driver.log.seek(0)
            print(driver.log.read()[-3000:])
            return 1
        finally:
            Driver.running.process.kill()
            Driver.running.process.wait()
    return 0


if __name__ == '__main__':
    sys.exit(main())
