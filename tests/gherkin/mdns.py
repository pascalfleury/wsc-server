"""An mDNS service for one computer: an Avahi with a D-Bus of its own."""

import collections
import contextlib
import pathlib
import subprocess
import tempfile
import time

Service = collections.namedtuple("Service", "interface name address port txt")

BUS = """<!DOCTYPE busconfig PUBLIC
 "-//freedesktop//DTD D-BUS Bus Configuration 1.0//EN"
 "http://www.freedesktop.org/standards/dbus/1.0/busconfig.dtd">
<busconfig><type>system</type><listen>unix:path={0}/bus</listen>
<auth>EXTERNAL</auth><policy context="default">
<allow user="*"/><allow own="*"/><allow send_destination="*"/>
<allow eavesdrop="true"/>
</policy></busconfig>
"""
AVAHI = """[server]
host-name={0}
use-ipv6=no
allow-interfaces={1}
[rlimits]
"""


class Avahi:
    def __init__(self, host_name, interfaces, inside=contextlib.nullcontext):
        self._directory = tempfile.TemporaryDirectory()
        path = pathlib.Path(self._directory.name)
        (path / "bus.conf").write_text(BUS.format(path))
        (path / "avahi.conf").write_text(
            AVAHI.format(host_name, ",".join(interfaces)))
        self._path = path
        self._inside = inside  # the network namespace of the computer
        (path / "run").mkdir()
        self._variable = f"DBUS_SYSTEM_BUS_ADDRESS=unix:path={path}/bus"
        self._programs = []
        self._published = []
        self.start()

    def start(self):
        (self._path / "bus").unlink(missing_ok=True)
        with open(self._path / "log", "w") as log:
            self._programs = [subprocess.Popen(
                ["dbus-daemon", f"--config-file={self._path}/bus.conf",
                 "--nofork", "--nopidfile"], stdout=log, stderr=log)]
            self._until(lambda: (self._path / "bus").exists())
            with self._inside():
                self._programs.append(subprocess.Popen(
                    self.command("avahi-daemon", "-f",
                                 self._path / "avahi.conf", "--no-drop-root",
                                 "--no-chroot", "--no-rlimits"),
                    stdout=log, stderr=log))
        self._until(lambda: "Server startup complete" in
                    (self._path / "log").read_text())

    def _until(self, condition):
        deadline = time.monotonic() + 10
        while not condition():
            if time.monotonic() > deadline:
                raise AssertionError((self._path / "log").read_text())
            time.sleep(0.02)

    def stop(self):
        for program in reversed(self._published + self._programs):
            program.terminate()
            program.wait(10)
        self._programs, self._published = [], []

    def close(self):
        self.stop()
        self._directory.cleanup()

    def command(self, *command):
        """The command on this computer: programs look for Avahi on D-Bus,
        and the C library, for names in .local, at one fixed place."""
        return ["unshare", "--mount", "env", self._variable, "LC_ALL=C.UTF-8",
                "sh", "-c", 'mount -t tmpfs none /run &&'
                ' mkdir /run/avahi-daemon &&'
                ' mount --bind "$0" /run/avahi-daemon && exec "$@"',
                self._path / "run", *command]

    def browse(self, service_type):
        """All instances that a client finds now."""
        found = subprocess.run(
            self.command("avahi-browse", "--resolve", "--parsable",
                          "--terminate", "--no-db-lookup", service_type),
            capture_output=True, timeout=20, check=True).stdout
        services = []
        for line in found.decode().splitlines():
            if not line.startswith("="):
                continue
            _, interface, _, name, _, _, _, address, port, txt = line.split(
                ";", 9)
            services.append(Service(
                interface, _unescape(name), address, int(port),
                dict(t.split("=", 1) for t in txt.strip('"').split('" "')
                     if "=" in t)))
        return services

    def publish(self, name, service_type, port, *txt):
        """Announces a service of this computer; returns what ends it."""
        with self._inside():
            program = subprocess.Popen(
                self.command("avahi-publish", "--service", "--no-fail", name,
                              service_type, str(port), *txt),
                stdout=subprocess.PIPE, stderr=subprocess.STDOUT)
        self._published.append(program)
        line = program.stdout.readline()
        assert b"Established" in line, line

        def withdraw():
            self._published.remove(program)
            program.terminate()
            program.wait(10)
        return withdraw


def _unescape(name):
    r"""avahi-browse writes "\032" for a blank: three decimal digits."""
    data, i = b"", 0
    raw = name.encode()
    while i < len(raw):
        if raw[i:i + 1] == b"\\" and raw[i + 1:i + 4].isdigit():
            data += bytes([int(raw[i + 1:i + 4])])
            i += 4
        elif raw[i:i + 1] == b"\\":
            data += raw[i + 1:i + 2]
            i += 2
        else:
            data += raw[i:i + 1]
            i += 1
    return data.decode()
