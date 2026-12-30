# Design

## Overview

```
src/common   sockets, HTTP parsing, thread pool, stop signals
src/proxy    filter rules and the proxy
src/chat     chat server
src/client   URL handling, cache and the HTTP client
```

Each program has a small `main.c` that only reads the command line. The rest
can be linked into tests.

## Proxy: a thread pool

```
main thread                         worker threads
accept() ─► queue (bounded) ─►  read ─► parse ─► filter ─► connect ─► relay
        └─ full: 503
```

Handling a request means waiting: for the client, for DNS, for the origin
server. With one thread, a single slow server would stop everyone. A new thread
per connection would allow any number of threads. The pool sits in between: a
fixed number of workers and a queue with a limit. When the queue is full, the
client gets an immediate `503` instead of waiting without end.

**Shutting down.** Workers sleep on a condition variable while the queue is
empty. The `stopping` flag changes under the same mutex they hold when they
check the queue. With a different mutex, a worker could check the flag, miss the
wake-up and sleep forever. Accepted jobs always finish before the program ends.

**Stopping by signal.** Very few functions may be called in a signal handler, so
the handler only writes one byte to a pipe. The main loop watches the pipe and
the listening socket with the same `poll()` call. The handler works once per
signal: if a slow download delays the end, a second Ctrl+C gets the default
action and ends the program at once.

### Reading a request

The parser accepts only what it fully understands and answers `400` to the
rest. If a proxy and a server read the same bytes differently, a request can be
smuggled past the filter. For that reason it refuses duplicate `Host` headers,
line breaks without a carriage return, tabs in the request line, spaces before a
colon and a body on `GET`.

A browser sends a proxy the full URL: `GET http://site/page`. The host in the
URL decides the destination, so that host is checked by the filter and the
`Host` header is replaced with it.

The rewritten request is built in a new buffer by a writer that checks the
remaining space on each write. Headers that concern only one connection
(`Connection` and those it names, `Keep-Alive` and others) are left out. The
proxy adds `Via`, and a request that already carries its own `Via` entry is a
loop.

### Filtering

1. The host name is compared with the name rules before any DNS lookup.
2. The name is resolved, and the address is compared with the network rules.
3. The proxy connects to that same address.

Because there is no second lookup, a DNS server cannot return a harmless address
for the check and a different one for the connection. Other spellings of an
address, such as `127.1` or `2130706433`, are covered since rules see the
resolved address. One address needs special care: Linux connects to `127.0.0.1`
when asked for `0.0.0.0`. The program replaces it before the check, so a rule for
`127.0.0.0/8` also applies there.

An invalid rule stops the program at start-up with its line number. Ignoring it
would leave something unblocked without anyone noticing.

### Answers the proxy creates

| Status | Situation |
|---|---|
| 400 | The request is not valid |
| 403 | A filter rule matches |
| 404 | The host name cannot be resolved |
| 408 | The headers did not arrive in time |
| 431 | The headers are larger than 8 KiB |
| 500 | The server cannot be reached or closed without an answer |
| 501 | A method other than `GET` |
| 503 | The queue is full |
| 504 | The server did not answer in time |
| 508 | The request came back to the proxy |

Many proxies use `502` where this one uses `404` and `500`. Those two come from
the original design.

The time limit for reading a request covers all headers together. A limit per
read would let a client hold a worker for hours by sending one byte at a time.

## Chat server: one thread

The chat server mostly copies small messages and never waits for DNS or another
server. One thread with `select()` is enough, and without shared data it needs
no locks.

Sockets are non-blocking. Each client has its own queue of messages, and each
message remembers how much of it was sent, because `send()` may accept only a
part. The server watches a socket for writing only while its queue has data;
otherwise `select()` would return at once every time and use a full CPU core.

- **Slow readers.** A client that does not read would make its queue grow until
  memory runs out. Above 4 MiB it is disconnected; the others are not affected.
  The limit counts the memory of each message including its bookkeeping, which
  matters for very short messages. The total is at most 4 MiB for each client.
- **Removing clients.** A client is only marked during the pass over the list
  and removed afterwards, so the loop never touches freed memory.
- **`FD_SETSIZE`.** `select()` can watch descriptors below 1024 on Linux. Higher
  ones are refused, because `FD_SET` would write outside its array. More clients
  than that would need `poll()` or `epoll`.
- **Byte stream.** TCP does not keep message borders. The server passes bytes on
  as they arrive, so one long message may reach others in several pieces.

## HTTP client: a safe cache

- The file name comes from the URL, so `.` and `..` segments are refused.
  Otherwise `http://host/../../file` could write outside the cache folder.
- Folders are opened one by one with `openat()` and `O_NOFOLLOW`. A symbolic link
  inside the cache is never followed, neither for reading nor for writing. The
  cache folder itself may be a link, because the user chooses it.
- The folder is named `host:port` if the port is not 80. A host name cannot
  contain a colon, so two servers never share a folder.
- A download goes to a temporary file that is renamed when it is complete. An
  interrupted download is never mistaken for a saved page.
- Only `200` answers are saved. `Content-Length` shows whether the body is
  complete; without it, the end of the connection ends the body.
- The request uses HTTP/1.0, so servers do not send chunked bodies.
- `/a` and `/a/b` cannot both be saved, because `a` would be a file and a folder.
  The page is still printed, with an error message and exit code 1.

## Tests

Unit tests cover the parts without network access: thread pool, parser, filter
and URLs. The chat room is tested with socket pairs. The parser also gets 50,000
damaged requests, produced from a fixed seed so that a failure can be repeated.

Integration tests start the real programs on free ports and act as clients and
servers around them. No website is contacted. Two tests look up a name that
cannot exist (`missing.invalid`), which outside the container may send a DNS
query. The tests include 300 parallel requests, clients that disconnect early,
silent servers and stopping while a request is running.

ThreadSanitizer is used for the unit tests and the proxy. The other two programs
have one thread, so there are no data races to look for.
