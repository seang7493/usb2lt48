#!/usr/bin/env python3
"""Find out which parallel port pins reset a LabTool-48XP.

For a PC with a real parallel port, running Linux. Nothing to install or
compile. Read README.md first, then, with the chip socket EMPTY:

    sudo python3 xp_reset_test.py

How a reset is noticed: the script sends the first byte of an Echo
command (4Ch) and stops, so the programmer waits for the byte to echo.
Then it pulls the pins under test low for a while, waits, and starts a new
echo with 4Ch.

  - No reset: the programmer takes the new 4Ch as the byte to echo, and
    sends 4Ch back.
  - Reset: the programmer has forgotten the old command, takes 4Ch as the
    start of a new one, and the new echo works.

nWrite (pin 1) stays high while the pins are pulled, so no byte is written
then. The only command sent is Echo.
"""

import argparse
import glob
import os
import platform
import sys
import time

# Control register values, as the 48XP's own software writes them. Bits 0
# (pin 1), 1 (pin 14) and 3 (pin 17) are inverted on the pins, bit 2 (pin
# 16) is not. Bit 5 makes the data lines inputs.
IDLE_IN = 0xE4          # all four control pins high, data lines are inputs
IDLE_OUT = 0xC4         # all four control pins high, data lines are driven
COMMAND_STROBE = 0xCD   # pins 1 and 17 low: write a Command Mode byte
READ_STROBE = 0xE6      # pin 14 low: read a byte
PIN14 = 0x02            # exclusive-or with IDLE_IN pulls the pin low
PIN16 = 0x04
PIN17 = 0x08

ECR_BYTE_MODE = 0x34    # plain bidirectional port, no interrupts

READY_MASK = 0xA0       # pin 11 low (bit 7 is inverted) and pin 12 high
READY_TIMEOUT = 2.0     # seconds
SETTLE = 1.0            # after the pins are released; an LT48 restarts in 0.35 s

ECHO = 0x4C
PROBE = 0x5A            # any byte that is not 4Ch

STRAIGHT = 0.3          # seconds a pin is held low

# Name, and steps: which pins are low, for how many seconds.
TESTS = [
    ("nothing (this must not reset it)", [(0, STRAIGHT)]),
    ("pin 16 (nInit)", [(PIN16, STRAIGHT)]),
    ("pin 14 (nDStrb)", [(PIN14, STRAIGHT)]),
    ("pin 17 (nAStrb)", [(PIN17, STRAIGHT)]),
    ("pins 14 + 17", [(PIN14 | PIN17, STRAIGHT)]),
    ("pins 14 + 16", [(PIN14 | PIN16, STRAIGHT)]),
    ("pins 17 + 16", [(PIN17 | PIN16, STRAIGHT)]),
    ("pins 14 + 17 + 16 together", [(PIN14 | PIN17 | PIN16, STRAIGHT)]),
    ("the software's own: 16 pulsed inside 14 + 17",
     [(PIN14 | PIN17, 0.1), (PIN14 | PIN17 | PIN16, 0.3), (PIN14 | PIN17, 0.1)]),
]


class Problem(Exception):
    """Something the tester has to know about; ends the run."""


class DevPort:
    """The PC's I/O ports, through Linux's /dev/port."""

    def __init__(self):
        try:
            self.fd = os.open("/dev/port", os.O_RDWR)
        except FileNotFoundError:
            raise Problem("There is no /dev/port here. This needs Linux on a PC.")
        except PermissionError:
            if os.geteuid() != 0:
                raise Problem("Start it with sudo: sudo python3 xp_reset_test.py")
            raise Problem("Linux refuses access to the port. Secure Boot does "
                          "that: switch it off in the BIOS setup.")

    def read(self, address):
        return os.pread(self.fd, 1, address)[0]

    def write(self, address, value):
        os.pwrite(self.fd, bytes([value]), address)


class Programmer:
    """Byte transfers to and from the 48XP, made by hand in byte mode."""

    def __init__(self, io, base, ecr):
        self.io = io
        self.data = base
        self.status = base + 1
        self.control = base + 2
        self.ecr = ecr

    def is_ready(self):
        return self.io.read(self.status) & READY_MASK == READY_MASK

    def wait_ready(self):
        end = time.monotonic() + READY_TIMEOUT
        while not self.is_ready():
            if time.monotonic() > end:
                raise TimeoutError
        return

    def send(self, value):
        """Write one Command Mode byte."""
        self.wait_ready()
        self.io.write(self.control, IDLE_OUT)
        self.io.write(self.data, value)
        self.io.write(self.control, COMMAND_STROBE)
        self.io.write(self.control, IDLE_OUT)
        self.io.write(self.control, IDLE_IN)
        time.sleep(0.0001)      # Busy rises a little after the strobe

    def receive(self):
        """Read the byte the programmer has put out."""
        self.wait_ready()
        self.io.write(self.control, IDLE_IN)
        self.io.write(self.control, READ_STROBE)
        value = self.io.read(self.data)
        self.io.write(self.control, IDLE_IN)
        return value

    def echo(self, value):
        """A whole Echo command: 4Ch, the byte, and a strobe for the reply."""
        self.send(ECHO)
        self.send(value)
        self.send(0x00)
        return self.receive()

    def set_up_port(self):
        """Make the port a plain bidirectional one, and check that it is.

        The 48XP may drive the data lines while pin 14 or 17 is low, so a
        port that cannot let go of them must not be used.
        """
        self.io.write(self.control, IDLE_IN)
        if self.ecr is not None:
            self.io.write(self.ecr, ECR_BYTE_MODE)
            # The two low bits are read-only: a port with this register
            # reads back 35h (buffer empty).
            has_ecr = self.io.read(self.ecr) == (ECR_BYTE_MODE | 0x01)
        else:
            has_ecr = False
        self.io.write(self.control, IDLE_IN)
        if self.io.read(self.control) & 0x0F != IDLE_IN & 0x0F:
            raise Problem("There is no parallel port at this address.")
        for pattern in (0x55, 0xAA):
            self.io.write(self.data, pattern)
            time.sleep(0.001)
            if self.io.read(self.data) == pattern:
                raise Problem(
                    "This port cannot read its data lines. In the BIOS setup, "
                    "set the parallel port to \"Bidirectional\", \"PS/2\", "
                    "\"EPP\" or \"ECP\", then try again.")
        return has_ecr

    def pull(self, steps):
        """Pull pins low as told, then release them. Returns the status
        register at the end of each step."""
        seen = []
        try:
            for pins, seconds in steps:
                self.io.write(self.control, IDLE_IN ^ pins)
                time.sleep(seconds)
                seen.append(self.io.read(self.status))
        finally:
            self.io.write(self.control, IDLE_IN)
        return seen

    def try_reset(self, steps):
        """One test. Returns ("RESET" / "no reset" / "unclear", details)."""
        # The reply 0xA5 is left on the way out, so a stale byte is not
        # taken for an answer below.
        if self.echo(0xA5) != 0xA5:
            return "unclear", "the echo before the test was wrong"
        self.send(ECHO)
        seen = " ".join("%02X" % value for value in self.pull(steps))
        details = "status while low: " + seen
        time.sleep(SETTLE)
        try:
            self.send(ECHO)
            self.send(PROBE)
            first = self.receive()
            if first == ECHO:
                verdict = "no reset"
            else:
                self.send(0x00)
                second = self.receive()
                details += ", replies: %02X %02X" % (first, second)
                verdict = "RESET" if second == PROBE else "unclear"
        except TimeoutError:
            return "unclear", details + ", it stopped answering"
        return verdict, details

    def in_step(self):
        """Does Echo work, for a few values?"""
        try:
            return all(self.echo(v) == v for v in (0x55, 0xAA, 0x00, 0xFF))
        except TimeoutError:
            return False


def find_ports():
    """(base, ECR address or None) of each port Linux knows."""
    ports = []
    for path in sorted(glob.glob("/proc/sys/dev/parport/parport*/base-addr")):
        with open(path) as f:
            numbers = [int(word) for word in f.read().split()]
        if numbers and numbers[0]:
            high = numbers[1] if len(numbers) > 1 else 0
            ports.append((numbers[0], high + 2 if high else None))
    return ports


class Report:
    """Prints, and keeps a copy for the report file."""

    def __init__(self):
        self.lines = []

    def __call__(self, text=""):
        print(text, flush=True)
        self.lines.append(text)

    def save(self, name):
        with open(name, "w") as f:
            f.write("\n".join(self.lines) + "\n")


def run(programmer, say, ask, tests=TESTS):
    """All tests. ask(text) waits for the tester."""
    has_ecr = programmer.set_up_port()
    say("Port %Xh, extended control register: %s"
        % (programmer.data, "yes" if has_ecr else "no"))
    if not programmer.is_ready():
        raise Problem("The programmer does not say it is ready (status %02X). "
                      "Is it switched on, and the cable plugged in?"
                      % programmer.io.read(programmer.status))
    if not programmer.in_step():
        raise Problem("The programmer does not answer the Echo command. Switch "
                      "it off and on, wait 5 seconds, and start again.")
    say("The programmer answers.")
    say()
    results = []
    for name, steps in tests:
        try:
            verdict, details = programmer.try_reset(steps)
        except TimeoutError:
            verdict, details = "unclear", "it stopped answering"
        say("%-9s %s   [%s]" % (verdict, name, details))
        results.append((name, verdict))
        if not programmer.in_step():
            say("          it no longer answers after this test")
            ask("Switch the programmer off and on, wait 5 seconds, then press "
                "Enter.")
            if not programmer.in_step():
                raise Problem("It still does not answer. Stopped here.")
    say()
    if results and results[0][1] != "no reset":
        say("The first test should say \"no reset\", so don't trust the others.")
    else:
        resets = [name for name, verdict in results if verdict == "RESET"]
        say("Reset by: " + ("; ".join(resets) if resets else "none of these"))
    return results


def main():
    parser = argparse.ArgumentParser(
        description="Find out which parallel port pins reset a LabTool-48XP.")
    parser.add_argument("--port", metavar="HEX", type=lambda s: int(s, 16),
                        help="the port's address, e.g. 378 (default: the one "
                             "Linux found)")
    args = parser.parse_args()
    say = Report()
    say("xp_reset_test 1, %s %s, Python %s"
        % (platform.system(), platform.release(), platform.python_version()))
    try:
        ports = find_ports()
        if args.port is not None:
            known = dict(ports)
            base, ecr = args.port, known.get(args.port)
            if ecr is None and base < 0x400:
                ecr = base + 0x402
        elif len(ports) == 1:
            base, ecr = ports[0]
        elif not ports:
            raise Problem("Linux found no parallel port. If you know its "
                          "address, give it: --port 378")
        else:
            raise Problem("More than one parallel port. Choose one: " + " or ".join(
                "--port %X" % port[0] for port in ports))
        io = DevPort()
        print("Is the chip socket EMPTY, and the programmer on and connected?")
        input("Press Enter to start, Ctrl+C to stop. ")
        programmer = Programmer(io, base, ecr)
        try:
            run(programmer, say, input)
        finally:
            io.write(programmer.control, IDLE_IN)
    except Problem as problem:
        say("STOPPED: %s" % problem)
        status = 1
    except TimeoutError:
        say("STOPPED: the programmer stopped answering.")
        status = 1
    except KeyboardInterrupt:
        say("Stopped by the tester.")
        status = 1
    else:
        status = 0
    say.save("xp_reset_report.txt")
    print("Please send back the file xp_reset_report.txt")
    return status


if __name__ == "__main__":
    sys.exit(main())
