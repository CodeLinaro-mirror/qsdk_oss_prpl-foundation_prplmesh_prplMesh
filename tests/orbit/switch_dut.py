#!/usr/bin/env python3
###############################################################
# SPDX-License-Identifier: BSD-2-Clause-Patent
# SPDX-FileCopyrightText: 2026 the prplMesh contributors (see AUTHORS.md)
# This code is subject to the terms of the BSD+Patent license.
# See LICENSE file for more details.
###############################################################
"""Switch the orbit test bed between Freedom and OSPv2.

Temporary workaround, to be removed after a future Orbit upgrade.

Freedom and OSPv2 share the orbit test bed, so only one of them can be
the device under test (DUT) at a time. Switching does two things:

1. Silence the other device over its serial console, so its radios
   don't interfere with the test:
       ba-cli 'X_PRPLWARE-COM_ProcessManager.PrplMesh.Enable=0'
       ba-cli 'X_PRPLWARE-COM_ProcessManager.PWHM.Enable=0'

2. Reboot the Raspberry Pi running the Airties Edge controller, then
   start the controller with the DUT's MAC as its local agent:
       cd /airties-edge/sbin/
       CONFIG_CONTROLLER_LOCAL_AGENT_MAC=<dut mac> ./airties-edge.run start
   and write the DUT's name to /tmp/orbit_dut on the Pi. If that file
   already names the DUT, the Pi is left as it is. /tmp is wiped when
   the Pi reboots, so the file only exists while the controller runs.

Examples:
    tests/orbit/switch_dut.py --dut freedom
    tests/orbit/switch_dut.py --dut urx_ospv2
"""

import argparse
import fcntl
import os
import re
import select
import subprocess
import sys
import termios
import time
import tty

DEVICES = {
    "freedom": {"mac": "e8:c7:cf:b1:35:c5", "serial": "/dev/freedom"},
    "urx_ospv2": {"mac": "a8:c2:46:3d:44:29", "serial": "/dev/urx_ospv2"},
}

PARAMETERS = [
    "X_PRPLWARE-COM_ProcessManager.PrplMesh.Enable",
    "X_PRPLWARE-COM_ProcessManager.PWHM.Enable",
]

CONTROLLER = "airties-edge"
CONTROLLER_DIR = "/airties-edge/sbin"
CONTROLLER_LOG = "/tmp/airties-edge-start.log"
CONTROLLER_DUT = "/tmp/orbit_dut"
REBOOT_TIMEOUT = 300

ANSI_ESCAPE = re.compile(r"\x1b\[[0-9;?]*[A-Za-z]")


def log(msg):
    print(f"[switch_dut] {msg}", flush=True)


class SerialConsole:
    """A shell on a serial console (115200 8N1). Console output is echoed to stdout."""

    def __init__(self, path):
        self.path = path
        self.counter = 0
        # Open non-blocking so that a missing carrier can't block, then
        # switch to blocking (reads wait in select() anyway):
        self.fd = os.open(path, os.O_RDWR | os.O_NOCTTY | os.O_NONBLOCK)
        tty.setraw(self.fd)
        attrs = termios.tcgetattr(self.fd)
        attrs[2] |= termios.CLOCAL | termios.CREAD  # cflag: ignore modem control lines
        attrs[4] = attrs[5] = termios.B115200      # ispeed, ospeed
        termios.tcsetattr(self.fd, termios.TCSANOW, attrs)
        fcntl.fcntl(self.fd, fcntl.F_SETFL, fcntl.fcntl(self.fd, fcntl.F_GETFL) & ~os.O_NONBLOCK)
        termios.tcflush(self.fd, termios.TCIFLUSH)

    def close(self):
        os.close(self.fd)

    def write(self, text):
        # One character at a time: serial consoles drop characters sent too fast.
        for char in text.encode():
            os.write(self.fd, bytes([char]))
            time.sleep(0.004)

    def read_until(self, pattern, timeout):
        """Read until the regex `pattern` shows up; return the match and the text before it."""
        regex = re.compile(pattern)
        data = ""
        deadline = time.monotonic() + timeout
        while not regex.search(data):
            remaining = deadline - time.monotonic()
            if remaining <= 0:
                raise TimeoutError(f"no '{pattern}' on {self.path} within {timeout}s")
            if select.select([self.fd], [], [], remaining)[0]:
                chunk = os.read(self.fd, 4096).decode(errors="replace")
                sys.stdout.write(chunk)
                sys.stdout.flush()
                data += chunk
        match = regex.search(data)
        return match, data[:match.start()]

    def run(self, command, timeout=30):
        """Run a shell command; return its exit code and output.

        The command is followed by a unique marker carrying its exit code.
        Waiting for that marker, rather than for a prompt, can't be fooled
        by stale prompts or by the echo of the typed command (which shows
        a literal '$?' where the output shows the number).
        """
        self.counter += 1
        marker = f"@@{self.counter}:"
        self.write(f'{command}; echo "{marker}$?@@"\n')
        match, output = self.read_until(rf"{marker}(\d+)@@", timeout)
        return int(match.group(1)), ANSI_ESCAPE.sub("", output)


def silence(name, dry_run):
    """Disable prplMesh and pWHM on a device over its serial console."""
    path = DEVICES[name]["serial"]
    if dry_run:
        for parameter in PARAMETERS:
            log(f"(dry run) on {path}: ba-cli '{parameter}=0'")
        return

    log(f"Silencing {name} over {path}")
    console = SerialConsole(path)
    try:
        # Interrupt whatever runs on the console, and press Enter (some
        # consoles ask for it to activate), then check there's a shell:
        console.write("\x03\n")
        time.sleep(1)
        try:
            # Also keeps kernel messages out of the command output:
            console.run("sysctl -w kernel.printk='0 4 1 7' > /dev/null", timeout=10)
        except TimeoutError:
            raise RuntimeError(f"no shell on {path}: is {name} booted, and not "
                               "waiting for a login or in u-boot?") from None
        for parameter in PARAMETERS:
            console.run(f"ba-cli '{parameter}=0'")
            # Read it back; ba-cli prints 'Path.Param=value':
            _, output = console.run(f"ba-cli '{parameter}?'")
            if not re.search(rf"{re.escape(parameter)}=0\b", output):
                raise RuntimeError(f"couldn't set {parameter}=0 on {name}")
    finally:
        console.close()
    print(flush=True)
    log(f"{name}: prplMesh and pWHM are disabled")


def ssh(command, timeout=30):
    """Run a command on the Raspberry Pi; return its exit code and output.

    Only stdout is captured: ssh's own messages (on stderr) go to the
    log, so they can't end up in values such as the boot ID.
    """
    result = subprocess.run(["ssh", "-n", "-o", "BatchMode=yes", "-o", "ConnectTimeout=5",
                             CONTROLLER, command],
                            stdout=subprocess.PIPE, text=True, timeout=timeout, check=False)
    return result.returncode, result.stdout.strip()


def boot_id():
    """The Pi's boot ID, which changes on every boot (None while it's unreachable)."""
    try:
        code, output = ssh("cat /proc/sys/kernel/random/boot_id", timeout=15)
    except subprocess.TimeoutExpired:
        return None
    return output if code == 0 else None


def restart_controller(dut, dry_run):
    """Reboot the Raspberry Pi, then start the controller with `dut` as its local agent.

    Skipped if the controller already runs for `dut`, as /tmp/orbit_dut says.
    """
    mac = DEVICES[dut]["mac"]
    start = (f"cd {CONTROLLER_DIR} && "
             f"CONFIG_CONTROLLER_LOCAL_AGENT_MAC={mac} ./airties-edge.run start")
    if dry_run:
        log(f"(dry run) on {CONTROLLER}: unless {CONTROLLER_DUT} says '{dut}': "
            f"reboot, then: {start}, then write '{dut}' to {CONTROLLER_DUT}")
        return

    old_boot_id = boot_id()
    if old_boot_id is None:
        raise RuntimeError(f"can't reach {CONTROLLER}: check that `ssh {CONTROLLER}` "
                           "works without a password")
    _, current_dut = ssh(f"cat {CONTROLLER_DUT} 2>/dev/null")
    if current_dut == dut:
        log(f"The controller on {CONTROLLER} already runs for {dut}, leaving it as it is")
        return

    log(f"Rebooting {CONTROLLER} (the controller ran for: {current_dut or 'nothing'})")
    try:
        # Remove the DUT file first, so a failed switch can't leave a stale one.
        # The connection drops, so the exit code means nothing.
        ssh(f"rm -f {CONTROLLER_DUT}; reboot", timeout=15)
    except subprocess.TimeoutExpired:
        pass
    log(f"Waiting for {CONTROLLER} to come back up")
    deadline = time.monotonic() + REBOOT_TIMEOUT
    while boot_id() in (None, old_boot_id):
        if time.monotonic() > deadline:
            raise RuntimeError(f"{CONTROLLER} didn't come back within {REBOOT_TIMEOUT}s")
        time.sleep(5)
    time.sleep(10)  # let it finish booting

    log(f"Starting the controller on {CONTROLLER} with local agent {mac}")
    # Log to a file: a daemon left holding our stdout would keep ssh from returning.
    code, output = ssh(f"{start} > {CONTROLLER_LOG} 2>&1; rc=$?; cat {CONTROLLER_LOG}; exit $rc",
                       timeout=180)
    print(output, flush=True)
    if code != 0:
        raise RuntimeError(f"starting the controller failed (exit code {code})")

    code, _ = ssh(f"echo {dut} > {CONTROLLER_DUT}")
    if code != 0:
        raise RuntimeError(f"couldn't write {CONTROLLER_DUT} on {CONTROLLER}")


def main():
    parser = argparse.ArgumentParser(
        description="Make Freedom or OSPv2 the device under test of the orbit test bed.")
    parser.add_argument("--dut", required=True, choices=DEVICES, help="the device to test")
    parser.add_argument("--dry-run", action="store_true", help="only print what would be done")
    args = parser.parse_args()

    other = next(name for name in DEVICES if name != args.dut)
    log(f"DUT: {args.dut} (MAC {DEVICES[args.dut]['mac']}), silencing {other}")
    try:
        silence(other, args.dry_run)
        restart_controller(args.dut, args.dry_run)
    except (RuntimeError, OSError, termios.error, subprocess.TimeoutExpired) as err:
        log(f"FAILED: {err}")
        sys.exit(1)
    log(f"Done: the orbit test bed is set up for {args.dut}")


if __name__ == "__main__":
    main()
