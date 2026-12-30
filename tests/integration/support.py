"""Helpers shared by the integration tests. Only the standard library is used."""

import contextlib
import os
import pathlib
import re
import select
import signal
import socket
import subprocess
import sys
import tempfile
import threading
import unittest

BIN_DIR = pathlib.Path(os.environ["BIN_DIR"])
TIMEOUT = 20


class Server:
    """Starts a program on a free port and stops it again."""

    def __init__(self, program, *arguments):
        self.errors = tempfile.TemporaryFile()
        self.process = subprocess.Popen(
            [BIN_DIR / program, "-p", "0", *map(str, arguments)],
            stdout=subprocess.PIPE,
            stderr=self.errors,
        )
        ready, _, _ = select.select([self.process.stdout], [], [], TIMEOUT)
        line = self.process.stdout.readline().decode() if ready else ""
        match = re.search(r"listening on 127\.0\.0\.1:(\d+)$", line.strip())
        if not match:
            self.process.kill()
            self.process.wait()
            raise AssertionError(f"{program} did not start: {self.error_text()}")
        self.port = int(match[1])

    def connect(self):
        return socket.create_connection(("127.0.0.1", self.port), TIMEOUT)

    def error_text(self):
        # pread() does not move the file position, which the program shares.
        size = os.fstat(self.errors.fileno()).st_size
        return os.pread(self.errors.fileno(), size, 0).decode()

    def wait(self):
        return self.process.wait(TIMEOUT)

    def stop(self, signal_number=signal.SIGTERM):
        if self.process.poll() is None:
            self.process.send_signal(signal_number)
        try:
            return self.wait()
        finally:
            self.process.kill()
            self.process.stdout.close()

    def __enter__(self):
        return self

    def __exit__(self, kind, value, traceback):
        code = self.stop()
        errors = self.error_text()
        self.errors.close()
        # A sanitizer report changes the exit code of the program.
        if kind is None and code != 0:
            raise AssertionError(f"exit code {code}: {errors}")


class Origin:
    """A web server that gives every connection to a handler function."""

    def __init__(self, handler):
        self.handler = handler
        self.requests = []
        self.listener = socket.create_server(("127.0.0.1", 0), backlog=256)
        self.port = self.listener.getsockname()[1]
        threading.Thread(target=self._accept, daemon=True).start()

    def _accept(self):
        while True:
            try:
                connection, _ = self.listener.accept()
            except OSError:
                return
            threading.Thread(
                target=self._serve, args=(connection,), daemon=True
            ).start()

    def _serve(self, connection):
        with connection, contextlib.suppress(OSError):
            connection.settimeout(TIMEOUT)
            request = b""
            while not request.endswith(b"\r\n\r\n"):
                part = connection.recv(65536)
                if not part:
                    return
                request += part
            self.requests.append(request)
            self.handler(connection, request)

    def __enter__(self):
        return self

    def __exit__(self, *_):
        # shutdown() wakes the thread that is blocked in accept().
        with contextlib.suppress(OSError):
            self.listener.shutdown(socket.SHUT_RDWR)
        self.listener.close()


def answer(body, status="200 OK"):
    head = f"HTTP/1.1 {status}\r\nContent-Length: {len(body)}\r\n\r\n".encode()
    return lambda connection, request: connection.sendall(head + body)


def listening_addresses(port):
    """Asks the kernel which local IPv4 addresses accept connections on a port."""
    found = []
    for line in pathlib.Path("/proc/net/tcp").read_text().splitlines()[1:]:
        local, state = line.split()[1], line.split()[3]
        address, number = local.split(":")
        if state == "0A" and int(number, 16) == port:
            found.append(socket.inet_ntoa(int(address, 16).to_bytes(4, sys.byteorder)))
    return found


def receive_all(connection):
    parts = []
    while part := connection.recv(65536):
        parts.append(part)
    return b"".join(parts)


def run(program, *arguments, **options):
    return subprocess.run(
        [BIN_DIR / program, *map(str, arguments)],
        capture_output=True,
        timeout=TIMEOUT,
        **options,
    )


class TestCase(unittest.TestCase):
    def setUp(self):
        folder = tempfile.TemporaryDirectory()
        self.addCleanup(folder.cleanup)
        self.folder = pathlib.Path(folder.name)
