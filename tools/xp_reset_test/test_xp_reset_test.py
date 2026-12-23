#!/usr/bin/env python3
"""Tests of xp_reset_test.py against a simulated port and programmer.

No hardware. The simulated programmer is built on our assumptions about the
48XP (docs/notes/lt48xp-scoping.md), so this tests the script, not them.
"""

import xp_reset_test as x

BASE = 0x378
ECR = BASE + 0x402


class Simulation:
    """A parallel port with a programmer that resets by the given rule.

    rule(low, before) gets the sets of pins low now and just before.
    """

    def __init__(self, rule, bidirectional=True, connected=True, ecr=True,
                 hangs_on=None):
        self.rule = rule
        self.bidirectional = bidirectional
        self.connected = connected
        self.has_ecr = ecr
        self.hangs_on = hangs_on
        self.control = 0xCC
        self.data = 0
        self.ecr = 0x15
        self.reply = 0xFF
        self.resets = 0
        self.dead = False
        self.command = []
        self.contention = False
        self.unknown_opcodes = []

    @staticmethod
    def low(control):
        pins = {1: control & 1, 14: control & 2, 16: not control & 4,
                17: control & 8}
        return frozenset(pin for pin, is_low in pins.items() if is_low)

    def drives(self):
        """The programmer drives the data lines: a strobe low, nWrite high."""
        low = self.low(self.control)
        return self.connected and (14 in low or 17 in low) and 1 not in low

    def port_drives(self):
        return not (self.bidirectional and self.control & 0x20)

    def check(self):
        if self.drives() and self.port_drives():
            self.contention = True

    def take(self, value):
        """The command interpreter gets a Command Mode strobe."""
        if not self.command:
            if value != 0x4C:
                self.unknown_opcodes.append(value)
            else:
                self.command = [value]
        elif len(self.command) == 1:
            self.command.append(value)
        else:
            self.reply = self.command[1]
            self.command = []

    def write(self, address, value):
        if address == BASE:
            self.data = value
        elif address == BASE + 2:
            before, self.control = self.low(self.control), value
            now = self.low(value)
            if self.connected and not self.dead:
                if self.hangs_on and self.hangs_on <= now:
                    self.dead = True
                if self.rule(now, before):
                    self.command = []
                    self.reply = 0xFF
                    self.resets += 1
                if {1, 17} <= before and not {1, 17} & now:
                    self.take(self.data)
        elif address == ECR and self.has_ecr:
            self.ecr = value & 0xFC | 1
        self.check()

    def read(self, address):
        if address == BASE:
            if self.port_drives():
                return self.data
            return self.reply if self.drives() else 0xFF
        if address == BASE + 1:
            return 0xA0 if self.connected and not self.dead else 0x20
        if address == BASE + 2:
            return self.control
        return self.ecr if self.has_ecr else 0xFF


def run(simulation, ask=None):
    lines = []
    programmer = x.Programmer(simulation, BASE, ECR)
    results = x.run(programmer, lambda text="": lines.append(text),
                    ask or (lambda text: None))
    assert not simulation.contention, "both ends drove the data lines"
    assert not simulation.unknown_opcodes, simulation.unknown_opcodes
    assert simulation.low(simulation.control) == set(), "pins left low"
    return [verdict for _, verdict in results], lines


def expect_problem(simulation, words):
    try:
        run(simulation)
    except x.Problem as problem:
        assert words in str(problem), problem
        assert not simulation.contention
    else:
        raise AssertionError("no problem reported")


def main():
    x.SETTLE = x.READY_TIMEOUT = 0.002
    x.TESTS[:] = [(name, [(pins, 0) for pins, _ in steps])
                  for name, steps in x.TESTS]
    pins = [frozenset(p for p, bit in ((14, 2), (16, 4), (17, 8))
                      if any(s & bit for s, _ in steps)) for _, steps in x.TESTS]

    # A reset by nInit alone, by each other pin, and by all three together.
    for needed in ({16}, {14, 17, 16}, {14, 16}, {17}):
        def rule(now, before, needed=needed):
            # nWrite high: normal strobes are not a reset
            return needed <= now and not needed <= before and 1 not in now
        got, _ = run(Simulation(rule))
        want = ["RESET" if needed <= p else "no reset" for p in pins]
        assert got == want, (needed, got)

    # Only the software's own order: nInit falling with both strobes low.
    got, lines = run(Simulation(
        lambda now, before: {14, 17} <= before and 16 in now and 16 not in before))
    assert got == ["no reset"] * 8 + ["RESET"], got
    assert lines[-1].startswith("Reset by: the software's own"), lines[-1]

    # No reset at all, also without an extended control register.
    got, lines = run(Simulation(lambda now, before: False, ecr=False))
    assert got == ["no reset"] * 9 and lines[-1] == "Reset by: none of these"

    # It hangs in one test, and the tester switches it off and on.
    simulation = Simulation(lambda now, before: False, hangs_on={17, 16})
    asked = []

    def power_cycle(text):
        asked.append(text)
        simulation.dead = False
        simulation.command = []
    got, _ = run(simulation, power_cycle)
    assert got == ["no reset"] * 6 + ["unclear"] * 3 and len(asked) == 3, got

    expect_problem(Simulation(lambda n, b: False, bidirectional=False),
                   "cannot read its data lines")
    expect_problem(Simulation(lambda n, b: False, connected=False),
                   "does not say it is ready")
    print("all passed")


if __name__ == "__main__":
    main()
