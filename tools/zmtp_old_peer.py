"""Greet a libzmq subscriber as a ZMTP 3.1, 3.0 or 2.0 publisher and print how it sends its subscription.

    python3 tools/zmtp_old_peer.py [--version 3.1|3.0|2.0] [--listen HOST:PORT] [--timeout SECONDS]
    python3 tools/zmtp_old_peer.py --self-test

The peer listens on --listen (port 0 picks a free port) and prints "Started OldPeer on tcp://HOST:PORT" like the
programs do, so a script can read the endpoint. It accepts one connection, for example of netcom_cli listen sub
ENDPOINT abc, sends the greeting of its version and reads what the subscriber sends, until the first frame after the
handshake: the subscription. Every received part is printed as one line with its bytes in hexadecimal:

    greeting HEX      the greeting of the subscriber, all 64 bytes, or the 12 bytes that libzmq sends to a 2.0 peer
    command HEX       a command frame of the handshake, READY
    frame FLAGS BODY  the first frame after the handshake: its flag byte and its body

A libzmq 4.3.5 SUB talks the lower version of both greetings (RFC 37, RFC 23, RFC 15). Towards 3.1 it sends a
SUBSCRIBE command (flags 04, body 09 SUBSCRIBE abc); towards 3.0 a message whose first byte is 1 (flags 00, body
01 abc); towards 2.0 its signature, its revision 3 and the socket type of a SUB (2) instead of a 64-byte greeting, an
empty identity frame and then the same message. The peer is a NULL mechanism PUB and sends nothing after its own
handshake. It uses the standard library only and runs on Linux and Windows. The exit code is 1 when the subscriber
closes or stays silent before its subscription, 64 for a wrong command line.
"""

import argparse
import socket
import sys

# the versions that the peer can greet with
VERSIONS = ('3.1', '3.0', '2.0')

# the signature of every greeting since ZMTP 2.0: FF, eight bytes of a length field, 7F
SIGNATURE = bytes([0xFF, 0, 0, 0, 0, 0, 0, 0, 0x01, 0x7F])

# the greeting of ZMTP 3.x, RFC 23
GREETING_SIZE = 64
MECHANISM_SIZE = 20

# the greeting that libzmq sends to a ZMTP 2.0 peer: the signature, its major version, its socket type
SHORT_GREETING_SIZE = 12

# the socket type of a PUB in a ZMTP 2.0 greeting, RFC 15
PUB_SOCKET_TYPE = 1

# the flag bits of a frame
MORE_FLAG = 0x01
LONG_FLAG = 0x02
COMMAND_FLAG = 0x04


def get_greeting(version):
    """Return the greeting of the version: 64 bytes for 3.x, the signature, revision 1 and the type for 2.0."""
    if version == '2.0':
        return SIGNATURE + bytes([0x01, PUB_SOCKET_TYPE])
    major, minor = (int(part) for part in version.split('.'))
    mechanism = b'NULL'.ljust(MECHANISM_SIZE, b'\x00')
    greeting = SIGNATURE + bytes([major, minor]) + mechanism + bytes([0])
    return greeting.ljust(GREETING_SIZE, b'\x00')


def get_frame(flags, body):
    """Return a frame: the flag byte, the size in one byte or in eight bytes with LONG, the body."""
    if len(body) > 255:
        return bytes([flags | LONG_FLAG]) + len(body).to_bytes(8, 'big') + body
    return bytes([flags, len(body)]) + body


def get_ready_command(socket_type):
    """Return the READY command of the NULL mechanism with the Socket-Type property, RFC 23."""
    name = b'READY'
    property_name = b'Socket-Type'
    value = socket_type.encode('ascii')
    body = (bytes([len(name)]) + name + bytes([len(property_name)]) + property_name + len(value).to_bytes(4, 'big')
            + value)
    return get_frame(COMMAND_FLAG, body)


def get_identity_frame():
    """Return the empty identity frame that a ZMTP 2.0 peer sends after its greeting."""
    return get_frame(0, b'')


def read_exactly(connection, size):
    """Read the size of bytes, return None when the connection ends first."""
    data = b''
    while len(data) < size:
        chunk = connection.recv(size - len(data))
        if not chunk:
            return None
        data += chunk
    return data


def read_frame(connection):
    """Read one frame, return (flags, body) or None when the connection ends first."""
    header = read_exactly(connection, 2)
    if header is None:
        return None
    flags = header[0]
    if flags & LONG_FLAG:
        rest = read_exactly(connection, 7)
        if rest is None:
            return None
        size = int.from_bytes(header[1:] + rest, 'big')
    else:
        size = header[1]
    body = read_exactly(connection, size)
    if body is None:
        return None
    return flags, body


def get_hex_text(data):
    """Return the bytes as lower case hexadecimal pairs separated by spaces."""
    return ' '.join('%02x' % byte for byte in data)


def run_peer(connection, version, output):
    """Greet the subscriber, read its greeting, its handshake and its first frame, return True when it arrived."""
    connection.sendall(get_greeting(version))

    # a 2.0 peer reads the short greeting of libzmq, then the empty identity frame
    if version == '2.0':
        greeting = read_exactly(connection, SHORT_GREETING_SIZE)
        if greeting is None:
            return False
        output('greeting %s' % get_hex_text(greeting))
        connection.sendall(get_identity_frame())
        identity = read_frame(connection)
        if identity is None:
            return False
        output('identity flags %02x size %d' % (identity[0], len(identity[1])))
    else:
        greeting = read_exactly(connection, GREETING_SIZE)
        if greeting is None:
            return False
        output('greeting %s' % get_hex_text(greeting))
        connection.sendall(get_ready_command('PUB'))
        ready = read_frame(connection)
        if ready is None:
            return False
        output('command %s' % get_hex_text(ready[1]))

    # the first frame after the handshake is the subscription
    frame = read_frame(connection)
    if frame is None:
        return False
    output('frame %02x %s' % (frame[0], get_hex_text(frame[1])))
    return True


def parse_listen(text):
    """Return (host, port) of HOST:PORT."""
    host, _, port = text.rpartition(':')
    if not host or not port.isdigit():
        raise argparse.ArgumentTypeError('expected HOST:PORT, got %s' % text)
    return host, int(port)


def self_test():
    """Check the greetings, the frames and the READY command against the bytes of the RFCs, print the result."""
    failures = []

    def check(name, actual, expected):
        if actual != expected:
            failures.append('%s: %r instead of %r' % (name, actual, expected))

    # the greetings
    check('3.1 greeting size', len(get_greeting('3.1')), GREETING_SIZE)
    check('3.1 version bytes', get_greeting('3.1')[10:12], bytes([3, 1]))
    check('3.0 version bytes', get_greeting('3.0')[10:12], bytes([3, 0]))
    check('3.x mechanism', get_greeting('3.0')[12:16], b'NULL')
    check('2.0 greeting', get_hex_text(get_greeting('2.0')), 'ff 00 00 00 00 00 00 00 01 7f 01 01')

    # the frames
    check('short frame', get_frame(0, b'\x01abc'), bytes([0, 4, 1]) + b'abc')
    check('long frame header', get_frame(MORE_FLAG, b'x' * 300)[:9], bytes([3, 0, 0, 0, 0, 0, 0, 1, 0x2C]))
    check('identity frame', get_identity_frame(), bytes([0, 0]))
    ready = get_ready_command('PUB')
    check('ready flags', ready[0], COMMAND_FLAG)
    check('ready body', ready[2:], b'\x05READY\x0bSocket-Type\x00\x00\x00\x03PUB')

    # a frame read back from a pair of connected sockets, a short and a long one
    left, right = socket.socketpair()
    try:
        left.sendall(get_frame(COMMAND_FLAG, b'\x09SUBSCRIBEabc') + get_frame(0, b'y' * 300))
        check('read short frame', read_frame(right), (COMMAND_FLAG, b'\x09SUBSCRIBEabc'))
        check('read long frame', read_frame(right), (LONG_FLAG, b'y' * 300))
        left.close()
        check('read after close', read_frame(right), None)
    finally:
        right.close()

    for failure in failures:
        print('FAIL %s' % failure)
    print('zmtp_old_peer self-test: %d failed' % len(failures))
    return 1 if failures else 0


def main():
    """Parse the command line, run the self-test or one peer, return the exit code."""
    parser = argparse.ArgumentParser(description='Greet a libzmq subscriber as a ZMTP 3.1, 3.0 or 2.0 publisher.')
    parser.add_argument('--version', choices=VERSIONS, default='3.1', help='ZMTP version of the greeting')
    parser.add_argument('--listen', type=parse_listen, default=('127.0.0.1', 0),
                        help='HOST:PORT to listen on, port 0 picks a free one (default 127.0.0.1:0)')
    parser.add_argument('--timeout', type=float, default=10.0, help='seconds to wait for each step (default 10)')
    parser.add_argument('--self-test', action='store_true', help='run the built-in checks and exit')
    try:
        arguments = parser.parse_args()
    except SystemExit as exit_request:
        return 0 if exit_request.code == 0 else 64
    if arguments.self_test:
        return self_test()

    # one connection, one subscription
    listener = socket.socket(socket.AF_INET, socket.SOCK_STREAM)
    try:
        listener.bind(arguments.listen)
        listener.listen(1)
        listener.settimeout(arguments.timeout)
        host, port = listener.getsockname()
        print('Started OldPeer on tcp://%s:%d' % (host, port), flush=True)
        connection, _ = listener.accept()
    except OSError as error:
        print('zmtp_old_peer: %s' % error, file=sys.stderr)
        listener.close()
        return 1
    listener.close()
    connection.settimeout(arguments.timeout)
    try:
        received = run_peer(connection, arguments.version, lambda line: print(line, flush=True))
    except OSError as error:
        print('zmtp_old_peer: %s' % error, file=sys.stderr)
        received = False
    finally:
        connection.close()
    if not received:
        print('zmtp_old_peer: the subscriber closed before its subscription', file=sys.stderr)
        return 1
    return 0


if __name__ == '__main__':
    sys.exit(main())
