import concurrent.futures
import os
import select
import signal
import socket
import threading
import time
import unittest

from support import (
    Origin, Server, TestCase, answer, listening_addresses, receive_all, run,
)


class ProxyTest(TestCase):
    def start(self, *options, rules=""):
        path = self.folder / "filter.txt"
        path.write_text(rules)
        return Server("proxy", *options, path)

    def ask(self, proxy, request):
        with proxy.connect() as connection:
            connection.sendall(request)
            return receive_all(connection)

    def get(self, proxy, host, target="/"):
        request = f"GET {target} HTTP/1.1\r\nHost: {host}\r\n\r\n"
        return self.ask(proxy, request.encode())

    def assert_status(self, response, status):
        first_line = response.split(b"\r\n", 1)[0]
        self.assertTrue(
            first_line.startswith(b"HTTP/1.1 %d " % status), first_line
        )

    def test_binary_body_arrives_unchanged(self):
        body = os.urandom(3_000_000)
        with Origin(answer(body)) as origin, self.start() as proxy:
            response = self.get(proxy, f"localhost:{origin.port}")
        self.assert_status(response, 200)
        self.assertEqual(response.split(b"\r\n\r\n", 1)[1], body)

    def test_headers_after_connection_are_kept(self):
        with Origin(answer(b"ok")) as origin, self.start() as proxy:
            host = f"localhost:{origin.port}"
            self.ask(
                proxy,
                f"GET /page?x=1 HTTP/1.1\r\nConnection: keep-alive\r\n"
                f"Host: {host}\r\nCookie: a=b\r\nAccept: */*\r\n\r\n".encode(),
            )
        self.assertEqual(
            origin.requests,
            [
                f"GET /page?x=1 HTTP/1.1\r\nHost: {host}\r\nCookie: a=b\r\n"
                "Accept: */*\r\nVia: 1.1 cnt-proxy\r\nConnection: close\r\n\r\n"
                .encode()
            ],
        )

    def test_request_split_into_small_pieces(self):
        with Origin(answer(b"ok")) as origin, self.start() as proxy:
            request = f"GET / HTTP/1.0\r\nHost: localhost:{origin.port}\r\n\r\n"
            with proxy.connect() as connection:
                connection.setsockopt(socket.IPPROTO_TCP, socket.TCP_NODELAY, 1)
                for byte in request.encode():
                    connection.sendall(bytes([byte]))
                self.assert_status(receive_all(connection), 200)

    def test_filter_by_name(self):
        with Origin(answer(b"ok")) as origin, self.start(
            rules="localhost\nblocked.example\n"
        ) as proxy:
            port = origin.port
            for host in ("localhost", "LocalHost", "localhost."):
                self.assert_status(self.get(proxy, f"{host}:{port}"), 403)
            self.assert_status(self.get(proxy, "blocked.example"), 403)
            # The Host header must not hide the real destination.
            hidden = self.get(
                proxy, f"127.0.0.1:{port}", f"http://localhost:{port}/"
            )
            self.assert_status(hidden, 403)
            self.assertEqual(origin.requests, [])
            # A name rule covers the name only.
            self.assert_status(self.get(proxy, f"127.0.0.1:{port}"), 200)

    def test_filter_by_network(self):
        with Origin(answer(b"ok")) as origin, self.start(
            rules="# loopback\n127.0.0.0/8\n"
        ) as proxy:
            # The rule applies to the resolved address, however it is written.
            # Linux connects to 127.0.0.1 when the address is 0.0.0.0.
            for host in (
                "127.0.0.1", "localhost", "127.1", "2130706433", "0.0.0.0", "0",
            ):
                self.assert_status(self.get(proxy, f"{host}:{origin.port}"), 403)
            self.assertEqual(origin.requests, [])

    def test_target_host_and_filter_agree(self):
        """The origin must see exactly the host that the filter checked."""
        with Origin(answer(b"ok")) as origin, self.start(
            rules="localhost\n"
        ) as proxy:
            port = origin.port
            allowed = f"127.0.0.1:{port}"
            blocked = f"localhost:{port}"
            cases = [
                (200, f"http://{allowed}/", blocked),
                (403, f"http://{blocked}/", allowed),
                (403, f"HTTP://LOCALHOST.:{port}/", allowed),
                (403, f"http://{blocked}?x=http://{allowed}/", allowed),
                (400, f"http://{allowed}@{blocked}/", allowed),
                (400, f"http://{blocked}\\@{allowed}/", allowed),
                (400, f"http://{blocked}#@{allowed}/", allowed),
                (400, blocked, allowed),
                (400, f"/\tHTTP/1.1", allowed),
                (400, "*", allowed),
                (200, f"//{blocked}/", allowed),
            ]
            for status, target, host in cases:
                with self.subTest(target=target, host=host):
                    origin.requests.clear()
                    self.assert_status(self.get(proxy, host, target), status)
                    self.assertEqual(len(origin.requests), status == 200)
                    if status == 200:
                        self.assertIn(
                            f"\r\nHost: {allowed}\r\n".encode(),
                            origin.requests[0],
                        )

    def test_error_statuses(self):
        # A bound socket that does not listen refuses connections.
        with socket.socket() as unused, self.start() as proxy:
            unused.bind(("127.0.0.1", 0))
            closed_port = unused.getsockname()[1]
            cases = [
                (400, b"nonsense\r\n\r\n"),
                (400, b"GET / HTTP/1.1\r\n\r\n"),
                (404, b"GET / HTTP/1.1\r\nHost: missing.invalid\r\n\r\n"),
                (431, b"GET / HTTP/1.1\r\nHost: a\r\nX: " + b"x" * 100_000),
                (500, b"GET / HTTP/1.1\r\nHost: 127.0.0.1:%d\r\n\r\n" % closed_port),
                (501, b"POST / HTTP/1.1\r\nHost: a\r\nContent-Length: 3\r\n\r\nabc"),
            ]
            for status, request in cases:
                with self.subTest(status=status):
                    response = self.ask(proxy, request)
                    self.assert_status(response, status)
                    head, body = response.split(b"\r\n\r\n", 1)
                    self.assertIn(b"Content-Length: %d" % len(body), head)

    def test_request_to_itself_is_a_loop(self):
        with self.start("-w", 4) as proxy:
            self.assert_status(self.get(proxy, f"127.0.0.1:{proxy.port}"), 508)

    def test_slow_client_and_silent_origin(self):
        release = threading.Event()
        self.addCleanup(release.set)
        with Origin(lambda *_: release.wait(10)) as origin, self.start(
            "-t", 1
        ) as proxy:
            self.assert_status(self.get(proxy, f"127.0.0.1:{origin.port}"), 504)
            with proxy.connect() as connection:
                connection.sendall(b"GET / HTTP/1.1\r\n")
                self.assert_status(receive_all(connection), 408)
            # Sending a little from time to time must not extend the limit.
            with proxy.connect() as connection:
                start = time.monotonic()
                while time.monotonic() - start < 5:
                    connection.sendall(b"G")
                    if select.select([connection], [], [], 0.1)[0]:
                        break
                self.assertLess(time.monotonic() - start, 4)
                self.assert_status(connection.recv(4096), 408)

    def test_full_queue_answers_503(self):
        release = threading.Event()
        self.addCleanup(release.set)

        def wait_then_answer(connection, request):
            release.wait(10)
            answer(b"ok")(connection, request)

        with Origin(wait_then_answer) as origin, self.start(
            "-w", 1, "-q", 1
        ) as proxy:
            request = f"GET / HTTP/1.1\r\nHost: 127.0.0.1:{origin.port}\r\n\r\n"
            with proxy.connect() as busy:
                busy.sendall(request.encode())
                while not origin.requests:
                    time.sleep(0.01)
                # The only worker is busy now, so this client has to wait.
                with proxy.connect() as waiting:
                    waiting.sendall(request.encode())
                    with proxy.connect() as refused:
                        self.assert_status(receive_all(refused), 503)
                    release.set()
                    self.assert_status(receive_all(busy), 200)
                    self.assert_status(receive_all(waiting), 200)

    def test_many_parallel_requests(self):
        def echo(connection, request):
            answer(request.split(b" ")[1] * 500)(connection, request)

        def ask(number):
            if number % 5 == 0:
                return self.get(proxy, "blocked.example")
            host = "localhost" if number % 2 else "127.0.0.1"
            return self.get(proxy, f"{host}:{origin.port}", f"/{number}")

        with Origin(echo) as origin, self.start(
            "-w", 16, "-q", 500, rules="blocked.example"
        ) as proxy, concurrent.futures.ThreadPoolExecutor(40) as clients:
            responses = list(clients.map(ask, range(300)))
        for number, response in enumerate(responses):
            if number % 5 == 0:
                self.assert_status(response, 403)
            else:
                self.assert_status(response, 200)
                body = response.split(b"\r\n\r\n", 1)[1]
                self.assertEqual(body, b"/%d" % number * 500)

    def test_client_that_disconnects_early(self):
        with Origin(answer(b"x" * 5_000_000)) as origin, self.start() as proxy:
            for _ in range(5):
                with proxy.connect() as connection:
                    connection.sendall(
                        b"GET / HTTP/1.1\r\nHost: 127.0.0.1:%d\r\n\r\n" % origin.port
                    )
                    connection.recv(100)
            self.assert_status(self.get(proxy, f"127.0.0.1:{origin.port}"), 200)

    def test_request_limit_ends_the_program(self):
        with self.start("-n", 3) as proxy:
            for _ in range(3):
                self.assert_status(self.ask(proxy, b"bad\r\n\r\n"), 400)
            self.assertEqual(proxy.wait(), 0)

    def test_stop_signal_finishes_running_requests(self):
        for number in (signal.SIGTERM, signal.SIGINT):
            started, release = threading.Event(), threading.Event()

            def slow(connection, request):
                started.set()
                release.wait(10)
                answer(b"finished")(connection, request)

            with self.subTest(number), Origin(slow) as origin, self.start() as proxy:
                with proxy.connect() as connection:
                    connection.sendall(
                        b"GET / HTTP/1.1\r\nHost: 127.0.0.1:%d\r\n\r\n" % origin.port
                    )
                    self.assertTrue(started.wait(10))
                    proxy.process.send_signal(number)
                    release.set()
                    self.assertTrue(receive_all(connection).endswith(b"finished"))
                self.assertEqual(proxy.wait(), 0)

    def test_second_signal_ends_a_stop_that_takes_too_long(self):
        done = threading.Event()
        self.addCleanup(done.set)

        def endless(connection, request):
            connection.sendall(b"HTTP/1.1 200 OK\r\n\r\n")
            while not done.wait(0.1):
                connection.sendall(b"x")

        with Origin(endless) as origin:
            proxy = self.start()
            self.addCleanup(proxy.errors.close)
            self.addCleanup(proxy.process.stdout.close)
            self.addCleanup(proxy.process.wait)
            self.addCleanup(proxy.process.kill)
            with proxy.connect() as connection:
                connection.sendall(
                    b"GET / HTTP/1.1\r\nHost: 127.0.0.1:%d\r\n\r\n" % origin.port
                )
                connection.recv(100)
                proxy.process.send_signal(signal.SIGINT)
                time.sleep(0.5)
                self.assertIsNone(proxy.process.poll())
                proxy.process.send_signal(signal.SIGINT)
                self.assertEqual(proxy.process.wait(5), -signal.SIGINT)

    def test_listens_on_localhost_only_by_default(self):
        with self.start() as proxy:
            self.assertEqual(listening_addresses(proxy.port), ["127.0.0.1"])

    def test_invalid_command_lines(self):
        rules = self.folder / "rules"
        rules.write_text("10.0.0.0/40\n")
        self.assertEqual(run("proxy").returncode, 2)
        for option, value in [("-p", "65536"), ("-w", "0"), ("-t", "x"), ("-z", "1")]:
            self.assertEqual(run("proxy", option, value, rules).returncode, 2)
        result = run("proxy", rules)
        self.assertEqual(result.returncode, 1)
        self.assertIn(b"line 1: invalid rule", result.stderr)
        self.assertEqual(run("proxy", self.folder / "missing").returncode, 1)
        self.assertEqual(run("proxy", "-h").returncode, 0)


if __name__ == "__main__":
    unittest.main()
