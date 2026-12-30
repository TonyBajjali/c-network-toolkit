import contextlib
import os
import signal
import threading
import time
import unittest

from support import Server, TestCase, listening_addresses, run


def receive_exactly(connection, length):
    data = bytearray()
    while len(data) < length:
        part = connection.recv(length - len(data))
        if not part:
            break
        data += part
    return bytes(data)


class ChatTest(TestCase):
    def join(self, server, count):
        """Connects clients one by one and waits until the server knows them."""
        clients = []
        for _ in range(count):
            joined = server.error_text().count("joined")
            clients.append(server.connect())
            self.addCleanup(clients[-1].close)
            self.wait_for(lambda: server.error_text().count("joined") > joined)
        return clients

    def wait_for(self, condition):
        deadline = time.monotonic() + 10
        while not condition():
            self.assertLess(time.monotonic(), deadline, "timed out")
            time.sleep(0.01)

    def test_message_reaches_everyone_else_unchanged(self):
        message = "Hello, World! Grüße ☕\n".encode() + bytes(range(256))
        with Server("chat-server") as server:
            sender, *others = self.join(server, 4)
            sender.sendall(message)
            for client in others:
                self.assertEqual(receive_exactly(client, len(message)), message)
            others[0].sendall(b"reply")
            # The first thing the sender ever receives is the reply.
            self.assertEqual(receive_exactly(sender, 5), b"reply")

    def test_slow_reader_receives_everything_in_order(self):
        data = os.urandom(3_000_000)
        with Server("chat-server") as server:
            sender, reader = self.join(server, 2)
            sending = threading.Thread(target=sender.sendall, args=(data,))
            sending.start()
            time.sleep(0.5)  # the socket buffers fill up meanwhile
            self.assertEqual(receive_exactly(reader, len(data)), data)
            sending.join()

    def test_client_that_never_reads_is_disconnected(self):
        with Server("chat-server") as server:
            sender, _, reader = self.join(server, 3)
            block = bytes(65536)

            def keep_reading():
                with contextlib.suppress(ConnectionResetError):
                    receive_exactly(reader, 1 << 40)

            received = threading.Thread(target=keep_reading, daemon=True)
            received.start()
            deadline = time.monotonic() + 15
            while "left" not in server.error_text():
                self.assertLess(time.monotonic(), deadline)
                sender.sendall(block)
            self.assertIn("left, 2 online", server.error_text())
            sender.close()
            reader.shutdown(2)
            received.join()

    def test_many_clients_come_and_go(self):
        with Server("chat-server") as server:
            clients = self.join(server, 100)
            for client in clients[::2]:
                client.close()
            self.wait_for(lambda: "left, 50 online" in server.error_text())
            stayed = clients[1::2]
            stayed[0].sendall(b"still here")
            for client in stayed[1:]:
                self.assertEqual(receive_exactly(client, 10), b"still here")

    def test_stops_cleanly_with_connected_clients(self):
        for number in (signal.SIGINT, signal.SIGTERM):
            with self.subTest(number), Server("chat-server") as server:
                clients = self.join(server, 3)
                self.assertEqual(server.stop(number), 0)
                self.assertEqual(clients[0].recv(1), b"")

    def test_listens_on_localhost_only_by_default(self):
        with Server("chat-server") as server:
            self.assertEqual(listening_addresses(server.port), ["127.0.0.1"])

    def test_invalid_command_lines(self):
        for arguments in (["-p"], ["-p", "abc"], ["-p", "65536"], ["extra"]):
            result = run("chat-server", *arguments)
            self.assertEqual(result.returncode, 2, arguments)
            self.assertTrue(result.stderr)
        self.assertEqual(run("chat-server", "-b", "nowhere").returncode, 1)
        with Server("chat-server") as server:
            self.assertEqual(run("chat-server", "-p", server.port).returncode, 1)


if __name__ == "__main__":
    unittest.main()
