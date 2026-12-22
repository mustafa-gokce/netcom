# The hostile network

`tools/hostile_relay.py` puts a bad network between a ZeroMQ client and its server, on Linux and on Windows, without
root and without `netem`. It is a user-space TCP relay: it listens, opens one connection to the target for every
client (none while a black hole is open) and copies the bytes both ways, late, slowly, not at all or damaged, as the
profile says. Lecture L020 builds it, the guides of examples 16 and 30 use it, and the fault tests of the case studies
run on it.

## Start it

```
python3 tools/hostile_relay.py --listen 127.0.0.1:0 --target 127.0.0.1:5555 --profile wan --seed 7 \
    --log build/relay.jsonl --bytes build/relay.bytes
```

The relay prints `Started HostileRelay on tcp://127.0.0.1:<port>`, the same start line as the programs of netcom, so a
script reads the endpoint from it. Port 0 lets the system pick the port. The client connects to the relay in place of
the server; the server needs no change. On Windows the command is the same with `python` in place of `python3`.

## Profiles

Every value can be changed with `--set KEY=VALUE`; the keys are `latency_ms`, `jitter_ms`, `bandwidth`,
`reset_mean_s`, `blackhole`, `period_s`, `window_s`, `stall` and `corrupt`.

| Profile | Values | What the peers see |
|---|---|---|
| `clean` | none | every byte at once, the relay is invisible |
| `lan` | `latency_ms=0.5 jitter_ms=0.2` in each direction | a local network |
| `wan` | `latency_ms=40 jitter_ms=10` in each direction | a round trip of about 80 ms |
| `slow` | `latency_ms=20 bandwidth=32768` bytes per second in each direction | a thin link: large messages take seconds, the sender meets its high-water mark |
| `flaky` | `latency_ms=5 reset_mean_s=3` | every connection is reset after a random time with a mean of 3 s, libzmq reconnects |
| `blackhole` | `blackhole=1` | every byte is swallowed and nothing is closed, not even when a peer closes; only a timeout or a heartbeat finds the silent connection, and a new connection reaches nothing behind the relay |
| `partition` | `period_s=10 window_s=4` | the last 4 s of every 10 s refuse new connections (every SYN gets a RST) and hold the open ones, whose bytes and closes arrive after the window |
| `stall` | `stall=1` | the relay stops reading, the buffers fill and the sender meets its high-water mark; the held bytes arrive when the stall ends |
| `corrupt` | `corrupt=0.3` | one random byte is flipped in 30 % of the chunks: ZMTP or CURVE may fail and drop the connection, or the damage passes with no error |

When a black hole ends, every connection that lost anything (bytes, its connect or the end of its stream) is reset,
because TCP never delivers a stream with a gap. When the connecting side finds a protocol error, which `corrupt` can
cause, libzmq 4.3.5 does not connect that socket to that endpoint again.

## Seeds and time

Every random choice comes from `random.Random`, seeded by `--seed`, the number of the connection and the direction
(`reset` for the reset time). With the same seed, the connection of the same number draws the same reset time, and the
same delays and flipped bytes for the same chunks. A chunk is what one read returns, so other chunks shift these draws.

`--after SECONDS` starts the profile and `--until SECONDS` ends it, both counted from the start of the relay; before
and after the window the relay forwards cleanly. `--duration SECONDS` stops the relay. The guide of example 16 uses
`--profile blackhole --after 5 --until 12`: the connection works, goes silent for seven seconds and works again.

`--control FILE` reads commands appended to the file while the relay runs, `-` reads them from standard input:
`profile NAME [KEY=VALUE ...]` switches the profile of every open connection at once, `set KEY=VALUE ...` changes
values of the running profile, `reset` resets every open connection and `quit` stops the relay.

## Logs

`--log FILE` writes one JSON line per event with `t`, the seconds since the start, the name of the event and its
fields. The events are `listen`, `profile`, `set`, `control`, `control-error`, `accept`, `target-failed`, `forward`,
`drop`, `corrupt`, `reset` (with the reason `flaky`, `control`, `peer` or `gap`), `close`, `partition-begin`,
`partition-end`, `listen-failed` and `stop`.

`--bytes FILE` writes the forwarded bytes, one line per chunk: `SECONDS CONNECTION c2s|s2c HEX`.
`python3 tools/zmtp_dissect.py build/relay.bytes` turns them into the greeting, the handshake commands, the
heartbeats and the frames of ZMTP 3.0 and 3.1. The bytes that a black hole swallowed are not in the byte log; the
`drop` events count them.

## What TCP can and cannot do

The relay does only what really happens to a TCP connection: delay, a bandwidth limit, a reset, a connection that goes
silent without closing, a refused connect, a reader that stops reading and damaged bytes.

It never loses or reorders bytes inside a connection, because TCP cannot do that to its application. A lost segment is
sent again by the kernel of the sender, and the receiver hands the bytes over in order, so loss on the wire reaches
ZeroMQ as latency and, when it lasts, as a stall. Damage aside, the network loses a message only with its connection:
after a reset, or a silence that ends in a reset, a retransmission timeout or a failed heartbeat. Sockets drop messages
too: some types at the high-water mark, any at a close with linger 0, a PUB without a subscriber, a ROUTER by default
for an unknown id. netcom looks for loss in stream sequence numbers (L045) and request retries (L043), not inside TCP.

Damaged bytes do reach the application, because the checksum of TCP is weak and a relay or a broken device can damage
data above it. A damaged mechanism name in the ZMTP greeting ends the connection with a protocol error; the filler of
the greeting is not checked. A damaged frame header can merge or drop messages with no error, or end the connection with
a protocol error. Without CURVE, a damaged byte inside the body of a frame passes ZMTP: the readers of netcom refuse a
body that breaks the MessagePack format or a limit, but a flipped bit inside a number stays unseen. CURVE authenticates
every body, so a damaged one ends the connection with a protocol error; frame flags and sizes travel outside its box.

## Windows equivalents

The demos of the course are written for a Linux shell. In PowerShell 7 on Windows these commands do the same:

| Linux | PowerShell 7 |
|---|---|
| `python3 tools/hostile_relay.py ...` | `python tools/hostile_relay.py ...` |
| `command &` | `Start-Process -NoNewWindow python -ArgumentList '...'` |
| `kill -9 PID` | `Stop-Process -Id PID -Force` |
| `ss -tnp` | `Get-NetTCPConnection` |
| `grep TEXT FILE` | `Select-String TEXT FILE` |
| `xxd FILE` | `Format-Hex FILE` |
| `truncate -s SIZE FILE` | `$file = [IO.File]::Open((Convert-Path FILE), 'Open'); $file.SetLength(SIZE); $file.Close()` |

## Check it

`python3 tools/hostile_relay.py --self-test` runs the built-in checks of every kind of fault against a local echo
server; the tools job of the CI runs it.
