#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
# Copyright (C) 2026 Ryan Clinton
"""Regression test: a mount that is aborted during a guide pulse must stay stopped.

Before the fix, Abort() stopped the motors but left the timer of the pulse running. When it ended, it started RA
at the tracking rate again, with the mount reported as not tracking.

The driver runs its built-in simulator under a private indiserver, see reconnect_no_motion.py.

usage: abort_guide_pulse.py <indi_eqmod_telescope> [indiserver]
"""
import os
import pathlib
import shutil
import subprocess
import sys
import tempfile
import time

from reconnect_no_motion import Client, SKELETONS, SOURCE, free_port

PULSE_MS = 1500


def tracking(client):
    return client.prop('TELESCOPE_TRACK_STATE')['values'].get('TRACK_ON') == 'On'


def aborted(client, axis, direction, opposite):
    """Track, start a pulse, abort during it, and watch until well after the pulse would have ended."""
    name = 'TELESCOPE_TIMED_GUIDE_' + axis
    client.switch('TELESCOPE_TRACK_STATE', 'TRACK_ON')
    client.wait(lambda: tracking(client), 5, 'tracking')
    before = client.encoders()
    client.wait(lambda: client.encoders()[0] != before[0], 5, 'RA to track')
    client.number(name, {'TIMED_GUIDE_' + direction: PULSE_MS, 'TIMED_GUIDE_' + opposite: 0})
    client.wait(lambda: client.prop(name)['state'] == 'Busy', 5, 'the pulse')
    count = client.update_count('TELESCOPE_ABORT_MOTION')
    client.switch('TELESCOPE_ABORT_MOTION', 'ABORT')
    client.wait(lambda: client.update_count('TELESCOPE_ABORT_MOTION') > count, 5, 'abort')
    assert client.prop(name)['state'] != 'Busy', '%s is still Busy after the abort' % name
    # Two readings: the first may have been taken before the motors had stopped.
    client.wait_update('CURRENTSTEPPERS')
    client.wait_update('CURRENTSTEPPERS')
    positions = set()
    deadline = time.monotonic() + PULSE_MS / 1000 + 3
    while time.monotonic() < deadline:
        positions.add(client.encoders())
        time.sleep(0.1)
    assert not tracking(client), 'reported as tracking after the abort'
    assert len(positions) == 1, 'the mount moved after the abort: %s' % sorted(positions)
    print('PASS: aborted during a pulse, ' + direction)


def main():
    driver = os.path.abspath(sys.argv[1])
    indiserver = sys.argv[2] if len(sys.argv) > 2 else 'indiserver'
    with tempfile.TemporaryDirectory(prefix='eqmod-abort-') as directory:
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
            client.wait(lambda: client.prop('TELESCOPE_PARK') is not None, 10, 'the park state')
            client.switch('TELESCOPE_PARK', 'UNPARK')
            client.wait(lambda: client.prop('TELESCOPE_PARK')['values'].get('UNPARK') == 'On', 5, 'unpark')
            aborted(client, 'WE', 'W', 'E')
            aborted(client, 'NS', 'N', 'S')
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
