"""Talk ZWS 2.0, the WebSocket mapping of ZeroMQ, to a libzmq ws:// socket with the standard library only.

    python3 tools/zws_client.py ENDPOINT [TEXT] [--protocol NAME] [--seconds N]
    python3 tools/zws_client.py ENDPOINT --subscribe PREFIX [--fleet] [--count N] [--seconds N] [--protocol NAME]
    python3 tools/zws_client.py ENDPOINT --plain-get [--seconds N]
    python3 tools/zws_client.py --self-test

ENDPOINT is ws://HOST:PORT/PATH. The client sends the HTTP upgrade of RFC 6455 with the subprotocol of --protocol
(default ZWS2.0) and prints the status line and the subprotocol that the server chose. ZWS 2.0 (RFC 45) carries one
ZeroMQ frame in one binary WebSocket message whose first byte is the flag byte: 0x00 the last frame, 0x01 more frames
follow, 0x02 a command. libzmq 4.3.5 offers "ZWS2.0/NULL,ZWS2.0" as a client and accepts both as a server: with bare
ZWS2.0 the two peers swap one routing-id frame each and run no mechanism, with ZWS2.0/NULL they run the NULL handshake
of ZMTP, a READY command with the socket type in its metadata.

Without --subscribe the client plays a REQ: it sends TEXT (default "ping") behind the empty delimiter of a REQ
envelope and prints every frame it receives as (flag, text) until the reply, as in
    frames [(0, ''), (1, ''), (0, 'pong to ping')]
where the first frame is the routing id of the server. With --subscribe it plays a SUB: libzmq's ws encoder has no
SUBSCRIBE command, so a subscription is a message whose body starts with the byte 01 and goes on with the prefix
(00 01 61 62 63 on the wire for "abc"), and every message that arrives is printed. With --fleet the messages are
fleetscope publications, a topic frame and an envelope frame, decoded with tools/msgpack_reference.py: one line per
SAMPLE and a gap count per topic from the request id, which is the sequence of the topic. --plain-get sends a GET
without the upgrade headers; libzmq closes the connection, and its monitor reports HANDSHAKE_FAILED_PROTOCOL with
ZMQ_PROTOCOL_ERROR_WS_UNSPECIFIED.

The exit code is 0 when the reply arrived, when at least one message (--count messages with --count) arrived, or when
the server closed a plain GET without an upgrade; 1 otherwise, 64 for a wrong command line.
"""

import argparse
import base64
import hashlib
import os
import socket
import struct
import sys
import threading
import time

import msgpack_reference

# the GUID of RFC 6455 that the server appends to the key of the client before the SHA-1
WEBSOCKET_GUID = '258EAFA5-E914-47DA-95CA-C5AB0DC85B11'

# opcodes of RFC 6455 and the final bit of the first byte
OPCODE_CONTINUATION = 0x0
OPCODE_BINARY = 0x2
OPCODE_CLOSE = 0x8
OPCODE_PING = 0x9
OPCODE_PONG = 0xA
FINAL_BIT = 0x80
MASK_BIT = 0x80

# payload sizes of the short form and of the 16-bit form of a WebSocket frame
SHORT_PAYLOAD_LIMIT = 125
EXTENDED_16_MARKER = 126
EXTENDED_64_MARKER = 127
EXTENDED_16_LIMIT = 0xFFFF

# flag bytes of ZWS 2.0 and the first byte of a subscription message
ZWS_LAST_FLAG = 0x00
ZWS_MORE_FLAG = 0x01
ZWS_COMMAND_FLAG = 0x02
SUBSCRIBE_BYTE = 0x01

# subprotocols of ZWS 2.0 that the client knows
BARE_PROTOCOL = 'ZWS2.0'
NULL_PROTOCOL = 'ZWS2.0/NULL'

# fleetscope: message type of a SAMPLE envelope and the fields of an envelope and of a sample
SAMPLE_MESSAGE_TYPE = 0x0301
ENVELOPE_FIELD_COUNT = 5
SAMPLE_FIELD_COUNT = 4

# limits of the decoder, the default message limits of CMakeLists.txt, so a hostile server can not make it allocate
MAXIMUM_MESSAGE_SIZE = 65536

# sizes of a read and of the HTTP response head
READ_SIZE = 65536
MAXIMUM_HEAD_SIZE = 8192

# exit codes of the client
SUCCEEDED_EXIT_CODE = 0
FAILED_EXIT_CODE = 1
USAGE_EXIT_CODE = 64


class ConnectionClosed(Exception):
    """The server closed the connection."""


def get_accept_key(key):
    """Get the Sec-WebSocket-Accept value that a server answers to a Sec-WebSocket-Key."""
    digest = hashlib.sha1((key + WEBSOCKET_GUID).encode()).digest()
    return base64.b64encode(digest).decode()


def encode_websocket_frame(payload, opcode=OPCODE_BINARY, mask=None):
    """Get the bytes of a final WebSocket frame, masked with the 4 mask bytes when they are given."""
    header = bytearray([FINAL_BIT | opcode])
    mask_bit = MASK_BIT if mask is not None else 0
    if len(payload) <= SHORT_PAYLOAD_LIMIT:
        header.append(mask_bit | len(payload))
    elif len(payload) <= EXTENDED_16_LIMIT:
        header.append(mask_bit | EXTENDED_16_MARKER)
        header += struct.pack('>H', len(payload))
    else:
        header.append(mask_bit | EXTENDED_64_MARKER)
        header += struct.pack('>Q', len(payload))
    if mask is None:
        return bytes(header) + bytes(payload)
    masked = bytes(byte ^ mask[index % 4] for index, byte in enumerate(payload))
    return bytes(header) + bytes(mask) + masked


def decode_websocket_frame(data):
    """Get (final, opcode, payload, size) of the first frame in data, None while the frame is incomplete."""
    if len(data) < 2:
        return None
    final = bool(data[0] & FINAL_BIT)
    opcode = data[0] & 0x0F
    masked = bool(data[1] & MASK_BIT)
    length = data[1] & 0x7F
    offset = 2
    if length == EXTENDED_16_MARKER:
        if len(data) < offset + 2:
            return None
        (length,) = struct.unpack('>H', data[offset:offset + 2])
        offset += 2
    elif length == EXTENDED_64_MARKER:
        if len(data) < offset + 8:
            return None
        (length,) = struct.unpack('>Q', data[offset:offset + 8])
        offset += 8
    mask = None
    if masked:
        if len(data) < offset + 4:
            return None
        mask = data[offset:offset + 4]
        offset += 4
    if len(data) < offset + length:
        return None
    payload = bytes(data[offset:offset + length])
    if mask is not None:
        payload = bytes(byte ^ mask[index % 4] for index, byte in enumerate(payload))
    return final, opcode, payload, offset + length


def get_zws_frame(flag, body):
    """Get the payload of a ZWS 2.0 frame: the flag byte and the body."""
    return bytes([flag]) + bytes(body)


def get_subscription_frame(prefix):
    """Get the payload of a subscription for a prefix: the last-frame flag, the byte 01 and the prefix."""
    return get_zws_frame(ZWS_LAST_FLAG, bytes([SUBSCRIBE_BYTE]) + prefix)


def get_ready_command(socket_type):
    """Get the body of the READY command of the NULL mechanism with the socket type in its metadata."""
    name = b'Socket-Type'
    value = socket_type.encode()
    return bytes([len(b'READY')]) + b'READY' + bytes([len(name)]) + name + struct.pack('>I', len(value)) + value


def get_command_text(body):
    """Get the name of a command and its metadata as text, such as READY Socket-Type=XPUB."""
    if not body:
        return 'empty command'
    name_size = body[0]
    name = body[1:1 + name_size].decode(errors='replace')
    offset = 1 + name_size
    properties = []
    while offset < len(body):
        property_name_size = body[offset]
        property_name = body[offset + 1:offset + 1 + property_name_size].decode(errors='replace')
        offset += 1 + property_name_size
        if offset + 4 > len(body):
            break
        (value_size,) = struct.unpack('>I', body[offset:offset + 4])
        value = body[offset + 4:offset + 4 + value_size].decode(errors='replace')
        offset += 4 + value_size
        properties.append(f'{property_name}={value}')
    return ' '.join([name] + properties)


def parse_endpoint(endpoint):
    """Get (host, port, path) of ws://HOST:PORT/PATH, None for another form."""
    prefix = 'ws://'
    if not endpoint.startswith(prefix):
        return None
    address = endpoint[len(prefix):]
    slash = address.find('/')
    path = address[slash:] if slash >= 0 else '/'
    host_and_port = address[:slash] if slash >= 0 else address
    host, separator, port = host_and_port.rpartition(':')
    if not separator or not host or not port.isdigit() or not 1 <= int(port) <= 65535:
        return None
    return host.strip('[]'), int(port), path


class ZwsConnection:
    """A WebSocket connection of a client: the upgrade, masked frames out, ZWS frames in."""

    def __init__(self, host, port, path, seconds):
        self.host = host
        self.port = port
        self.path = path
        self.deadline = time.monotonic() + seconds
        self.connection = socket.create_connection((host, port), timeout=seconds)
        self.buffer = bytearray()

    def close(self):
        """Close the TCP connection."""
        self.connection.close()

    def read_more(self):
        """Read the next bytes into the buffer until the deadline, ConnectionClosed when the server closed."""
        remaining = self.deadline - time.monotonic()
        if remaining <= 0:
            raise TimeoutError('the deadline passed')
        self.connection.settimeout(remaining)
        try:
            data = self.connection.recv(READ_SIZE)
        except socket.timeout as error:
            raise TimeoutError('the deadline passed') from error
        except ConnectionResetError as error:
            raise ConnectionClosed('reset') from error
        if not data:
            raise ConnectionClosed('closed')
        self.buffer += data

    def upgrade(self, protocol):
        """Send the upgrade request and get the head lines of the response, raise ConnectionClosed when refused."""
        key = base64.b64encode(os.urandom(16)).decode()
        request = (f'GET {self.path} HTTP/1.1\r\nHost: {self.host}:{self.port}\r\nUpgrade: websocket\r\n'
                   f'Connection: Upgrade\r\nSec-WebSocket-Key: {key}\r\nSec-WebSocket-Protocol: {protocol}\r\n'
                   'Sec-WebSocket-Version: 13\r\n\r\n')
        self.send_plain(request.encode())
        while b'\r\n\r\n' not in self.buffer:
            if len(self.buffer) > MAXIMUM_HEAD_SIZE:
                raise ConnectionClosed('the response head is too long')
            self.read_more()
        head, _, rest = bytes(self.buffer).partition(b'\r\n\r\n')
        self.buffer = bytearray(rest)
        lines = head.decode(errors='replace').split('\r\n')
        accept = [line.split(':', 1)[1].strip() for line in lines if line.lower().startswith('sec-websocket-accept:')]
        if accept and accept[0] != get_accept_key(key):
            raise ConnectionClosed('the accept key of the server is wrong')
        return lines

    def send_plain(self, data):
        """Send bytes without a WebSocket frame, ConnectionClosed when the server closed."""
        try:
            self.connection.sendall(data)
        except (BrokenPipeError, ConnectionResetError) as error:
            raise ConnectionClosed('the send failed') from error

    def send_frame(self, flag, body):
        """Send one ZWS frame in one masked binary WebSocket message."""
        self.send_plain(encode_websocket_frame(get_zws_frame(flag, body), OPCODE_BINARY, os.urandom(4)))

    def send_payload(self, payload):
        """Send a ZWS payload that holds its flag byte already."""
        self.send_plain(encode_websocket_frame(payload, OPCODE_BINARY, os.urandom(4)))

    def receive_frame(self):
        """Get the next ZWS frame as (flag, body), answering a ping on the way."""
        while True:
            decoded = decode_websocket_frame(self.buffer)
            if decoded is None:
                self.read_more()
                continue
            _, opcode, payload, size = decoded
            del self.buffer[:size]
            if opcode == OPCODE_PING:
                self.send_plain(encode_websocket_frame(payload, OPCODE_PONG, os.urandom(4)))
                continue
            if opcode == OPCODE_CLOSE:
                raise ConnectionClosed('close frame')
            if opcode not in (OPCODE_BINARY, OPCODE_CONTINUATION) or not payload:
                continue
            return payload[0], payload[1:]

    def receive_message(self):
        """Get the frames of the next message, ending with a frame without the more flag; commands are skipped."""
        frames = []
        while True:
            flag, body = self.receive_frame()
            if flag & ZWS_COMMAND_FLAG:
                print(f'command {get_command_text(body)}', flush=True)
                continue
            frames.append(body)
            if not flag & ZWS_MORE_FLAG:
                return frames


def open_connection(arguments, socket_type):
    """Connect, upgrade and run the start of the subprotocol; get the connection, None when the server refused."""
    host, port, path = parse_endpoint(arguments.endpoint)
    try:
        connection = ZwsConnection(host, port, path, arguments.seconds)
    except OSError as error:
        print(f'can not connect to {host}:{port}: {error}', flush=True)
        return None
    try:
        lines = connection.upgrade(arguments.protocol)
    except (ConnectionClosed, TimeoutError) as error:
        print(f'the server refused the upgrade: {error}', flush=True)
        connection.close()
        return None
    print(lines[0], flush=True)
    for line in lines[1:]:
        if line.lower().startswith('sec-websocket-protocol:'):
            print('Sec-WebSocket-Protocol: ' + line.split(':', 1)[1].strip(), flush=True)
    if not lines[0].startswith('HTTP/1.1 101'):
        connection.close()
        return None
    if arguments.protocol == NULL_PROTOCOL:
        connection.send_frame(ZWS_COMMAND_FLAG, get_ready_command(socket_type))
    else:
        connection.send_frame(ZWS_LAST_FLAG, b'')
    return connection


def run_request(arguments):
    """Send the text as a REQ and print the frames up to the reply, get the exit code."""
    connection = open_connection(arguments, 'REQ')
    if connection is None:
        return FAILED_EXIT_CODE
    connection.send_frame(ZWS_MORE_FLAG, b'')
    connection.send_frame(ZWS_LAST_FLAG, arguments.text.encode())
    frames = []
    try:
        while True:
            flag, body = connection.receive_frame()
            if flag & ZWS_COMMAND_FLAG:
                print(f'command {get_command_text(body)}', flush=True)
                continue
            frames.append((flag, body.decode(errors='replace')))
            if not flag & ZWS_MORE_FLAG and any(text for _, text in frames):
                break
    except (ConnectionClosed, TimeoutError) as error:
        print(f'frames {frames}', flush=True)
        print(f'no reply: {error}', flush=True)
        connection.close()
        return FAILED_EXIT_CODE
    connection.close()
    print(f'frames {frames}', flush=True)
    return SUCCEEDED_EXIT_CODE


def get_sample_text(topic, envelope_bytes):
    """Get (sequence, text) of a fleetscope SAMPLE publication, None for another message or a body it does not read."""
    limits = msgpack_reference.Limits(maximum_size=MAXIMUM_MESSAGE_SIZE)
    try:
        envelope = msgpack_reference.decode(envelope_bytes, limits)
        if not isinstance(envelope, list) or len(envelope) < ENVELOPE_FIELD_COUNT \
                or envelope[1] != SAMPLE_MESSAGE_TYPE or not isinstance(envelope[4], bytes):
            return None
        sample = msgpack_reference.decode(envelope[4], limits)
    except msgpack_reference.DecodeError:
        return None
    if not isinstance(sample, list) or len(sample) < SAMPLE_FIELD_COUNT \
            or not isinstance(sample[1], msgpack_reference.Timestamp):
        return None
    milliseconds = sample[1].seconds * 1000 + sample[1].nanoseconds // 1000000
    return envelope[2], f'sample {topic} kind {sample[0]} time {milliseconds} value {sample[2]} flags {sample[3]}'


def run_subscription(arguments):
    """Subscribe to the prefix and print every message, get the exit code."""
    connection = open_connection(arguments, 'SUB')
    if connection is None:
        return FAILED_EXIT_CODE
    message_count = 0
    sample_count = 0
    skipped_count = 0
    gap_count = 0
    sequences = {}
    reason = 'the count was reached'
    try:
        connection.send_payload(get_subscription_frame(arguments.subscribe.encode()))
        print(f'subscribed to "{arguments.subscribe}"', flush=True)
        while arguments.count == 0 or message_count < arguments.count:
            frames = connection.receive_message()
            message_count += 1
            if not arguments.fleet:
                print('message ' + ' '.join(repr(frame.decode(errors='replace')) for frame in frames), flush=True)
                continue
            decoded = get_sample_text(frames[0].decode(errors='replace'), frames[-1]) if len(frames) == 2 else None
            if decoded is None:
                skipped_count += 1
                continue
            sequence, text = decoded
            sample_count += 1
            topic = frames[0]
            if topic in sequences and sequence > sequences[topic] + 1:
                gap_count += sequence - sequences[topic] - 1
            sequences[topic] = max(sequence, sequences.get(topic, 0))
            print(text, flush=True)
    except TimeoutError:
        reason = 'the time was up'
    except ConnectionClosed as error:
        reason = f'the server closed the connection ({error})'
    connection.close()
    print(f'received {message_count} messages, samples {sample_count}, topics {len(sequences)}, gaps {gap_count}, '
          f'skipped {skipped_count}: {reason}', flush=True)
    if message_count == 0 or (arguments.count != 0 and message_count < arguments.count):
        return FAILED_EXIT_CODE
    return SUCCEEDED_EXIT_CODE


def run_plain_get(arguments):
    """Send a GET without the upgrade headers and report what the server does, get the exit code."""
    host, port, path = parse_endpoint(arguments.endpoint)
    try:
        connection = ZwsConnection(host, port, path, arguments.seconds)
    except OSError as error:
        print(f'can not connect to {host}:{port}: {error}', flush=True)
        return FAILED_EXIT_CODE
    connection.send_plain(f'GET {path} HTTP/1.1\r\nHost: {host}:{port}\r\n\r\n'.encode())
    try:
        while True:
            connection.read_more()
    except ConnectionClosed:
        print(f'the server closed the connection after {len(connection.buffer)} bytes', flush=True)
        connection.close()
        return SUCCEEDED_EXIT_CODE
    except TimeoutError:
        print('the server kept the connection open', flush=True)
        connection.close()
        return FAILED_EXIT_CODE


def serve_one_request(server, protocol):
    """Answer one upgrade and one REQ envelope like a libzmq REP with bare ZWS2.0, for the self-test."""
    connection, _ = server.accept()
    connection.settimeout(5.0)
    data = bytearray()
    while b'\r\n\r\n' not in data:
        data += connection.recv(READ_SIZE)
    head, _, rest = bytes(data).partition(b'\r\n\r\n')
    lines = head.decode().split('\r\n')
    key = [line.split(':', 1)[1].strip() for line in lines if line.lower().startswith('sec-websocket-key:')][0]
    offered = [line.split(':', 1)[1].strip() for line in lines if line.lower().startswith('sec-websocket-protocol:')]
    if protocol not in offered[0].split(','):
        connection.close()
        return
    connection.sendall((f'HTTP/1.1 101 Switching Protocols\r\nUpgrade: websocket\r\nConnection: Upgrade\r\n'
                        f'Sec-WebSocket-Accept: {get_accept_key(key)}\r\nSec-WebSocket-Protocol: {protocol}\r\n\r\n')
                       .encode())
    connection.sendall(encode_websocket_frame(get_zws_frame(ZWS_LAST_FLAG, b'')))
    buffer = bytearray(rest)
    bodies = []
    while len(bodies) < 3:
        decoded = decode_websocket_frame(buffer)
        if decoded is None:
            buffer += connection.recv(READ_SIZE)
            continue
        del buffer[:decoded[3]]
        bodies.append(decoded[2][1:])
    connection.sendall(encode_websocket_frame(get_zws_frame(ZWS_MORE_FLAG, b'')))
    connection.sendall(encode_websocket_frame(get_zws_frame(ZWS_LAST_FLAG, b'pong to ' + bodies[2])))
    connection.close()


def self_test():
    """Check the frames, the keys, the commands and a request against a server of the standard library."""
    failures = []

    def check(name, correct):
        print(f'{"PASS" if correct else "FAIL"} {name}', flush=True)
        if not correct:
            failures.append(name)

    # the accept key of the example of RFC 6455 section 1.3
    check('the accept key of RFC 6455', get_accept_key('dGhlIHNhbXBsZSBub25jZQ==') == 's3pPLMBiTxaQ9kYGzzhZRbK+xOo=')

    # frames of every length form round trip, masked or not
    for size in (0, 5, SHORT_PAYLOAD_LIMIT, SHORT_PAYLOAD_LIMIT + 1, EXTENDED_16_LIMIT, EXTENDED_16_LIMIT + 1):
        payload = bytes(index % 251 for index in range(size))
        for mask in (None, b'\x01\x02\x03\x04'):
            encoded = encode_websocket_frame(payload, OPCODE_BINARY, mask)
            complete = decode_websocket_frame(encoded) == (True, OPCODE_BINARY, payload, len(encoded))
            waits = size == 0 or decode_websocket_frame(encoded[:-1]) is None
            check(f'a frame of {size} bytes, mask {mask is not None}', complete and waits)

    # the bytes of a subscription and of the NULL READY command
    check('the subscription of "abc" is 00 01 61 62 63', get_subscription_frame(b'abc') == bytes.fromhex('0001616263'))
    check('an unmasked subscription frame', encode_websocket_frame(get_subscription_frame(b'abc'))
          == bytes.fromhex('82050001616263'))
    ready = get_ready_command('XPUB')
    check('the READY command names its socket type', get_command_text(ready) == 'READY Socket-Type=XPUB')

    # endpoints
    check('an endpoint with a path', parse_endpoint('ws://127.0.0.1:5549/netcom') == ('127.0.0.1', 5549, '/netcom'))
    check('an endpoint without a path asks for /', parse_endpoint('ws://127.0.0.1:5549') == ('127.0.0.1', 5549, '/'))
    check('another scheme is refused', parse_endpoint('wss://127.0.0.1:5551/netcom') is None)
    check('a port of 0 is refused', parse_endpoint('ws://127.0.0.1:0/netcom') is None)

    # a sample publication of the fleet decodes to its line
    body = msgpack_reference.encode([1, msgpack_reference.Timestamp(1700000000, 123000000), 2150, 0])
    envelope = msgpack_reference.encode([1, SAMPLE_MESSAGE_TYPE, 7, 1700000000123, body])
    check('a SAMPLE publication decodes',
          get_sample_text('site1.dev0001.temp', envelope)
          == (7, 'sample site1.dev0001.temp kind 1 time 1700000000123 value 2150 flags 0'))
    check('another message type is skipped',
          get_sample_text('t', msgpack_reference.encode([1, 0x0302, 1, 0, b''])) is None)

    # a request against a server of the standard library that speaks bare ZWS2.0
    server = socket.socket(socket.AF_INET, socket.SOCK_STREAM)
    server.bind(('127.0.0.1', 0))
    server.listen(1)
    thread = threading.Thread(target=serve_one_request, args=(server, BARE_PROTOCOL), daemon=True)
    thread.start()
    arguments = parse_arguments([f'ws://127.0.0.1:{server.getsockname()[1]}/netcom', 'ping', '--seconds', '5'])
    check('a request got its reply over bare ZWS2.0', run_request(arguments) == SUCCEEDED_EXIT_CODE)
    thread.join(5.0)
    server.close()

    # a wrong command line is refused
    check('a wss endpoint is refused', parse_arguments(['wss://127.0.0.1:5551/netcom']) is None)
    check('a negative count is refused', parse_arguments(['ws://127.0.0.1:5549', '--subscribe', '', '--count', '-1'])
          is None)
    print(f'self-test: {"failed " + str(len(failures)) if failures else "passed"}', flush=True)
    return FAILED_EXIT_CODE if failures else SUCCEEDED_EXIT_CODE


def parse_arguments(given_arguments):
    """Parse the command line and get the arguments, None for a wrong command line."""
    parser = argparse.ArgumentParser(prog='tools/zws_client.py', description=__doc__,
                                     formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument('endpoint', nargs='?', metavar='ENDPOINT', help='ws://HOST:PORT/PATH of the libzmq socket')
    parser.add_argument('text', nargs='?', default='ping', metavar='TEXT', help='request text (default ping)')
    parser.add_argument('--protocol', default=BARE_PROTOCOL, metavar='NAME',
                        help=f'subprotocol of the upgrade: {BARE_PROTOCOL} (default) or {NULL_PROTOCOL}; '
                             'any other name shows the refusal of the server')
    parser.add_argument('--subscribe', metavar='PREFIX', help='play a SUB with this prefix instead of a REQ')
    parser.add_argument('--fleet', action='store_true', help='decode the messages as fleetscope publications')
    parser.add_argument('--count', type=int, default=0, metavar='N',
                        help='stop after N messages, 0 for no count (default 0)')
    parser.add_argument('--plain-get', action='store_true', help='send a GET without the upgrade headers')
    parser.add_argument('--seconds', type=float, default=10.0, metavar='N',
                        help='longest run of the client (default 10)')
    parser.add_argument('--self-test', action='store_true', help='run the built-in checks and exit')
    try:
        arguments = parser.parse_args(given_arguments)
    except SystemExit as exit_request:
        if exit_request.code == 0:
            raise
        return None
    if arguments.self_test:
        return arguments
    if arguments.endpoint is None or parse_endpoint(arguments.endpoint) is None:
        print('ENDPOINT must be ws://HOST:PORT/PATH with a port from 1 to 65535', file=sys.stderr)
        return None
    if arguments.count < 0 or arguments.seconds <= 0:
        print('--count takes 0 or more and --seconds more than 0', file=sys.stderr)
        return None
    return arguments


def main():
    """Run the mode of the command line, return the exit code."""
    arguments = parse_arguments(sys.argv[1:])
    if arguments is None:
        return USAGE_EXIT_CODE
    if arguments.self_test:
        return self_test()
    if arguments.plain_get:
        return run_plain_get(arguments)
    if arguments.subscribe is not None:
        return run_subscription(arguments)
    return run_request(arguments)


if __name__ == '__main__':
    sys.exit(main())
