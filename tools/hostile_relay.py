"""Relay TCP connections through a hostile network without root: latency, jitter, bandwidth caps, resets, black holes.

    python3 tools/hostile_relay.py --target HOST:PORT [--listen HOST:PORT] [--profile NAME] [--set KEY=VALUE ...]
                                   [--seed N] [--after SECONDS] [--until SECONDS] [--log FILE] [--bytes FILE]
                                   [--control FILE|-] [--duration SECONDS]
    python3 tools/hostile_relay.py --self-test

The relay listens on --listen (port 0 picks a free port), opens one connection to --target for every client (none while
a black hole is open) and copies the bytes both ways. It prints "Started HostileRelay on tcp://HOST:PORT" like the
programs do, so a script can read the endpoint. It is written for Linux and Windows with the standard library only and
needs neither root nor netem. It does what really happens to TCP connections: delay, a bandwidth limit, a reset, a
connection that goes silent without closing, a refused connect, a reader that stops reading and damaged bytes. Loss and
reordering inside one connection cannot happen over TCP, so the relay never produces them; tools/HOSTILE-NETWORK.md
says why.

Profiles (every value can be overridden with --set KEY=VALUE):
    clean      forwards everything at once
    lan        latency_ms=0.5 jitter_ms=0.2 in each direction
    wan        latency_ms=40 jitter_ms=10 in each direction, so a round trip takes about 80 ms
    slow       latency_ms=20 and bandwidth=32768 bytes per second in each direction
    flaky      latency_ms=5, and each connection is reset after a random time with the mean reset_mean_s=3
    blackhole  blackhole=1: swallows every byte and closes nothing, not even when a peer closes, so only a timeout or a
               heartbeat finds the silent connection; a new connection reaches nothing behind the relay; when the hole
               ends, every connection that lost anything (bytes, its connect or the end of its stream) is reset, because
               TCP never delivers a stream with a gap
    partition  period_s=10 window_s=4: the last window_s of every period refuses new connections (the listening
               socket is closed, so every SYN gets a RST) and holds the open ones; their bytes and closes arrive
               after the window, as they would once TCP retransmits them over a real link
    stall      stall=1: stops reading, so the buffers fill and the sender meets its high-water mark; the held bytes
               arrive when the stall ends
    corrupt    corrupt=0.3: flips one random byte in 30 % of the chunks; ZMTP or CURVE may fail and drop the
               connection, or the damage passes with no error; when the connecting side finds a protocol error, libzmq
               4.3.5 does not connect that socket to that endpoint again

Every random choice comes from random.Random seeded by --seed, the connection number and the direction ("reset" for
the reset time). With the same seed, the connection of the same number draws the same reset time, and the same delays
and flipped bytes for the same chunks. A chunk is what one read returns, so other chunks shift these draws.

--after SECONDS starts the profile and --until SECONDS ends it, both counted from the start; before and after it the
relay forwards cleanly. --duration SECONDS stops the relay.
--control FILE runs the commands appended to FILE after the start (- reads them from standard input), one per line:
    profile NAME [KEY=VALUE ...]   switch to a profile, the open connections follow at once
    set KEY=VALUE [KEY=VALUE ...]  change values of the running profile
    reset                          reset every open connection
    quit                           stop the relay
--log FILE writes one JSON line per event: t (seconds since the start), event and its fields. The events are listen,
profile, set, control, control-error, accept, target-failed, forward, drop, corrupt, reset (the reason flaky, control,
peer or gap), close, partition-begin, partition-end, listen-failed and stop.
--bytes FILE writes the forwarded bytes for tools/zmtp_dissect.py, one line per chunk: SECONDS CONNECTION c2s|s2c HEX.
The drop events count the swallowed bytes, which are not in the byte log.
"""

import argparse
import asyncio
import contextlib
import io
import json
import math
import os
import random
import signal
import socket
import struct
import sys
import tempfile
import threading
import time

# number of bytes read from a socket at once
CHUNK_SIZE = 4096

# number of chunks that wait for their release time in one direction, so a slow link pushes back on the sender
QUEUE_SIZE = 8

# seconds between two checks of a held direction, of a connection for a reset and of the stop request
POLL_INTERVAL = 0.05

# seconds between two reads of the control file
CONTROL_POLL_INTERVAL = 0.1

# seconds the relay waits for the connection to the target
CONNECT_TIMEOUT = 5.0

# seconds the relay waits for a closed connection to end, a peer that reads nothing can hold it open
CLOSE_TIMEOUT = 1.0

# seconds between two attempts to listen again after a partition
REBIND_INTERVAL = 0.2

# the endpoint the relay listens on by default, port 0 picks a free port
DEFAULT_LISTEN = '127.0.0.1:0'

# the prefix of an endpoint and the largest port number
TCP_PREFIX = 'tcp://'
MAXIMUM_PORT = 65535

# directions of the byte log
CLIENT_TO_SERVER = 'c2s'
SERVER_TO_CLIENT = 's2c'

# values of a profile with their types, a profile without a value takes the default
PARAMETER_DEFAULTS = {
    'latency_ms': 0.0,      # delay of every chunk in each direction
    'jitter_ms': 0.0,       # the delay varies uniformly by this much up and down
    'bandwidth': 0,         # bytes per second in each direction, 0 for no limit
    'reset_mean_s': 0.0,    # mean seconds until a connection is reset, 0 for never
    'blackhole': 0,         # 1 swallows every byte and closes nothing
    'period_s': 0.0,        # seconds of one partition cycle, 0 for no partition
    'window_s': 0.0,        # seconds at the end of a cycle that are partitioned
    'stall': 0,             # 1 stops reading
    'corrupt': 0.0,         # probability that a chunk gets one random byte flipped
}

# values that are switches (0 or 1) and values that are probabilities (0 to 1)
SWITCH_PARAMETERS = ('blackhole', 'stall')
PROBABILITY_PARAMETERS = ('corrupt',)

# the named profiles
PROFILES = {
    'clean': {},
    'lan': {'latency_ms': 0.5, 'jitter_ms': 0.2},
    'wan': {'latency_ms': 40.0, 'jitter_ms': 10.0},
    'slow': {'latency_ms': 20.0, 'bandwidth': 32768},
    'flaky': {'latency_ms': 5.0, 'reset_mean_s': 3.0},
    'blackhole': {'blackhole': 1},
    'partition': {'period_s': 10.0, 'window_s': 4.0},
    'stall': {'stall': 1},
    'corrupt': {'corrupt': 0.3},
}

# the profile without any effect
CLEAN_PROFILE = 'clean'


def parse_endpoint(text):
    """Return (host, port) of HOST:PORT or tcp://HOST:PORT, raise ValueError for anything else."""
    if text.startswith(TCP_PREFIX):
        text = text[len(TCP_PREFIX):]
    host, separator, port = text.rpartition(':')
    if not separator or not host or not port.isdigit() or int(port) > MAXIMUM_PORT:
        raise ValueError('"%s" is not HOST:PORT' % text)
    return host, int(port)


def parse_assignments(texts):
    """Return the profile values of KEY=VALUE texts, raise ValueError for an unknown key or a bad value."""
    values = {}
    for text in texts:
        key, separator, value = text.partition('=')
        if not separator or key not in PARAMETER_DEFAULTS:
            raise ValueError('"%s" is not KEY=VALUE with a key of %s' % (text, ', '.join(sorted(PARAMETER_DEFAULTS))))
        try:
            number = float(value)
        except ValueError:
            raise ValueError('"%s" has no number' % text) from None
        if not math.isfinite(number) or number < 0:
            raise ValueError('"%s" is not a number of zero or more' % text)
        if key in SWITCH_PARAMETERS and number not in (0, 1):
            raise ValueError('"%s" is not 0 or 1' % text)
        if key in PROBABILITY_PARAMETERS and number > 1:
            raise ValueError('"%s" is not a probability from 0 to 1' % text)
        values[key] = type(PARAMETER_DEFAULTS[key])(number)
    return values


def parse_control_line(line):
    """Return (command, profile name, values) of a control line, None for a comment, ValueError when malformed."""
    fields = line.split()
    if not fields or fields[0].startswith('#'):
        return None
    command = fields[0].lower()
    if command in ('reset', 'quit') and len(fields) == 1:
        return command, None, {}
    if command == 'profile' and len(fields) >= 2:
        if fields[1] not in PROFILES:
            raise ValueError('unknown profile "%s"' % fields[1])
        return command, fields[1], parse_assignments(fields[2:])
    if command == 'set' and len(fields) >= 2:
        return command, None, parse_assignments(fields[1:])
    raise ValueError('unknown control command "%s"' % line.strip())


def draw_delay(generator, latency_ms, jitter_ms):
    """Return the delay in seconds of one chunk, the latency plus a uniform jitter, never negative."""
    delay_ms = latency_ms
    if jitter_ms > 0:
        delay_ms += generator.uniform(-jitter_ms, jitter_ms)
    return max(0.0, delay_ms / 1000.0)


def get_generator(seed, connection, direction):
    """Return the random generator of one direction of one connection."""
    return random.Random('%d/%d/%s' % (seed, connection, direction))


def get_file_size(path):
    """Return the size of a file, 0 when it does not exist."""
    try:
        return os.path.getsize(path)
    except OSError:
        return 0


async def wait_until_cancelled():
    """Wait until the task is cancelled."""
    await asyncio.get_running_loop().create_future()


def abort_with_reset(writer):
    """Close a connection so that the peer sees a RST instead of an orderly close."""
    sock = writer.get_extra_info('socket')
    if sock is not None:
        try:
            # struct linger is two shorts on Windows and two ints elsewhere
            sock.setsockopt(socket.SOL_SOCKET, socket.SO_LINGER, struct.pack('HH' if os.name == 'nt' else 'ii', 1, 0))
        except OSError:
            pass
    writer.transport.abort()


async def wait_closed(writer):
    """Wait until a closed connection has ended and take its error, so asyncio does not report it as never retrieved."""
    try:
        await asyncio.wait_for(writer.wait_closed(), CLOSE_TIMEOUT)
    except (ConnectionError, OSError, asyncio.TimeoutError):
        pass


class Connection:
    """One client connection with its target connection, its state and its byte counters."""

    def __init__(self, number, client_writer):
        self.number = number
        self.client_writer = client_writer
        self.target_writer = None  # writer of the target connection, None while it is not open
        self.task = asyncio.current_task()
        self.start = time.monotonic()
        self.reset_at = None  # monotonic time of the planned flaky reset, None for none
        self.gap = False  # a black hole swallowed bytes, the end or the connect, no more forwarding
        self.closed = False
        self.was_reset = False
        self.forwarded = {CLIENT_TO_SERVER: 0, SERVER_TO_CLIENT: 0}
        self.dropped = {CLIENT_TO_SERVER: 0, SERVER_TO_CLIENT: 0}

    def get_writers(self):
        """Return the writers of both sides that are open."""
        return [writer for writer in (self.client_writer, self.target_writer) if writer is not None]


class Relay:
    """The relay: a listening socket, its connections and the profile that changes while it runs."""

    def __init__(self, listen, target, seed, log_file, bytes_file):
        self.listen_host, self.listen_port = listen
        self.target = target
        self.seed = seed
        self.log_file = log_file
        self.bytes_file = bytes_file
        self.parameters = dict(PARAMETER_DEFAULTS)
        self.start_time = time.monotonic()
        self.server = None
        self.partitioned = False
        self.partition_task = None
        self.connections = {}  # open connections by number
        self.connection_counter = 0
        self.stop_event = asyncio.Event()

    def get_time(self):
        """Return the seconds since the relay started."""
        return time.monotonic() - self.start_time

    def log(self, event, **fields):
        """Write one JSON line to the event log."""
        if self.log_file is None:
            return
        record = {'t': round(self.get_time(), 6), 'event': event}
        record.update(fields)
        self.log_file.write(json.dumps(record) + '\n')
        self.log_file.flush()

    def log_bytes(self, connection, direction, data):
        """Write forwarded bytes to the byte log."""
        if self.bytes_file is None:
            return
        self.bytes_file.write('%.6f %d %s %s\n' % (self.get_time(), connection, direction, data.hex()))
        self.bytes_file.flush()

    def get_endpoint(self):
        """Return the endpoint the relay listens on."""
        return '%s%s:%d' % (TCP_PREFIX, self.listen_host, self.listen_port)

    def is_holding(self):
        """Return whether nothing is read now: the relay stalls or a partition holds the open connections."""
        return bool(self.parameters['stall']) or self.partitioned

    def is_swallowing(self, connection):
        """Return whether a connection loses bytes: a black hole is open or swallowed bytes, an end or a connect."""
        return bool(self.parameters['blackhole']) or connection.gap

    def swallow(self, connection, direction, data, what):
        """Count what a black hole swallows (bytes, the end of the stream or a connect), the stream has a gap now."""
        connection.gap = True
        connection.dropped[direction] += len(data)
        self.log('drop', connection=connection.number, direction=direction, what=what, bytes=len(data))

    async def start_listening(self):
        """Listen on the endpoint, the first call picks the port when it is 0."""
        self.server = await asyncio.start_server(self.handle_client, self.listen_host, self.listen_port)
        self.listen_port = self.server.sockets[0].getsockname()[1]

    async def apply_profile(self, name, values):
        """Switch to a profile with overridden values, the open connections follow at once."""
        await self.stop_partition_cycle()
        self.parameters = dict(PARAMETER_DEFAULTS)
        self.parameters.update(PROFILES[name])
        self.parameters.update(values)
        self.log('profile', name=name, parameters=self.parameters)
        self.start_partition_cycle()

    async def change_values(self, values):
        """Change values of the running profile."""
        await self.stop_partition_cycle()
        self.parameters.update(values)
        self.log('set', parameters=values)
        self.start_partition_cycle()

    def start_partition_cycle(self):
        """Start the partition cycle when the profile has one."""
        if self.parameters['period_s'] > 0 and self.parameters['window_s'] > 0:
            self.partition_task = asyncio.ensure_future(self.run_partition_cycle())

    async def stop_partition_cycle(self):
        """Stop the partition cycle and end a running partition."""
        if self.partition_task is not None:
            self.partition_task.cancel()
            await asyncio.gather(self.partition_task, return_exceptions=True)
            self.partition_task = None
        await self.end_partition()

    async def run_partition_cycle(self):
        """Partition the network for the last window_s seconds of every period_s seconds."""
        while True:
            period = self.parameters['period_s']
            window = min(self.parameters['window_s'], period)
            await asyncio.sleep(period - window)
            self.begin_partition()
            await asyncio.sleep(window)
            await self.end_partition()

    def begin_partition(self):
        """Refuse new connections by closing the listening socket and hold the open ones."""
        if self.partitioned:
            return
        self.partitioned = True
        if self.server is not None:
            self.server.close()
            self.server = None
        self.log('partition-begin')

    async def end_partition(self):
        """Listen again on the same port and release the held connections."""
        if not self.partitioned:
            return
        while not self.stop_event.is_set():
            try:
                await self.start_listening()
                break
            except OSError as error:
                self.log('listen-failed', error=str(error))
                await asyncio.sleep(REBIND_INTERVAL)
        self.partitioned = False
        self.log('partition-end')

    def reset_connection(self, connection, reason):
        """Reset a connection on both sides: the peers see a RST instead of an orderly close."""
        if connection.closed:
            return
        connection.closed = True
        connection.was_reset = True
        self.log('reset', connection=connection.number, reason=reason)
        for writer in connection.get_writers():
            abort_with_reset(writer)

    def close_connection(self, connection):
        """Close a connection on both sides."""
        if connection.closed:
            return
        connection.closed = True
        for writer in connection.get_writers():
            writer.close()

    async def handle_client(self, client_reader, client_writer):
        """Serve one client: connect to the target unless a black hole is open, and run its directions until it ends."""
        self.connection_counter += 1
        number = self.connection_counter
        peer = client_writer.get_extra_info('peername')
        self.log('accept', connection=number, client='%s:%d' % peer[:2] if peer else 'unknown')
        connection = Connection(number, client_writer)

        # a connect into a black hole reaches nothing behind the relay, the client's bytes are swallowed
        if self.parameters['blackhole']:
            self.swallow(connection, CLIENT_TO_SERVER, b'', 'connect')
            tasks = [asyncio.ensure_future(self.pump(connection, CLIENT_TO_SERVER, client_reader, None))]
        else:
            try:
                target_reader, connection.target_writer = await asyncio.wait_for(
                    asyncio.open_connection(self.target[0], self.target[1]), CONNECT_TIMEOUT)
            except (OSError, asyncio.TimeoutError) as error:
                self.log('target-failed', connection=number, error=str(error) or 'timeout')
                client_writer.close()
                return
            tasks = [asyncio.ensure_future(self.pump(connection, CLIENT_TO_SERVER, client_reader,
                                                     connection.target_writer)),
                     asyncio.ensure_future(self.pump(connection, SERVER_TO_CLIENT, target_reader, client_writer))]
        tasks.append(asyncio.ensure_future(self.watch(connection)))
        self.connections[number] = connection

        # run until a direction ends or the connection is reset
        try:
            await asyncio.wait(tasks, return_when=asyncio.FIRST_COMPLETED)
        finally:
            for task in tasks:
                task.cancel()
            await asyncio.gather(*tasks, return_exceptions=True)
            self.close_connection(connection)
            del self.connections[number]
            self.log('close', connection=number, reset=connection.was_reset, forwarded=connection.forwarded,
                     dropped=connection.dropped, seconds=round(time.monotonic() - connection.start, 6))
            await asyncio.gather(*[wait_closed(writer) for writer in connection.get_writers()])

    async def watch(self, connection):
        """Reset the connection when the flaky profile plans it or when the black hole that made its gap ends."""
        generator = get_generator(self.seed, connection.number, 'reset')
        while not connection.closed:
            await asyncio.sleep(POLL_INTERVAL)

            # a stream with a gap cannot go on
            if connection.gap and not self.parameters['blackhole']:
                self.reset_connection(connection, 'gap')
                return

            # plan the next flaky reset and execute it, the time comes from the seeded generator
            mean = self.parameters['reset_mean_s']
            if mean <= 0:
                connection.reset_at = None
            elif connection.reset_at is None:
                connection.reset_at = time.monotonic() + generator.expovariate(1.0 / mean)
            elif time.monotonic() >= connection.reset_at:
                self.reset_connection(connection, 'flaky')
                return

    async def pump(self, connection, direction, reader, writer):
        """Copy one direction: apply the profile to every chunk and deliver it at its release time."""
        generator = get_generator(self.seed, connection.number, direction)
        queue = asyncio.Queue(QUEUE_SIZE)
        sender = asyncio.ensure_future(self.send_chunks(connection, direction, queue, writer))
        last_release = 0.0
        link_free = 0.0
        try:
            while True:
                # a stall or a partition reads nothing, bytes wait in the stream reader's and then in the socket buffers
                while self.is_holding():
                    await asyncio.sleep(POLL_INTERVAL)
                try:
                    data = await reader.read(CHUNK_SIZE)
                    peer_reset = False
                except (ConnectionError, OSError):
                    data = b''
                    peer_reset = True

                # a partition that began during the read holds what the read brought, an end or a reset too
                while self.partitioned:
                    await asyncio.sleep(POLL_INTERVAL)

                # a black hole swallows the chunk, and the end of the stream too: it closes nothing
                if self.is_swallowing(connection):
                    self.swallow(connection, direction, data, 'bytes' if data else 'end')
                    if not data:
                        await wait_until_cancelled()
                    continue

                # the end of the stream follows the queued chunks, a reset passes on at once
                if peer_reset:
                    self.reset_connection(connection, 'peer')
                    return
                if not data:
                    break

                # damage one byte
                parameters = self.parameters
                if parameters['corrupt'] > 0 and generator.random() < parameters['corrupt']:
                    position = generator.randrange(len(data))
                    damaged = bytearray(data)
                    damaged[position] ^= generator.randrange(1, 256)
                    data = bytes(damaged)
                    self.log('corrupt', connection=connection.number, direction=direction, offset=position)

                # delay, then the time the bytes need on a link of limited bandwidth, never overtaking an earlier chunk
                release = max(time.monotonic() + draw_delay(generator, parameters['latency_ms'],
                                                            parameters['jitter_ms']), last_release)
                if parameters['bandwidth'] > 0:
                    link_free = max(release, link_free) + len(data) / parameters['bandwidth']
                    release = link_free
                last_release = release
                await queue.put((release, data))
            await queue.put(None)
            await sender
        finally:
            sender.cancel()
            await asyncio.gather(sender, return_exceptions=True)

    async def send_chunks(self, connection, direction, queue, writer):
        """Write the chunks of a queue at their release time, return after the end of the stream."""
        while True:
            item = await queue.get()

            # a chunk waits for its release time, a partition holds the chunk or the end of the stream
            if item is not None:
                await asyncio.sleep(max(0.0, item[0] - time.monotonic()))
            while self.partitioned:
                await asyncio.sleep(POLL_INTERVAL)

            # a black hole swallows the chunk or the end of the stream, an end that passes ends the direction
            if self.is_swallowing(connection):
                if item is None:
                    self.swallow(connection, direction, b'', 'end')
                    await wait_until_cancelled()
                self.swallow(connection, direction, item[1], 'bytes')
                continue
            if item is None:
                return
            data = item[1]

            # write the chunk, a peer that is gone is passed on as a reset
            try:
                writer.write(data)
                await writer.drain()
            except (ConnectionError, OSError):
                self.reset_connection(connection, 'peer')
                return
            connection.forwarded[direction] += len(data)
            self.log_bytes(connection.number, direction, data)
            self.log('forward', connection=connection.number, direction=direction, bytes=len(data))

    async def run_control_file(self, path, position):
        """Run the commands appended to a file behind a position, a file written anew starts from its beginning."""
        while True:
            await asyncio.sleep(CONTROL_POLL_INTERVAL)
            try:
                with open(path, 'rb') as control:
                    if os.fstat(control.fileno()).st_size < position:
                        position = 0
                    control.seek(position)
                    data = control.read()
            except OSError:
                continue
            end = data.rfind(b'\n')
            if end < 0:
                continue
            position += end + 1
            for line in data[:end].decode('utf-8', 'replace').splitlines():
                await self.execute_control(line)

    async def run_control_input(self):
        """Run the commands of standard input, a thread reads it because Windows cannot select on it."""
        loop = asyncio.get_running_loop()
        lines = asyncio.Queue()

        def read_lines():
            """Pass every line of standard input to the loop until the input or the loop ends."""
            for line in sys.stdin:
                try:
                    loop.call_soon_threadsafe(lines.put_nowait, line)
                except RuntimeError:
                    return

        threading.Thread(target=read_lines, daemon=True).start()
        while True:
            await self.execute_control(await lines.get())

    async def execute_control(self, line):
        """Run one control line and log it, a bad line is reported and ignored."""
        try:
            parsed = parse_control_line(line)
        except ValueError as error:
            self.log('control-error', line=line.strip(), error=str(error))
            print('control: %s' % error, file=sys.stderr, flush=True)
            return
        if parsed is None:
            return
        command, name, values = parsed
        self.log('control', line=line.strip())
        if command == 'profile':
            await self.apply_profile(name, values)
        elif command == 'set':
            await self.change_values(values)
        elif command == 'reset':
            for connection in list(self.connections.values()):
                self.reset_connection(connection, 'control')
        else:
            self.stop_event.set()

    async def run_schedule(self, name, values, after, until):
        """Forward cleanly until the time after, apply the profile and forward cleanly again from the time until."""
        if after > self.get_time():
            self.log('profile', name=CLEAN_PROFILE, parameters=self.parameters, until=after)
            await asyncio.sleep(after - self.get_time())
        await self.apply_profile(name, values)
        if until is not None:
            await asyncio.sleep(max(0.0, until - self.get_time()))
            await self.apply_profile(CLEAN_PROFILE, {})

    async def run(self, profile, values, after, until, duration, control):
        """Listen, run the profile on its schedule and the control commands until the relay is stopped."""
        self.start_time = time.monotonic()
        await self.start_listening()
        control_position = get_file_size(control) if control not in (None, '-') else 0
        self.log('listen', endpoint=self.get_endpoint(), target='%s%s:%d' % (TCP_PREFIX, self.target[0],
                                                                             self.target[1]))
        print('Started HostileRelay on %s' % self.get_endpoint(), flush=True)

        # stop on SIGINT and SIGTERM where the loop handles signals, Windows raises KeyboardInterrupt instead
        loop = asyncio.get_running_loop()
        for signal_number in (signal.SIGINT, signal.SIGTERM):
            try:
                loop.add_signal_handler(signal_number, self.stop_event.set)
            except (NotImplementedError, RuntimeError):
                pass

        # the schedule and the control commands run beside the connections
        helpers = [asyncio.ensure_future(self.run_schedule(profile, values, after, until))]
        if control == '-':
            helpers.append(asyncio.ensure_future(self.run_control_input()))
        elif control is not None:
            helpers.append(asyncio.ensure_future(self.run_control_file(control, control_position)))

        # wait in short steps until the stop event is set or the duration ends
        deadline = None if duration is None else time.monotonic() + duration
        while not self.stop_event.is_set() and (deadline is None or time.monotonic() < deadline):
            await asyncio.sleep(POLL_INTERVAL)
        await self.shutdown(helpers)

    async def shutdown(self, helpers):
        """Stop the helpers and the partition cycle, close the listening socket and every connection."""
        self.stop_event.set()
        for helper in helpers:
            helper.cancel()
        await asyncio.gather(*helpers, return_exceptions=True)
        if self.partition_task is not None:
            self.partition_task.cancel()
            await asyncio.gather(self.partition_task, return_exceptions=True)
        if self.server is not None:
            self.server.close()
        tasks = [connection.task for connection in self.connections.values()]
        for connection in list(self.connections.values()):
            self.close_connection(connection)
        for task in tasks:
            task.cancel()
        await asyncio.gather(*tasks, return_exceptions=True)
        self.log('stop')


def open_log(path):
    """Open a log file for writing with LF line endings, None for no path."""
    if path is None:
        return None
    return open(path, 'w', encoding='ascii', newline='\n')


def parse_arguments():
    """Parse and check the command line."""
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument('--target', metavar='HOST:PORT', help='the server the relay connects every client to')
    parser.add_argument('--listen', default=DEFAULT_LISTEN, metavar='HOST:PORT',
                        help='the endpoint to listen on, port 0 picks a free port (default %s)' % DEFAULT_LISTEN)
    parser.add_argument('--profile', choices=sorted(PROFILES), default=CLEAN_PROFILE,
                        help='the hostile network (default %s)' % CLEAN_PROFILE)
    parser.add_argument('--set', action='append', default=[], metavar='KEY=VALUE',
                        help='override a value of the profile, the keys are %s' % ', '.join(sorted(PARAMETER_DEFAULTS)))
    parser.add_argument('--seed', type=int, default=0, help='seed of the random choices (default 0)')
    parser.add_argument('--after', type=float, default=0.0, metavar='SECONDS',
                        help='seconds since the start when the profile starts (default 0)')
    parser.add_argument('--until', type=float, default=None, metavar='SECONDS',
                        help='seconds since the start when the profile ends and clean forwarding returns '
                             '(default never)')
    parser.add_argument('--log', metavar='FILE', help='file of the JSON-lines event log (default none)')
    parser.add_argument('--bytes', metavar='FILE', help='file of the byte log for tools/zmtp_dissect.py (default none)')
    parser.add_argument('--control', metavar='FILE',
                        help='file whose appended lines are control commands, - for standard input (default none)')
    parser.add_argument('--duration', type=float, default=None, metavar='SECONDS',
                        help='seconds after which the relay stops (default never)')
    parser.add_argument('--self-test', action='store_true', help='run the built-in checks and exit')
    arguments = parser.parse_args()
    if arguments.self_test:
        return arguments

    # check the values
    if arguments.target is None:
        parser.error('--target HOST:PORT is required')
    try:
        arguments.listen = parse_endpoint(arguments.listen)
        arguments.target = parse_endpoint(arguments.target)
        arguments.set = parse_assignments(arguments.set)
    except ValueError as error:
        parser.error(str(error))
    if arguments.after < 0 or (arguments.until is not None and arguments.until <= arguments.after):
        parser.error('--after must be 0 or more and --until later than --after')
    if arguments.duration is not None and arguments.duration <= 0:
        parser.error('--duration must be more than 0')
    return arguments


async def run_relay(arguments, log_file, bytes_file):
    """Create the relay in the running event loop and run it until it stops."""
    relay = Relay(arguments.listen, arguments.target, arguments.seed, log_file, bytes_file)
    await relay.run(arguments.profile, arguments.set, arguments.after, arguments.until, arguments.duration,
                    arguments.control)


# ---------------------------------------------------------------- self-test

class EchoServer:
    """The target of the self-test: returns every byte, counts the connections it accepts and sees end."""

    def __init__(self):
        self.server = None
        self.port = 0
        self.accepted = 0
        self.ended = 0
        self.received = bytearray()  # every byte of every connection

    async def start(self):
        """Listen on a free port."""
        self.server = await asyncio.start_server(self.echo, '127.0.0.1', 0)
        self.port = self.server.sockets[0].getsockname()[1]

    async def echo(self, reader, writer):
        """Copy the reader to the writer until the connection ends."""
        self.accepted += 1
        try:
            while True:
                data = await reader.read(CHUNK_SIZE)
                if not data:
                    break
                self.received += data
                writer.write(data)
                await writer.drain()
        except (ConnectionError, OSError):
            pass
        self.ended += 1
        writer.close()
        await wait_closed(writer)


async def read_exactly(reader, size, timeout):
    """Return size bytes from a reader, None when they do not arrive in time or the connection ends."""
    try:
        return await asyncio.wait_for(reader.readexactly(size), timeout)
    except (asyncio.TimeoutError, asyncio.IncompleteReadError, ConnectionError, OSError):
        return None


async def read_end(reader, timeout):
    """Return 'end' when the connection ends within the timeout, 'data' when bytes arrive and 'open' otherwise."""
    try:
        data = await asyncio.wait_for(reader.read(1), timeout)
    except (ConnectionError, OSError):
        return 'end'
    except asyncio.TimeoutError:
        return 'open'
    return 'data' if data else 'end'


async def check_profiles(relay, echo_server, bytes_path, failures):
    """Send bytes through every kind of fault and record what differs from the expectation."""
    async def connect():
        """Open a client connection to the relay."""
        return await asyncio.open_connection('127.0.0.1', relay.listen_port)

    async def round_trip(data, timeout=2.0):
        """Send bytes through a new connection and return the echo, None when it fails, and the seconds it took."""
        try:
            reader, writer = await connect()
        except OSError:
            return None, 0.0
        start = time.monotonic()
        writer.write(data)
        echo = await read_exactly(reader, len(data), timeout)
        seconds = time.monotonic() - start
        writer.close()
        return echo, seconds

    # clean, and the byte log is what the dissector reads: a NULL greeting and a READY command
    greeting = bytes.fromhex('ff00000000000000017f0301' + '4e554c4c' + '00' * 16 + '00' + '00' * 31)
    ready = bytes.fromhex('0419055245414459' + '0b536f636b65742d54797065' + '00000003524551')
    echo, _ = await round_trip(greeting + ready)
    if echo != greeting + ready:
        failures.append('the clean profile changed the bytes')
    await asyncio.sleep(0.1)
    import zmtp_dissect
    with open(bytes_path, encoding='ascii') as bytes_log:
        dissected, problems = zmtp_dissect.dissect(bytes_log.read().splitlines())
    text = '\n'.join(dissected)
    if problems or 'GREETING version=3.1 mechanism=NULL' not in text or 'Socket-Type="REQ"' not in text \
            or 'client>server' not in text or 'server>client' not in text:
        failures.append('the byte log does not dissect: %s' % text)

    # latency: 50 ms each way
    await relay.apply_profile(CLEAN_PROFILE, {'latency_ms': 50.0})
    echo, seconds = await round_trip(b'ping')
    if echo != b'ping' or not 0.095 <= seconds <= 1.0:
        failures.append('a latency of 50 ms each way gave a round trip of %.3f s' % seconds)

    # bandwidth: 10000 bytes at 50000 bytes per second take 0.2 s each way, partly at the same time
    await relay.apply_profile('slow', {'latency_ms': 0.0, 'bandwidth': 50000})
    echo, seconds = await round_trip(b'x' * 10000, 5.0)
    if echo != b'x' * 10000 or not 0.25 <= seconds <= 2.0:
        failures.append('the bandwidth cap gave %.3f s for 10000 bytes at 50000 bytes per second' % seconds)

    # black hole: an open connection that sends gets no answer and stays open, the close of another stays inside
    await relay.apply_profile(CLEAN_PROFILE, {})
    quiet_reader, quiet_writer = await connect()
    lost_reader, lost_writer = await connect()
    closing_reader, closing_writer = await connect()
    await asyncio.sleep(0.1)
    received = len(echo_server.received)
    ended = echo_server.ended
    await relay.execute_control('profile blackhole')
    lost_writer.write(b'lost')
    if await read_exactly(lost_reader, 4, 0.3) is not None or lost_reader.at_eof():
        failures.append('the black hole answered or closed the connection')
    closing_writer.close()
    await asyncio.sleep(0.2)
    if echo_server.ended != ended:
        failures.append('the black hole passed a close on')

    # black hole: a new connection reaches nothing behind the relay
    accepted = echo_server.accepted
    new_reader, new_writer = await connect()
    new_writer.write(b'nobody')
    await asyncio.sleep(0.2)
    if echo_server.accepted != accepted:
        failures.append('a connect into the black hole reached the server')

    # black hole ends: the connections with a gap forward nothing more and are reset, one without a gap goes on
    await relay.execute_control('profile clean')
    lost_writer.write(b'more')
    if await read_end(new_reader, 1.0) != 'end' or await read_end(lost_reader, 1.0) != 'end':
        failures.append('the connections with a gap were not reset when the hole ended')
    await asyncio.sleep(0.2)
    if echo_server.ended != ended + 2:
        failures.append('the server saw %d connections end instead of 2' % (echo_server.ended - ended))
    quiet_writer.write(b'quiet')
    if await read_exactly(quiet_reader, 5, 1.0) != b'quiet':
        failures.append('a connection that lost nothing did not go on after the black hole')
    if bytes(echo_server.received[received:]) != b'quiet':
        failures.append('bytes of a connection with a gap reached the server: %s' % echo_server.received[received:])
    for writer in (lost_writer, new_writer, quiet_writer):
        writer.close()

    # stall: the relay stops reading, the bytes wait and arrive after the switch
    await relay.execute_control('profile stall')
    reader, writer = await connect()
    writer.write(b'held')
    if await read_exactly(reader, 4, 0.3) is not None:
        failures.append('the stalled relay forwarded')
    await relay.execute_control('profile clean')
    if await read_exactly(reader, 4, 1.0) != b'held':
        failures.append('the stalled bytes did not arrive after the stall')
    writer.close()

    # flaky: the relay resets the connection
    await relay.execute_control('profile flaky reset_mean_s=0.1')
    reader, writer = await connect()
    if await read_end(reader, 3.0) != 'end':
        failures.append('the flaky profile did not end the connection')
    writer.close()

    # corrupt: every chunk gets one damaged byte in each direction
    await relay.execute_control('profile corrupt corrupt=1.0')
    sent = bytes(range(64))
    echo, _ = await round_trip(sent)
    if echo is None or echo == sent or len(echo) != len(sent):
        failures.append('the corrupt profile did not damage the bytes')

    # partition: a period of 1.0 s with a window of 0.5 s refuses connects from 0.5 s to 1.0 s and holds the open
    # connections, whose bytes and reset arrive after the window
    await relay.execute_control('profile clean')
    reader, writer = await connect()
    _, resetting_writer = await connect()
    await asyncio.sleep(0.1)
    ended = echo_server.ended
    start = time.monotonic()
    await relay.execute_control('profile partition period_s=1.0 window_s=0.5')
    await asyncio.sleep(0.7 - (time.monotonic() - start))
    try:
        # no connect may get through: it is refused, or it is still waiting after 0.2 s
        _, refused_writer = await asyncio.wait_for(connect(), 0.2)
        refused_writer.close()
        failures.append('a connect succeeded in the partition window')
    except (ConnectionRefusedError, asyncio.TimeoutError):
        pass
    writer.write(b'later')
    abort_with_reset(resetting_writer)
    if await read_exactly(reader, 5, 0.1) is not None or echo_server.ended != ended:
        failures.append('the partition forwarded bytes or a reset in its window')
    if await read_exactly(reader, 5, 1.0) != b'later':
        failures.append('the bytes held by the partition did not arrive after the window')
    await asyncio.sleep(0.1)
    if echo_server.ended != ended + 1:
        failures.append('the reset held by the partition did not arrive after the window')
    writer.close()
    echo, _ = await round_trip(b'again')
    if echo != b'again':
        failures.append('the relay did not listen again after the partition')

    # a reset from the control input
    await relay.execute_control('profile clean')
    reader, writer = await connect()
    await asyncio.sleep(0.1)
    await relay.execute_control('reset')
    if await read_end(reader, 2.0) != 'end':
        failures.append('the control command reset did not end the connection')
    writer.close()


async def check_control_and_schedule(relay, directory, failures):
    """Check the control file and the schedule of --after and --until."""
    # commands appended to the control file after the start run, a file written anew starts from its beginning
    control_path = os.path.join(directory, 'relay.control')
    with open(control_path, 'w', encoding='ascii', newline='\n') as control:
        control.write('quit\n')
    task = asyncio.ensure_future(relay.run_control_file(control_path, get_file_size(control_path)))
    errors = io.StringIO()
    with contextlib.redirect_stderr(errors):
        with open(control_path, 'a', encoding='ascii', newline='\n') as control:
            control.write('set latency_ms=7\ndance\n')
        await asyncio.sleep(0.3)
    if relay.stop_event.is_set() or relay.parameters['latency_ms'] != 7.0:
        failures.append('the appended control line did not run alone: latency %s' % relay.parameters['latency_ms'])
    if errors.getvalue() != 'control: unknown control command "dance"\n':
        failures.append('the bad control line was reported as "%s"' % errors.getvalue())
    with open(control_path, 'w', encoding='ascii', newline='\n') as control:
        control.write('profile wan\n')
    await asyncio.sleep(0.3)
    task.cancel()
    await asyncio.gather(task, return_exceptions=True)
    if relay.parameters['latency_ms'] != PROFILES['wan']['latency_ms']:
        failures.append('a control file written anew was not read from its beginning')

    # the profile starts at after and ends at until, both counted from the start
    start = relay.get_time()
    task = asyncio.ensure_future(relay.run_schedule('blackhole', {}, start + 0.1, start + 0.3))
    await asyncio.sleep(0.2)
    if not relay.parameters['blackhole']:
        failures.append('the profile did not start at after')
    await task
    if relay.get_time() - start < 0.3 or relay.parameters != PARAMETER_DEFAULTS:
        failures.append('the schedule took %.3f s and ended with %s' % (relay.get_time() - start, relay.parameters))


async def check_program(echo_server, failures):
    """Run the relay as a program, read its endpoint, send through it and stop it from standard input."""
    process = await asyncio.create_subprocess_exec(
        sys.executable, os.path.abspath(__file__), '--target', '127.0.0.1:%d' % echo_server.port, '--control', '-',
        '--profile', 'lan', '--duration', '20', stdin=asyncio.subprocess.PIPE, stdout=asyncio.subprocess.PIPE)
    line = (await asyncio.wait_for(process.stdout.readline(), 10.0)).decode('ascii').strip()
    prefix = 'Started HostileRelay on %s127.0.0.1:' % TCP_PREFIX
    if not line.startswith(prefix):
        failures.append('the program printed "%s"' % line)
    else:
        reader, writer = await asyncio.open_connection('127.0.0.1', int(line[len(prefix):]))
        writer.write(b'program')
        if await read_exactly(reader, 7, 2.0) != b'program':
            failures.append('the program did not forward')
        writer.close()
    process.stdin.write(b'quit\n')
    await process.stdin.drain()
    try:
        code = await asyncio.wait_for(process.wait(), 10.0)
    except asyncio.TimeoutError:
        process.kill()
        code = await process.wait()
    if code != 0:
        failures.append('the program stopped with %d after quit' % code)


async def run_self_test_cases(directory, failures):
    """Run the relay against an echo server through every kind of fault and record what differs from the expectation."""
    echo_server = EchoServer()
    await echo_server.start()
    log_path = os.path.join(directory, 'relay.jsonl')
    bytes_path = os.path.join(directory, 'relay.bytes')
    with open_log(log_path) as log_file, open_log(bytes_path) as bytes_file:
        relay = Relay(('127.0.0.1', 0), ('127.0.0.1', echo_server.port), 7, log_file, bytes_file)
        await relay.start_listening()
        await check_profiles(relay, echo_server, bytes_path, failures)
        await check_control_and_schedule(relay, directory, failures)
        await relay.shutdown([])
    await check_program(echo_server, failures)
    echo_server.server.close()

    # the event log is JSON lines with the events of the run
    with open(log_path, encoding='ascii') as log_file:
        events = [json.loads(line) for line in log_file]
    names = {event['event'] for event in events}
    for name in ('accept', 'forward', 'profile', 'drop', 'reset', 'corrupt', 'partition-begin', 'partition-end',
                 'control', 'control-error', 'set', 'close', 'stop'):
        if name not in names:
            failures.append('the event log has no %s event' % name)
    reasons = {event['reason'] for event in events if event['event'] == 'reset'}
    if reasons != {'gap', 'flaky', 'control', 'peer'}:
        failures.append('the resets had the reasons %s' % sorted(reasons))


def check_pure_functions(failures):
    """Check the parsers and the seeded draws."""
    # endpoints
    if parse_endpoint('tcp://127.0.0.1:5555') != ('127.0.0.1', 5555):
        failures.append('endpoint with tcp:// prefix')
    for bad in ('5555', 'host:', 'host:99999', ':80'):
        try:
            parse_endpoint(bad)
            failures.append('endpoint "%s" was accepted' % bad)
        except ValueError:
            pass

    # control lines and values
    if parse_control_line('profile wan latency_ms=100') != ('profile', 'wan', {'latency_ms': 100.0}):
        failures.append('control line profile')
    if parse_control_line('set stall=1 bandwidth=1000') != ('set', None, {'stall': 1, 'bandwidth': 1000}):
        failures.append('control line set')
    if parse_control_line('  # comment') is not None or parse_control_line('') is not None:
        failures.append('control comment')
    for bad in ('profile nothing', 'set latency=1', 'dance', 'set latency_ms=x', 'set latency_ms=-1',
                'set jitter_ms=nan', 'set stall=2', 'set corrupt=1.5', 'reset now'):
        try:
            parse_control_line(bad)
            failures.append('control line "%s" was accepted' % bad)
        except ValueError:
            pass

    # the same seed draws the same delays, another seed, connection or direction does not
    def get_delays(seed, connection, direction):
        """Return ten delays."""
        generator = get_generator(seed, connection, direction)
        return [draw_delay(generator, 40.0, 10.0) for _ in range(10)]

    if get_delays(7, 1, CLIENT_TO_SERVER) != get_delays(7, 1, CLIENT_TO_SERVER):
        failures.append('the same seed gave different delays')
    if get_delays(7, 1, CLIENT_TO_SERVER) in (get_delays(8, 1, CLIENT_TO_SERVER), get_delays(7, 2, CLIENT_TO_SERVER),
                                              get_delays(7, 1, SERVER_TO_CLIENT)):
        failures.append('another seed, connection or direction gave the same delays')
    if not all(0.030 <= value <= 0.050 for value in get_delays(7, 1, CLIENT_TO_SERVER)):
        failures.append('a delay of 40 ms with a jitter of 10 ms left its range')
    if draw_delay(get_generator(1, 1, CLIENT_TO_SERVER), 1.0, 5.0) < 0.0:
        failures.append('a negative delay')


def self_test():
    """Check the parsers, run the relay against an echo server through every kind of fault, return the exit code."""
    failures = []
    check_pure_functions(failures)

    # the dissector that reads the byte log is imported from this directory, without leaving a __pycache__ behind
    sys.dont_write_bytecode = True
    with tempfile.TemporaryDirectory() as directory:
        asyncio.run(run_self_test_cases(directory, failures))

    # notify the user
    for failure in failures:
        print('self-test failed: %s' % failure)
    if failures:
        return 1
    print('self-test passed')
    return 0


def main():
    """Run the relay or its self-test, return the exit code."""
    arguments = parse_arguments()
    if arguments.self_test:
        return self_test()

    # run until quit, a signal or the end of the duration
    log_file = None
    bytes_file = None
    try:
        log_file = open_log(arguments.log)
        bytes_file = open_log(arguments.bytes)
        asyncio.run(run_relay(arguments, log_file, bytes_file))
    except KeyboardInterrupt:
        pass
    except OSError as error:
        print('hostile_relay: %s' % error, file=sys.stderr)
        return 1
    finally:
        for log in (log_file, bytes_file):
            if log is not None:
                log.close()
    return 0


if __name__ == '__main__':
    sys.exit(main())
