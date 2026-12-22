# GoldenNote - What a phone test has of this PC: an address of its own, and how busy the PC is.
# Copyright (C) 2026 GoldenNote contributors
# SPDX-License-Identifier: GPL-3.0-or-later
"""Several workers test on one PC at the same time. So every run has 256 loopback addresses that
no other run uses, and what is said about time is compared with how late this PC wakes a thread."""

import itertools
import os
import random
import socket
import sys
import threading
import time
import unittest

# How long to wait for what must come at all. Nobody waits this long unless something is broken,
# and no test says anything about speed with it.
HANG = 60


def console_ms():
    return time.monotonic_ns() / 1e6


def own_addresses():
    """The first three numbers of addresses in 127.0.0.0/8 that are this process' until it ends.
    The lock is a name that the kernel frees by itself, also after a crash."""
    while True:
        prefix = f"127.{random.randrange(16, 250)}.{random.randrange(256)}."
        lock = socket.socket(socket.AF_UNIX)
        try:
            lock.bind(f"\0goldennote-phone-tests-{prefix}")
        except OSError:
            lock.close()
            continue
        return prefix, lock


NET, _lock = own_addresses()
HOME = NET + "1"
# Below the ports the kernel gives to connections, so that not even our own take one.
_ports = itertools.count(20000, 10)


def own_port():
    """The first of ten ports of our address. Only a program that listens on every address of
    this PC can be in the way; its ports are passed over."""
    for port in _ports:
        try:
            for i in range(10):
                with socket.socket() as probe:
                    probe.bind((HOME, port + i))
            return port
        except OSError:
            pass


class Watch(threading.Thread):
    """Sleeps 5 ms again and again and keeps how late it was woken each time: what any other
    thread of a test has to put up with, too."""

    def __init__(self):
        super().__init__(daemon=True)
        self.late = []  # (when it was woken, ms too late)
        self.start()

    def run(self):
        while True:
            due = console_ms() + 5
            time.sleep(.005)
            now = console_ms()
            self.late.append((now, now - due))

    def worst(self, since_ms=0):
        """ms. One that hasn't come back yet counts as well."""
        late = self.late
        waiting = console_ms() - late[-1][0] - 5 if late else 0
        return max([waiting, 0] + [ms for at, ms in reversed(late) if at >= since_ms])


watch = Watch()


def busy(since_ms=0):
    text = f"load {os.getloadavg()[0]:.1f} on {os.cpu_count()} cores"
    try:
        with open("/proc/pressure/cpu") as file:
            text += f", {file.read().split('avg10=')[1].split()[0]} % of the time somebody waits for one"
    except OSError:
        pass
    return f"This PC: {text}; a thread was woken up to {watch.worst(since_ms):.0f} ms late."


def in_time(start_ms, limit_ms, what, wakings=4):
    """That something took no longer than `limit_ms`, plus what the PC took for itself: on the
    way are `wakings` threads, and each may have been as late as the worst seen meanwhile."""
    took = console_ms() - start_ms
    allowed = limit_ms + wakings * watch.worst(start_ms)
    assert took < allowed, f"{what} took {took:.0f} ms, allowed {allowed:.0f}. {busy(start_ms)}"
    return took


class Result(unittest.TextTestResult):
    """Says under every failure how busy the PC was."""

    def startTest(self, test):
        self.started_ms = console_ms()
        super().startTest(test)

    def note(self, failures):
        test, text = failures[-1]
        failures[-1] = test, text + busy(self.started_ms) + "\n"

    def addFailure(self, test, err):
        super().addFailure(test, err)
        self.note(self.failures)

    def addError(self, test, err):
        super().addError(test, err)
        self.note(self.errors)


def main():
    unittest.main(testRunner=unittest.TextTestRunner(resultclass=Result))


def tell_when_it_fails():
    """The same for the programs that are no unittest."""
    def hook(*error):
        sys.__excepthook__(*error)
        print(busy(), file=sys.stderr)
    sys.excepthook = hook
