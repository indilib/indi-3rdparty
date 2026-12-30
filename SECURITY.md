# Security Policy

The drivers in this repository control real astronomical hardware (cameras, mounts, focusers, domes, roofs,
power units), often unattended overnight. A vulnerability here can mean more than a crash: it can mean equipment
moves, loses power, or is left in an unsafe state. We treat security reports accordingly.

## Supported versions

Only the most recently tagged release of INDI 3rd Party drivers receives security fixes. There are no
long-term-support branches; please upgrade to the latest release to get a fix.

## Reporting a vulnerability

**Please do not open a public GitHub issue or discuss the vulnerability in a public pull request, forum post, or
chat.**

Report it privately using GitHub's private vulnerability reporting:

1. Go to <https://github.com/indilib/indi-3rdparty/security>.
2. Click **"Report a vulnerability"**.
3. Name the affected driver or library, describe how to reproduce the problem, and its potential impact.
   Evidence from source review is welcome, but please say plainly whether it was compiled, run, or tested, and
   on what.

This opens a private GitHub Security Advisory visible only to you and the maintainers, with its own discussion
thread.

If the report concerns INDI Core (`indiserver`, the driver framework and its base classes, or the drivers in
[indilib/indi](https://github.com/indilib/indi)), please report it there instead using the same process. If
you're not sure which repository it belongs to, report it in either one and we'll sort it out.

## What to expect

- **Acknowledgement.** We aim to acknowledge a new report within a few days.
- **Triage and fix.** If confirmed, we develop and test a fix privately against the draft advisory, following the
  same testing bar as any other change (see [AGENTS.md](AGENTS.md) §5): automated tests at minimum, and a
  hardware test where the fix touches device communication.
- **Coordinated disclosure.** We keep the advisory private while the fix is prepared, then time its public
  disclosure, and the CVE it's assigned, to land together with the next tagged release that contains the fix, so
  a patched build is available at or before the moment details become public. For an actively exploited or
  unusually severe issue we may disclose sooner, independent of the release schedule.
- **Credit.** Reporters are credited by name or handle in the published advisory and in the commit that fixes
  the issue, unless you ask to stay anonymous.

## Scope

This policy covers the drivers in the `indi-*` directories and their packaging. Given what this software controls,
a report doesn't need to be a classic memory-safety bug to matter: anything that lets an unauthenticated network
client, a malicious device reply, or a crafted config file move, power, or otherwise take unintended control of
hardware is in scope and treated as high priority.

The vendor SDKs under `lib*/` are mostly binaries supplied by the manufacturers, and we can't fix them ourselves.
Please report a vulnerability in one to the manufacturer; tell us too, so we can ship their fixed SDK or work
around the problem in the driver. Drivers under `obsolete/` are no longer maintained and are out of scope.
