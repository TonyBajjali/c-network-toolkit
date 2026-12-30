# C Network Toolkit

Three small network programs for Linux, written in C with POSIX sockets and no
external libraries:

| Program | What it does | Main technique |
|---|---|---|
| `proxy` | HTTP proxy that blocks hosts and IPv4 networks | Thread pool with a bounded queue |
| `chat-server` | Passes every message to all other connected clients | One thread, `select()` and a send queue per client |
| `http-client` | Downloads a page once, then serves it from disk | Blocking sockets with timeouts |

The proxy and the chat server solve the same problem, many clients at once, in
two different ways. [docs/design.md](docs/design.md) explains both and the
reasons behind the main decisions.

## Build and test

There are two ways. The commands are the same in both.

| | What you need |
|---|---|
| Docker, on any system | Docker with the Compose plugin. The image contains everything else. |
| Linux without Docker | On Debian or Ubuntu: `gcc libc6-dev make python3 cppcheck curl netcat-openbsd` |

`curl` and `nc` (from `netcat-openbsd`) are only for the demonstration below;
`cppcheck` is only for `make analyze`.

With Docker, build the image and run every check. The container has no network
access, so all traffic stays inside it:

```sh
docker compose build
docker compose run --rm check
```

Without Docker:

```sh
make          # programs in build/release/
make test     # unit and integration tests
make check    # everything below
```

`make check` runs:

- the unit and integration tests with the normal build
- the same tests with AddressSanitizer and UndefinedBehaviorSanitizer
- the unit and proxy tests with ThreadSanitizer, which looks for data races
- `gcc -fanalyzer` and `cppcheck`

The build uses strict warnings and treats each one as an error. On GitHub, the
same checks run for every push to `main` and every pull request, together with a
search for secrets in all files and in the history.

## Demonstration

This uses only your own computer: a small Python web server takes the place of a
website. With Docker, open a shell in the container first. Without Docker, run
`make` first.

```sh
docker compose run --rm check bash
```

Run all the steps in the same shell. Start the web server, the proxy and the
chat server in the background and remember their process numbers:

<!-- demo:start -->
```sh
python3 -m http.server 8000 --bind 127.0.0.1 --directory examples/site 2>/dev/null &
web_pid=$!
build/release/proxy -p 8080 examples/filter.txt &
proxy_pid=$!
build/release/chat-server -p 9000 &
chat_pid=$!
sleep 1
```

**Proxy.** The first request is passed on. The second one is refused, because
`examples/filter.txt` lists `ads.example`; the proxy does not even look up the
name.

```sh
curl -s -x http://127.0.0.1:8080 http://127.0.0.1:8000/
curl -s -x http://127.0.0.1:8080 http://ads.example/
```

```
<!DOCTYPE html>
<title>Local test page</title>
<h1>Hello from the local test server</h1>
<!DOCTYPE html>
<html><head><title>403 Forbidden</title></head>
<body><h1>403 Forbidden</h1>
<p>The proxy filter blocks this address.</p>
</body></html>
```

**HTTP client.** The first call downloads the page, the second one reads the
saved copy.

```sh
build/release/http-client http://127.0.0.1:8000/ > /dev/null
build/release/http-client http://127.0.0.1:8000/ > /dev/null
```

```
saved: cache/127.0.0.1:8000/index.html
from cache: cache/127.0.0.1:8000/index.html
```

**Chat server.** One client listens, another one sends a line.

```sh
nc -d 127.0.0.1 9000 > received.txt &
listener_pid=$!
sleep 1
echo "Hello" | nc -N 127.0.0.1 9000
sleep 1
cat received.txt
```

```
client 6 joined, 1 online
client 7 joined, 2 online
client 7 left, 1 online
Hello
```

Stop the four programs that this demonstration started, and nothing else:

```sh
kill "$listener_pid" "$chat_pid" "$proxy_pid" "$web_pid"
```
<!-- demo:end -->

The numbers after "client" can differ.

## Options

`proxy [options] <filter-file>`

| Option | Meaning | Default |
|---|---|---|
| `-b ADDRESS` | Address to listen on | `127.0.0.1` |
| `-p PORT` | Port, `0` for any free one | `8080` |
| `-w WORKERS` | Worker threads | `8` |
| `-q LENGTH` | Connections that may wait for a worker | `128` |
| `-n REQUESTS` | Stop after this many connections | no limit |
| `-t SECONDS` | Network timeout | `15` |

`chat-server [options]`

| Option | Meaning | Default |
|---|---|---|
| `-b ADDRESS` | Address to listen on | `127.0.0.1` |
| `-p PORT` | Port, `0` for any free one | `9000` |

`http-client [options] <http://host[:port]/path>`

| Option | Meaning | Default |
|---|---|---|
| `-d FOLDER` | Cache folder | `cache` |
| `-t SECONDS` | Network timeout | `15` |

The client writes the page to standard output and messages to standard error.
The exit code is 0 only when the page was delivered completely.

Ctrl+C stops the servers. The proxy first finishes the requests it has already
accepted; a second Ctrl+C ends it immediately.

## Limits

- Plain HTTP only. HTTPS (`CONNECT`) is not supported by the proxy or the client.
- The proxy handles `GET` requests, one per connection. IPv4 only.
- A name rule blocks that exact name. To block a server however it is reached,
  add its address too.
- The proxy and the chat server have no passwords or encryption, so they listen
  on `127.0.0.1` unless told otherwise. Do not expose them to the internet.
- A server that keeps sending slowly can occupy a proxy worker for as long as it
  likes. The timeout covers silence, not the length of a download.
- The client never refreshes a saved page. Delete the file to download it again.
  It sets no maximum size for a download.

## Background

Originally written in 2024 as individual coursework, later restructured and
hardened.

The restructuring was a substantial, AI-assisted rewrite. The programs keep the
design of the originals: a thread pool and a filter for the proxy, `select()` and
a message queue per client for the chat server, a cache on disk for the HTTP
client. Almost all of the current code, the tests and the documentation were
written with an AI coding assistant (Claude Code), under my direction.

## License

All rights reserved. You may build, run and test the toolkit on your own
computer to evaluate it. Any other use needs permission; see [LICENSE](LICENSE).
