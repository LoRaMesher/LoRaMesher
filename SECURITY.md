# Security policy

## Reporting a vulnerability

Please do not open a public issue for a security problem.

Report it in private through GitHub:

1. Open the [Security tab](https://github.com/LoRaMesher/LoRaMesher/security) of this repository.
2. Choose **Report a vulnerability**. The direct link is
   <https://github.com/LoRaMesher/LoRaMesher/security/advisories/new>.
3. Describe what you found. The points below help us reproduce it.

Only the maintainers can read the report. The discussion, a fix and a
security advisory are prepared in that private thread, and you are credited
in the advisory unless you ask not to be.

## What to include

- The library version or commit, the board and the radio module.
- What an attacker needs: radio range only, a node that is already a member
  of the network, or physical access to a device.
- The steps or the frame bytes that trigger the problem. An input file for
  one of the harnesses in [test/fuzz](test/fuzz/README.md) is the most
  useful form.
- What happens: crash, reboot, wrong state, lost or forged data.

## Supported versions

Fixes go into the latest release. Older major versions get a fix only when
the maintainers decide that the problem is severe enough.

## What happens next

This project is maintained by volunteers. We read every report and answer as
soon as we can. Please give us reasonable time to publish a fix before you
disclose the problem.

## Scope

In scope: the code of this repository, which means the library in `src/`,
the examples and the build and CI configuration.

Out of scope: problems in RadioLib, in the ESP32 Arduino core or in ESP-IDF.
Please report those to their own projects.
