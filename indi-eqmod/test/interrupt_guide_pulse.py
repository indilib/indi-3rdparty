#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
# Copyright (C) 2026 Jasem Mutlaq
"""Regression test: a guide pulse must not outlive a request to stop tracking, or a goto.

Before the fix, the timer of a pulse that was still running went on after either request:
- tracking switched off: the end of a west or east pulse started RA at the tracking rate again, with the mount
  reported as not tracking.
- goto: the end of a north or south pulse stopped DEC on its way to the target, and the goto needed another slew to
  get there. The end of a west or east pulse tried to set the tracking rate on RA while it was slewing.

The driver runs its built-in simulator under a private indiserver, see reconnect_no_motion.py.

usage: interrupt_guide_pulse.py <indi_eqmod_telescope> [indiserver]
"""
import os
import pathlib
import re
import shutil
import subprocess
import sys
import tempfile
import time

from reconnect_no_motion import Client, SKELETONS, SOURCE, free_port

PULSE_MS = 1500
# What the first slew of an undisturbed goto may leave to correct, in arcseconds.
MAX_REMAINING = 600


def tracking(client):
    return client.prop('TELESCOPE_TRACK_STATE')['values'].get('TRACK_ON') == 'On'


def start_pulse(client, axis, direction):
    """Track and start a pulse. Returns the name of the pulse property."""
    if not tracking(client):
        client.switch('TELESCOPE_TRACK_STATE', 'TRACK_ON')
        client.wait(lambda: tracking(client), 5, 'tracking')
    name = 'TELESCOPE_TIMED_GUIDE_' + axis
    opposite = {'N': 'S', 'S': 'N', 'W': 'E', 'E': 'W'}[direction]
    client.number(name, {'TIMED_GUIDE_' + direction: PULSE_MS, 'TIMED_GUIDE_' + opposite: 0})
    client.wait(lambda: client.prop(name)['state'] == 'Busy', 5, 'the pulse')
    return name


def tracking_off(client, axis, direction):
    """Switch tracking off during a pulse, and watch until well after the pulse would have ended."""
    name = start_pulse(client, axis, direction)
    client.switch('TELESCOPE_TRACK_STATE', 'TRACK_OFF')
    client.wait(lambda: not tracking(client), 5, 'tracking to stop')
    # Two readings: the first may have been taken before the motors had stopped.
    client.wait_update('CURRENTSTEPPERS')
    client.wait_update('CURRENTSTEPPERS')
    positions = set()
    deadline = time.monotonic() + PULSE_MS / 1000 + 3
    while time.monotonic() < deadline:
        positions.add(client.encoders())
        time.sleep(0.1)
    assert client.prop(name)['state'] != 'Busy', '%s is still Busy with tracking off' % name
    assert not tracking(client), 'reported as tracking after tracking was switched off'
    assert len(positions) == 1, 'the mount moved with tracking off: %s' % sorted(positions)
    print('PASS: tracking switched off during a pulse, ' + direction)


def goto(client, axis, direction, hours, dec):
    """Start a goto during a pulse: its first slew must take both axes to the target, undisturbed."""
    name = start_pulse(client, axis, direction)
    index = client.message_count()
    client.goto((client.lst() - hours) % 24, dec)
    client.wait(lambda: client.prop('EQUATORIAL_EOD_COORD')['state'] == 'Busy', 5, 'goto to start')
    client.wait(lambda: client.prop('EQUATORIAL_EOD_COORD')['state'] == 'Ok', 60, 'goto to finish')
    messages = client.messages_since(index)
    remaining = [tuple(map(float, m)) for m in
                 re.findall(r'Iterative Goto \(\d+\): RA diff = (\S+) arcsecs DE diff = (\S+) arcsecs',
                            '\n'.join(messages))]
    assert remaining, 'no report of the end of the first slew'
    assert max(map(abs, remaining[0])) < MAX_REMAINING, \
        '%s: the first slew was cut short, RA and DE still to go: %s arcsec' % (direction, remaining[0])
    disturbed = [m for m in messages if 'Can not change rate while motor is running' in m]
    assert not disturbed, '%s: the end of the pulse interfered with the slew: %s' % (direction, disturbed)
    assert client.prop(name)['state'] != 'Busy', '%s is still Busy after the goto' % name
    assert tracking(client), 'not tracking after the goto'
    print('PASS: goto during a pulse, ' + direction)


def main():
    driver = os.path.abspath(sys.argv[1])
    indiserver = sys.argv[2] if len(sys.argv) > 2 else 'indiserver'
    # Cases to run, all by default
    cases = sys.argv[3:] or ['off-W', 'off-N', 'goto-N', 'goto-W']
    with tempfile.TemporaryDirectory(prefix='eqmod-interrupt-') as directory:
        work = pathlib.Path(directory)
        (work / '.indi').mkdir()
        for skeleton in SKELETONS:
            shutil.copy(SOURCE / skeleton, work)
        port = free_port()
        env = dict(os.environ, HOME=directory, INDICONFIG=str(work / 'eqmod_config.xml'))
        env.pop('INDISKEL', None)
        log = open(work / 'server.log', 'w+')
        server = subprocess.Popen([indiserver, '-u', str(work / 'socket'), '-p', str(port), driver],
                                  cwd=directory, env=env, stdout=log, stderr=log)
        try:
            client = Client(port)
            client.wait(lambda: client.prop('SIMULATION') and client.prop('DEVICE_AUTO_SEARCH'), 15, 'driver')
            client.switch('DEVICE_AUTO_SEARCH', 'INDI_DISABLED')
            client.wait(lambda: client.prop('DEVICE_AUTO_SEARCH')['values'].get('INDI_DISABLED') == 'On', 5, 'no search')
            client.switch('SIMULATION', 'ENABLE')
            client.wait(lambda: client.prop('SIMULATION')['values'].get('ENABLE') == 'On', 5, 'simulation')
            client.connect()
            client.wait(lambda: client.prop('TIME_LST') and client.prop('TELESCOPE_PARK'), 10, 'LST and park state')
            client.number('GEOGRAPHIC_COORD', {'LAT': 29.1, 'LONG': 48.0, 'ELEV': 10})
            client.wait(lambda: abs(float(client.prop('GEOGRAPHIC_COORD')['values']['LAT']) - 29.1) < 0.01, 5,
                        'site location')
            # The sidereal time published so far is that of the previous longitude.
            client.wait_update('TIME_LST')
            client.switch('TELESCOPE_PARK', 'UNPARK')
            client.wait(lambda: client.prop('TELESCOPE_PARK')['values'].get('UNPARK') == 'On', 5, 'unpark')
            run = {
                'off-W': lambda: tracking_off(client, 'WE', 'W'),
                'off-N': lambda: tracking_off(client, 'NS', 'N'),
                'goto-N': lambda: goto(client, 'NS', 'N', 2, 45),
                'goto-W': lambda: goto(client, 'WE', 'W', -3, 30),
            }
            for case in cases:
                run[case]()
            client.disconnect()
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
