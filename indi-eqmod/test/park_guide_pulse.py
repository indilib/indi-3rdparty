#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
# Copyright (C) 2026 Jasem Mutlaq
"""Regression test: a guide pulse that is still running when a park starts must not cut the park short.

Before the fix, the end of a north or south pulse stopped the DEC motor on its way to the park position, and
ReadScopeStatus() compared only the RA encoder with the park position: the mount was reported as parked, which
tells a roof that it is safe to close, with DEC still far from it.

Also checked: a pulse requested during the park does not disturb it.

The driver runs its built-in simulator under a private indiserver, see reconnect_no_motion.py.

usage: park_guide_pulse.py <indi_eqmod_telescope> [indiserver]
"""
import os
import pathlib
import shutil
import subprocess
import sys
import tempfile
import time

from reconnect_no_motion import Client, SKELETONS, SOURCE, free_port

# PARKING_THRESHOLD in eqmodbase.h
THRESHOLD = 10


def pulse(client, axis, direction, ms):
    opposite = {'N': 'S', 'S': 'N', 'W': 'E', 'E': 'W'}[direction]
    client.number('TELESCOPE_TIMED_GUIDE_' + axis,
                  {'TIMED_GUIDE_' + direction: ms, 'TIMED_GUIDE_' + opposite: 0})


def park_state(client):
    park = client.prop('TELESCOPE_PARK')
    return park['values'].get('PARK'), park['state']


def check(client, what, before, during):
    """Point away from the park position, run before(), park, run during() and check where the mount parks."""
    if park_state(client)[0] == 'On':
        client.switch('TELESCOPE_PARK', 'UNPARK')
        client.wait(lambda: park_state(client)[0] == 'Off', 5, 'unpark')
    client.goto((client.lst() - 2) % 24, 45)
    client.wait(lambda: client.prop('EQUATORIAL_EOD_COORD')['state'] == 'Busy', 5, 'goto to start')
    client.wait(lambda: client.prop('EQUATORIAL_EOD_COORD')['state'] == 'Ok', 60, 'goto to finish')

    position = client.prop('TELESCOPE_PARK_POSITION')['values']
    target = float(position['PARK_RA']), float(position['PARK_DEC'])
    away = client.encoders()
    assert min(abs(a - t) for a, t in zip(away, target)) > 1000 * THRESHOLD, 'the goto did not move both axes'

    before()
    # The park request must find the pulse running.
    time.sleep(0.2)
    index = client.message_count()
    client.switch('TELESCOPE_PARK', 'PARK')
    client.wait(lambda: park_state(client) == ('On', 'Busy'), 5, 'park to start')
    during()
    client.wait(lambda: park_state(client) == ('On', 'Ok'), 60, 'park to finish')
    client.wait_update('CURRENTSTEPPERS')

    parked = client.encoders()
    offset = [abs(p - t) for p, t in zip(parked, target)]
    assert max(offset) <= THRESHOLD, '%s: reported parked at %s, park position is %s' % (what, parked, target)
    reparked = [m for m in client.messages_since(index) if 'reparking' in m]
    assert not reparked, '%s: the park was interrupted: %s' % (what, reparked)
    for name in ('TELESCOPE_TIMED_GUIDE_NS', 'TELESCOPE_TIMED_GUIDE_WE'):
        assert client.prop(name)['state'] != 'Busy', '%s: %s is still Busy' % (what, name)
    print('PASS: ' + what)


def main():
    driver = os.path.abspath(sys.argv[1])
    indiserver = sys.argv[2] if len(sys.argv) > 2 else 'indiserver'
    with tempfile.TemporaryDirectory(prefix='eqmod-park-') as directory:
        work = pathlib.Path(directory)
        (work / '.indi').mkdir()
        for skeleton in SKELETONS:
            shutil.copy(SOURCE / skeleton, work)
        port = free_port()
        env = dict(os.environ, HOME=directory, INDICONFIG=str(work / 'eqmod_config.xml'))
        env.pop('INDISKEL', None)
        log = open(work / 'server.log', 'w+')
        server = subprocess.Popen([indiserver, '-u', '/tmp/eqmod-park-%d' % os.getpid(), '-p', str(port), driver],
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
            client.number('GEOGRAPHIC_COORD', {'LAT': 29.1, 'LONG': 48.0, 'ELEV': 10})
            client.wait(lambda: abs(float(client.prop('GEOGRAPHIC_COORD')['values']['LAT']) - 29.1) < 0.01, 5,
                        'site location')

            def nothing():
                pass

            check(client, 'north pulse running', lambda: pulse(client, 'NS', 'N', 1500), nothing)
            check(client, 'west pulse running', lambda: pulse(client, 'WE', 'W', 1500), nothing)
            check(client, 'pulse requested while parking', nothing, lambda: pulse(client, 'NS', 'N', 500))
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
