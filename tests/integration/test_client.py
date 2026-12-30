import os
import unittest

from support import Origin, TestCase, answer, run


class ClientTest(TestCase):
    def get(self, url, *options):
        return run("http-client", *options, "-d", self.folder / "cache", url)

    def files(self):
        root = self.folder / "cache"
        return {
            str(path.relative_to(root)) for path in root.rglob("*") if path.is_file()
        }

    def test_second_request_comes_from_the_cache(self):
        body = os.urandom(200_000)
        with Origin(answer(body)) as origin:
            url = f"http://localhost:{origin.port}/pictures/a.bin"
            first, second = self.get(url), self.get(url)
        self.assertEqual((first.returncode, first.stdout), (0, body))
        self.assertEqual((second.returncode, second.stdout), (0, body))
        self.assertIn(b"from cache", second.stderr)
        self.assertEqual(len(origin.requests), 1)
        self.assertEqual(self.files(), {f"localhost:{origin.port}/pictures/a.bin"})
        self.assertEqual(
            origin.requests[0],
            b"GET /pictures/a.bin HTTP/1.0\r\nHost: localhost:%d\r\n"
            b"Connection: close\r\n\r\n" % origin.port,
        )

    def test_folder_is_saved_as_index_page(self):
        with Origin(answer(b"home")) as origin:
            self.assertEqual(self.get(f"http://localhost:{origin.port}").returncode, 0)
        self.assertEqual(self.files(), {f"localhost:{origin.port}/index.html"})

    def test_body_without_length_ends_when_the_server_closes(self):
        def handler(connection, request):
            connection.sendall(b"HTTP/1.0 200 OK\r\n\r\npart one, ")
            connection.sendall(b"part two")

        with Origin(handler) as origin:
            result = self.get(f"http://localhost:{origin.port}/x")
        self.assertEqual((result.returncode, result.stdout), (0, b"part one, part two"))

    def test_failed_downloads_are_not_saved(self):
        def send(data):
            return lambda connection, request: connection.sendall(data)

        cases = {
            "not found": answer(b"missing", "404 Not Found"),
            "cut off": send(b"HTTP/1.1 200 OK\r\nContent-Length: 100\r\n\r\nshort"),
            "no HTTP": send(b"hello\r\n\r\n"),
            "empty": send(b""),
            "bad length": send(b"HTTP/1.1 200 OK\r\nContent-Length: -5\r\n\r\nx"),
            "chunked": send(
                b"HTTP/1.1 200 OK\r\nTransfer-Encoding: chunked\r\n\r\n0\r\n\r\n"
            ),
        }
        for name, handler in cases.items():
            with self.subTest(name), Origin(handler) as origin:
                result = self.get(f"http://localhost:{origin.port}/x")
                self.assertEqual(result.returncode, 1)
                self.assertTrue(result.stderr)
                self.assertNotIn(b"200 OK", result.stdout + result.stderr)
        self.assertEqual(self.files(), set())

    def test_page_and_folder_with_the_same_name(self):
        with Origin(answer(b"text")) as origin:
            for number, (first, second) in enumerate([("a", "a/b"), ("c/d", "c")]):
                base = f"http://localhost:{origin.port}/{number}"
                self.assertEqual(self.get(f"{base}/{first}").returncode, 0)
                result = self.get(f"{base}/{second}")
                self.assertEqual((result.returncode, result.stdout), (1, b"text"))
        self.assertEqual(len(self.files()), 2)

    def test_silent_server_times_out(self):
        with Origin(lambda connection, request: connection.recv(1)) as origin:
            result = self.get(f"http://localhost:{origin.port}/x", "-t", "1")
        self.assertEqual(result.returncode, 1)

    def test_unreachable_servers(self):
        with Origin(answer(b"")) as origin:
            port = origin.port
        self.assertEqual(self.get(f"http://127.0.0.1:{port}/").returncode, 1)
        self.assertEqual(self.get("http://missing.invalid/").returncode, 1)

    def test_path_cannot_leave_the_cache_folder(self):
        with Origin(answer(b"x")) as origin:
            result = self.get(f"http://localhost:{origin.port}/../../outside")
        self.assertEqual(result.returncode, 1)
        self.assertEqual(origin.requests, [])

    def test_malformed_paths_stay_inside_the_cache_folder(self):
        with Origin(answer(b"x")) as origin:
            base = f"http://localhost:{origin.port}"
            for path in ("/%2e%2e/a", "//a//b", "/..a/b..", "/~/$HOME", "/\\..\\c"):
                self.assertEqual(self.get(base + path).returncode, 0, path)
            for path in ("/..", "/a/../../b", "/./a", "//..//c"):
                self.assertEqual(self.get(base + path).returncode, 1, path)
            self.assertEqual(self.get(f"{base}/{'n' * 300}").returncode, 1)
        self.assertEqual(len(self.files()), 5)
        self.assertEqual([path.name for path in self.folder.iterdir()], ["cache"])

    def test_symbolic_links_in_the_cache_are_not_followed(self):
        outside = self.folder / "outside"
        outside.mkdir()
        private = outside / "private"
        private.write_bytes(b"private text")
        with Origin(answer(b"page")) as origin:
            base = f"http://localhost:{origin.port}"
            self.get(f"{base}/first")
            (host_folder,) = (self.folder / "cache").iterdir()

            # A linked file is neither shown nor overwritten.
            (host_folder / "file").symlink_to(private)
            result = self.get(f"{base}/file")
            self.assertEqual((result.returncode, result.stdout), (0, b"page"))

            # A linked folder is neither read nor written.
            (host_folder / "folder").symlink_to(outside)
            for name in ("private", "new"):
                result = self.get(f"{base}/folder/{name}")
                self.assertEqual((result.returncode, result.stdout), (1, b"page"))
        self.assertEqual(private.read_bytes(), b"private text")
        self.assertEqual(list(outside.iterdir()), [private])

    def test_invalid_command_lines(self):
        for arguments in (
            [], ["https://localhost/"], ["-t", "0", "http://a/"], ["-s", "http://a/"],
            ["http://a/", "http://b/"], ["http://a:99999/"],
        ):
            self.assertEqual(run("http-client", *arguments).returncode, 2, arguments)


if __name__ == "__main__":
    unittest.main()
