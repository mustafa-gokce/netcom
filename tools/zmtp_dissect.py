"""Dissect ZMTP 2.0, 3.0 and 3.1 traffic from the byte log of tools/hostile_relay.py.

    python3 tools/zmtp_dissect.py [LOG] [--connection N] [--direction c2s|s2c] [--hex] [--payload-limit N]
    python3 tools/zmtp_dissect.py [LOG] --websocket [--connection N] [--direction c2s|s2c] [--payload-limit N]
    python3 tools/zmtp_dissect.py --self-test

LOG is the file written by hostile_relay.py --bytes, - or an omitted argument reads standard input. Every line of the
log holds one chunk that the relay forwarded:

    SECONDS CONNECTION DIRECTION HEX

SECONDS is the time since the relay started, CONNECTION the number of the client connection (from 1), DIRECTION c2s for
bytes from the client to the server or s2c for the way back, HEX the bytes as lower case hexadecimal. Lines that start
with # are comments. The dissector keeps one stream per connection and direction, so chunks may split a frame anywhere.

The wire format is RFC 23 (ZMTP 3.0) and RFC 37 (ZMTP 3.1, which adds PING, PONG, SUBSCRIBE, CANCEL, JOIN and LEAVE):

    greeting, 64 bytes:  FF | 8 padding bytes | 7F | MAJOR | MINOR | MECHANISM 20 bytes | AS-SERVER | 31 filler bytes
    frame:               FLAGS | SIZE (1 byte, or 8 bytes big-endian when LONG) | BODY
    FLAGS bits:          0x01 MORE, 0x02 LONG, 0x04 COMMAND
    command body:        NAME-SIZE | NAME | DATA
    metadata property:   NAME-SIZE | NAME | VALUE-SIZE (4 bytes big-endian) | VALUE

A ZMTP 2.0 peer (RFC 15) sends a shorter greeting and no commands, its identity is the first frame:

    greeting, 12 bytes:  FF | 8 padding bytes | 7F | REVISION 01 | SOCKET-TYPE
    FLAGS bits:          0x01 MORE, 0x02 LONG

libzmq 4.3.5 answers it with 12 bytes too, but with its own major version 3 in the place of the revision. Both peers
talk the lower version of their two greetings, so towards a ZMTP 3.0 or 2.0 peer a subscription is a message that
starts with 1 (subscribe) or 0 (cancel). The commands of the mechanisms NULL (RFC 23), PLAIN (RFC 24) and CURVE (RFC 25
and RFC 26) are split into fields, the encrypted CURVE boxes are shown only by their length. After a CURVE handshake
every frame is a MESSAGE that hides its flags (MORE, COMMAND) and its payload in the box, PING and PONG included. When
the metadata of both peers names socket types that cannot talk to each other, a MISMATCH line says so, libzmq ends that
handshake. The exit code is 1 when the log has a malformed line, or a stream shown (--connection, --direction) has a
malformed greeting, frame or command, a version that is neither ZMTP 2.0 nor 3.x or an end inside a greeting or a frame.

With --websocket every connection is a ws:// connection (RFC 6455 and ZWS 2.0, RFC 45): an HTTP upgrade request and
its response instead of the greetings, then WebSocket frames, masked from the client. ZWS 2.0 puts one ZeroMQ frame
into one binary WebSocket message whose first byte is the flag byte (0x01 MORE, 0x02 COMMAND); the frame or command
behind it is shown as above. The subprotocol of the response names the mechanism: ZWS2.0/NULL runs the NULL handshake
(READY), bare ZWS2.0 runs none and starts with one routing-id frame each way. libzmq 4.3.5 has no SUBSCRIBE command on
ws, so a subscription is a message that starts with 1 (as on ZMTP 3.0), and its heartbeats are WebSocket PING and PONG.
"""

import argparse
import sys

# the signature bytes of a greeting
SIGNATURE_FIRST_BYTE = 0xFF
SIGNATURE_LAST_BYTE = 0x7F

# sizes and offsets of the greeting fields
GREETING_SIZE = 64
SIGNATURE_SIZE = 10
MAJOR_OFFSET = 10
MINOR_OFFSET = 11
MECHANISM_OFFSET = 12
AS_SERVER_OFFSET = 32

# the greeting of ZMTP 2.0, RFC 15: the revision byte 1 in the place of the major version, then the socket type
OLD_GREETING_SIZE = 12
OLD_REVISION = 1
SOCKET_TYPE_OFFSET = 11
OLD_VERSION = (2, 0)

# the first version with the greeting of 64 bytes and the first one with heartbeats and subscription commands
FIRST_MAJOR_VERSION = 3
FIRST_COMMAND_VERSION = (3, 1)

# the socket types of a ZMTP 2.0 greeting by their number, libzmq also sends the last two, which RFC 15 does not list
OLD_SOCKET_TYPES = ('PAIR', 'PUB', 'SUB', 'REQ', 'REP', 'DEALER', 'ROUTER', 'PULL', 'PUSH', 'XPUB', 'XSUB')

# the characters of a mechanism name, RFC 23
MECHANISM_CHARACTERS = frozenset(b'ABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789-_.+')

# sizes of the frame header fields
FLAGS_SIZE = 1
SHORT_SIZE_SIZE = 1
LONG_SIZE_SIZE = 8

# bits of the frame flags
FLAG_MORE = 0x01
FLAG_LONG = 0x02
FLAG_COMMAND = 0x04
RESERVED_FLAGS = 0xF8

# the largest frame body the dissector waits for, a larger size field marks a corrupted stream
MAXIMUM_FRAME_SIZE = 1 << 40

# size of the VALUE-SIZE field of a metadata property
PROPERTY_VALUE_SIZE_SIZE = 4

# sizes of the CURVE commands of RFC 26 with their name, a READY, INITIATE or MESSAGE may be longer
CURVE_HELLO_SIZE = 200
CURVE_WELCOME_SIZE = 168
CURVE_INITIATE_MINIMUM_SIZE = 257
CURVE_READY_MINIMUM_SIZE = 30
CURVE_MESSAGE_MINIMUM_SIZE = 33

# sizes of the CURVE command fields of RFC 26
CURVE_VERSION_SIZE = 2
CURVE_HELLO_PADDING_SIZE = 72
CURVE_KEY_SIZE = 32
CURVE_SHORT_NONCE_SIZE = 8
CURVE_LONG_NONCE_SIZE = 16
CURVE_COOKIE_SIZE = 96

# bytes of a key or a random nonce that are printed
SHOWN_KEY_SIZE = 4

# the name of a CURVE MESSAGE with its size byte, the start of every frame after the CURVE handshake
CURVE_MESSAGE_PREFIX = b'\x07MESSAGE'

# the data of a PING of RFC 37: a TTL in tenths of a second, then a context of at most 16 bytes
PING_TTL_SIZE = 2
MAXIMUM_CONTEXT_SIZE = 16
TTL_UNITS_PER_SECOND = 10.0

# mechanisms with commands of their own
MECHANISM_PLAIN = 'PLAIN'
MECHANISM_CURVE = 'CURVE'

# the commands that carry the metadata in the clear, by mechanism
METADATA_COMMANDS = {'NULL': ('READY',), MECHANISM_PLAIN: ('INITIATE', 'READY')}

# the commands that ZMTP 3.1 added
ZMTP_3_1_COMMANDS = ('PING', 'PONG', 'SUBSCRIBE', 'CANCEL')

# the metadata property that names the socket type, property names are case-insensitive
SOCKET_TYPE_PROPERTY = 'socket-type'

# the socket types that send subscriptions
SUBSCRIBER_TYPES = ('SUB', 'XSUB')

# the peer types each socket type accepts, as libzmq 4.3.5 checks them; the last eight are draft socket types
SOCKET_TYPE_PEERS = {
    'REQ': ('REP', 'ROUTER'),
    'REP': ('REQ', 'DEALER'),
    'DEALER': ('REP', 'DEALER', 'ROUTER'),
    'ROUTER': ('REQ', 'DEALER', 'ROUTER'),
    'PUB': ('SUB', 'XSUB'),
    'SUB': ('PUB', 'XPUB'),
    'XPUB': ('SUB', 'XSUB'),
    'XSUB': ('PUB', 'XPUB'),
    'PUSH': ('PULL',),
    'PULL': ('PUSH',),
    'PAIR': ('PAIR',),
    'SERVER': ('CLIENT',),
    'CLIENT': ('SERVER',),
    'RADIO': ('DISH',),
    'DISH': ('RADIO',),
    'GATHER': ('SCATTER',),
    'SCATTER': ('GATHER',),
    'PEER': ('PEER',),
    'CHANNEL': ('CHANNEL',),
}

# directions of the byte log, their names in the output and the opposite direction
CLIENT_TO_SERVER = 'c2s'
SERVER_TO_CLIENT = 's2c'
DIRECTION_TEXT = {CLIENT_TO_SERVER: 'client>server', SERVER_TO_CLIENT: 'server>client'}
OPPOSITE_DIRECTION = {CLIENT_TO_SERVER: SERVER_TO_CLIENT, SERVER_TO_CLIENT: CLIENT_TO_SERVER}

# the end of an HTTP head, the longest head the dissector waits for, and the subprotocols of ZWS 2.0 by mechanism
HTTP_HEAD_END = b'\r\n\r\n'
MAXIMUM_HTTP_HEAD_SIZE = 8192
ZWS_MECHANISMS = {'ZWS2.0': None, 'ZWS2.0/NULL': 'NULL', 'ZWS2.0/PLAIN': MECHANISM_PLAIN,
                  'ZWS2.0/CURVE': MECHANISM_CURVE}

# the bits of the first two bytes of a WebSocket frame, its size forms and the names of its opcodes, RFC 6455
WEBSOCKET_FINAL = 0x80
WEBSOCKET_OPCODE_MASK = 0x0F
WEBSOCKET_MASKED = 0x80
WEBSOCKET_SIZE_MASK = 0x7F
WEBSOCKET_SIZE_16 = 126
WEBSOCKET_SIZE_64 = 127
WEBSOCKET_MASK_SIZE = 4
WEBSOCKET_BINARY = 0x2
WEBSOCKET_CONTINUATION = 0x0
WEBSOCKET_OPCODES = {0x0: 'CONTINUATION', 0x1: 'TEXT', 0x2: 'BINARY', 0x8: 'CLOSE', 0x9: 'PING', 0xA: 'PONG'}

# the flag bits of a ZWS 2.0 frame, the other bits are reserved; a ZWS frame has no LONG flag
ZWS_FLAG_MORE = 0x01
ZWS_FLAG_COMMAND = 0x02
ZWS_FLAGS = ZWS_FLAG_MORE | ZWS_FLAG_COMMAND

# default number of payload bytes printed for a message frame
DEFAULT_PAYLOAD_LIMIT = 48

# column of the dissected item in an output line, and bytes per line of --hex
TEXT_COLUMN = 32
HEX_BYTES_PER_LINE = 16

# the capture of a real libzmq 4.3.5 REQ and REP pair: NULL, three round trips through hostile_relay.py --profile wan
# --seed 7, the times rounded to 0.1 ms; libzmq sends its greeting in three steps, the last two after bytes of the peer
REQ_REP_CAPTURE = '''\
0.7360 1 c2s ff00000000000000017f
0.7443 1 s2c ff00000000000000017f
0.7790 1 c2s 03
0.7864 1 s2c 03
0.8253 1 s2c 014e554c4c000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000
0.8253 1 c2s 014e554c4c000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000
0.8571 1 s2c 04190552454144590b536f636b65742d5479706500000003524550
0.8686 1 c2s 04260552454144590b536f636b65742d5479706500000003524551084964656e7469747900000000
0.9021 1 c2s 0100000768656c6c6f2030
0.9381 1 s2c 0100000c6563686f3a68656c6c6f2030
0.9798 1 c2s 0100000768656c6c6f2031
1.0299 1 s2c 0100000c6563686f3a68656c6c6f2031
1.0688 1 c2s 0100000768656c6c6f2032
1.1195 1 s2c 0100000c6563686f3a68656c6c6f2032
'''

# the capture of a libzmq 4.3.5 REQ and the REP of examples/47_websocket.cpp --serve over ws:// through
# hostile_relay.py --profile clean, two round trips, the times rounded to 0.1 ms; the client masks every frame
WS_CAPTURE = (
    '0.4627 1 c2s 474554202f6e6574636f6d20485454502f312e310d0a486f73743a203132372e302e302e310d0a557067726164653a207765'
    '62736f636b65740d0a436f6e6e656374696f6e3a20557067726164650d0a5365632d576562536f636b65742d4b65793a2061'
    '5a6738354648637350524b6c4f67714b522b4f6f773d3d0d0a5365632d576562536f636b65742d50726f746f636f6c3a205a'
    '5753322e302f4e554c4c2c5a5753322e300d0a5365632d576562536f636b65742d56657273696f6e3a2031330d0a0d0a\n'
    '0.4629 1 s2c 485454502f312e312031303120537769746368696e672050726f746f636f6c730d0a557067726164653a20776562736f636b'
    '65740d0a436f6e6e656374696f6e3a20557067726164650d0a5365632d576562536f636b65742d4163636570743a20337248'
    '4776393842414d34596c317a774d72705463706e6d7276633d0d0a5365632d576562536f636b65742d50726f746f636f6c3a'
    '205a5753322e302f4e554c4c0d0a0d0a821a020552454144590b536f636b65742d5479706500000003524550\n'
    '0.4631 1 c2s 82a7bd1b58babf1e0afffc5f01b1ee743bd1d86f75eec46b3dbabd1b5be8f84a50f3d97e36ced46f21babd1b588281aeb141'
    'f2af828879e2a9e3798acc8f158d89d3\n'
    '0.4634 1 s2c 820101821000706f6e6720746f2068656c6c6f2030\n'
    '0.4639 1 c2s 8281515f007c5082881220085412486d387e4f2865\n'
    '0.4641 1 s2c 820101821000706f6e6720746f2068656c6c6f2031\n'
)

# the capture of tools/zmtp_old_peer.py --version 2.0 and netcom_cli listen sub ENDPOINT abc (libzmq 4.3.5) through
# hostile_relay.py --profile clean, the times rounded to 0.1 ms; the client learns the version of the peer before it
# sends the last byte of its greeting
OLD_PEER_CAPTURE = '''\
0.4208 1 c2s ff00000000000000017f
0.4209 1 s2c ff00000000000000017f0101
0.4210 1 c2s 03020000000401616263
0.4211 1 s2c 0000
'''


class MalformedError(ValueError):
    """The data of a command that does not have the layout of its specification."""


def get_number(data):
    """Return the unsigned big-endian number of some bytes."""
    return int.from_bytes(data, 'big')


def get_text(data, limit):
    """Return bytes as printable text in quotes, or as hex when they are not text, cut to limit bytes."""
    shown = data[:limit]
    suffix = ''
    if len(data) > limit:
        suffix = '...(%d more)' % (len(data) - limit)
    if all(0x20 <= byte < 0x7F for byte in shown):
        return '"%s"%s' % (shown.decode('ascii'), suffix)
    return '0x%s%s' % (shown.hex(), suffix)


def get_flags_text(flags):
    """Return the names of the frame flags joined by |, - for none."""
    names = []
    if flags & FLAG_MORE:
        names.append('MORE')
    if flags & FLAG_LONG:
        names.append('LONG')
    if flags & FLAG_COMMAND:
        names.append('COMMAND')
    if flags & RESERVED_FLAGS:
        names.append('RESERVED=0x%02x' % (flags & RESERVED_FLAGS))
    return '|'.join(names) if names else '-'


def parse_properties(data):
    """Return the (name, value) pairs of a metadata block, raise MalformedError when a property is cut short."""
    properties = []
    position = 0
    while position < len(data):
        # name
        name_size = data[position]
        position += 1
        if name_size == 0 or position + name_size + PROPERTY_VALUE_SIZE_SIZE > len(data):
            raise MalformedError('property %d is cut short at byte %d' % (len(properties) + 1, position))
        name = data[position:position + name_size].decode('latin-1')
        position += name_size

        # value
        value_size = get_number(data[position:position + PROPERTY_VALUE_SIZE_SIZE])
        position += PROPERTY_VALUE_SIZE_SIZE
        if position + value_size > len(data):
            raise MalformedError('the value of %s needs %d bytes, %d are left' % (name, value_size,
                                                                                  len(data) - position))
        properties.append((name, data[position:position + value_size]))
        position += value_size
    return properties


def get_properties_text(properties, limit):
    """Return metadata properties as NAME=VALUE texts."""
    if not properties:
        return '(no properties)'
    return ' '.join('%s=%s' % (name, get_text(value, limit)) for name, value in properties)


def read_short_string(data, position):
    """Return the string with a one byte size at a position and the position behind it, raise MalformedError."""
    if position >= len(data) or position + 1 + data[position] > len(data):
        raise MalformedError('a string is cut short at byte %d' % position)
    size = data[position]
    return data[position + 1:position + 1 + size], position + 1 + size


def describe_curve_command(name, data):
    """Return the fields of a CURVE command of RFC 26, its encrypted boxes by their length."""
    size = 1 + len(name) + len(data)
    if name == 'HELLO':
        if size != CURVE_HELLO_SIZE:
            raise MalformedError('a CURVE HELLO has %d bytes, this one %d' % (CURVE_HELLO_SIZE, size))
        key_offset = CURVE_VERSION_SIZE + CURVE_HELLO_PADDING_SIZE
        nonce_offset = key_offset + CURVE_KEY_SIZE
        box_offset = nonce_offset + CURVE_SHORT_NONCE_SIZE
        return 'version=%d.%d client-transient-key=%s... nonce=%d signature-box=%d bytes' % (
            data[0], data[1], data[key_offset:key_offset + SHOWN_KEY_SIZE].hex(),
            get_number(data[nonce_offset:box_offset]), len(data) - box_offset)
    if name == 'WELCOME':
        if size != CURVE_WELCOME_SIZE:
            raise MalformedError('a CURVE WELCOME has %d bytes, this one %d' % (CURVE_WELCOME_SIZE, size))
        return 'nonce=%s... box=%d bytes (server transient key and cookie)' % (
            data[:SHOWN_KEY_SIZE].hex(), len(data) - CURVE_LONG_NONCE_SIZE)
    if name == 'INITIATE':
        if size < CURVE_INITIATE_MINIMUM_SIZE:
            raise MalformedError('a CURVE INITIATE has at least %d bytes, this one %d' % (CURVE_INITIATE_MINIMUM_SIZE,
                                                                                          size))
        box_offset = CURVE_COOKIE_SIZE + CURVE_SHORT_NONCE_SIZE
        return 'cookie=%d bytes nonce=%d box=%d bytes (client key, vouch and metadata)' % (
            CURVE_COOKIE_SIZE, get_number(data[CURVE_COOKIE_SIZE:box_offset]), len(data) - box_offset)
    if name in ('READY', 'MESSAGE'):
        minimum = CURVE_READY_MINIMUM_SIZE if name == 'READY' else CURVE_MESSAGE_MINIMUM_SIZE
        if size < minimum:
            raise MalformedError('a CURVE %s has at least %d bytes, this one %d' % (name, minimum, size))
        return 'nonce=%d box=%d bytes (encrypted)' % (get_number(data[:CURVE_SHORT_NONCE_SIZE]),
                                                      len(data) - CURVE_SHORT_NONCE_SIZE)
    return None


def describe_plain_command(name, data, limit):
    """Return the fields of a PLAIN HELLO or WELCOME of RFC 24, user name and password travel in the clear."""
    if name == 'HELLO':
        user_name, position = read_short_string(data, 0)
        password, position = read_short_string(data, position)
        if position != len(data):
            raise MalformedError('%d bytes follow the password' % (len(data) - position))
        return 'username=%s password=%s' % (get_text(user_name, limit), get_text(password, limit))
    if name == 'WELCOME':
        if data:
            raise MalformedError('a PLAIN WELCOME has no data, this one %d bytes' % len(data))
        return '(the credentials are accepted)'
    return None


def describe_command(name, data, mechanism, limit):
    """Return the fields of a command without metadata, raise MalformedError when it breaks its layout."""
    # errors and the ZMTP 3.1 commands
    if name == 'ERROR':
        reason, position = read_short_string(data, 0)
        if position != len(data):
            raise MalformedError('%d bytes follow the reason' % (len(data) - position))
        return 'reason=%s' % get_text(reason, limit)
    if name == 'PING':
        if not PING_TTL_SIZE <= len(data) <= PING_TTL_SIZE + MAXIMUM_CONTEXT_SIZE:
            raise MalformedError('a PING has %d to %d data bytes, this one %d' % (
                PING_TTL_SIZE, PING_TTL_SIZE + MAXIMUM_CONTEXT_SIZE, len(data)))
        ttl = get_number(data[:PING_TTL_SIZE])
        return 'ttl=%d (%.1f s) context=%s' % (ttl, ttl / TTL_UNITS_PER_SECOND, get_text(data[PING_TTL_SIZE:], limit))
    if name == 'PONG':
        if len(data) > MAXIMUM_CONTEXT_SIZE:
            raise MalformedError('a PONG has at most %d data bytes, this one %d' % (MAXIMUM_CONTEXT_SIZE, len(data)))
        return 'context=%s' % get_text(data, limit)
    if name in ('SUBSCRIBE', 'CANCEL'):
        return 'subscription=%s' % get_text(data, limit)

    # the commands of the security mechanisms
    description = None
    if mechanism == MECHANISM_CURVE:
        description = describe_curve_command(name, data)
    elif mechanism == MECHANISM_PLAIN:
        description = describe_plain_command(name, data, limit)
    if description is None and data:
        description = 'data=%s' % get_text(data, limit)
    return description


class ConnectionState:
    """What both streams of one connection learn: the version of each greeting and each socket type."""

    def __init__(self):
        self.versions = {}  # (major, minor) version of the greeting by direction
        self.socket_types = {}  # socket type of the metadata by direction
        self.pair_checked = False
        self.websocket_mechanism = None  # mechanism of the subprotocol that the server chose on ws


class Stream:
    """The bytes of one direction of one connection, split into the greeting, frames and commands."""

    def __init__(self, connection, direction, state, payload_limit, show_hex, websocket=False):
        self.websocket = websocket
        self.upgraded = False
        self.connection = connection
        self.direction = direction
        self.state = state
        self.payload_limit = payload_limit
        self.show_hex = show_hex
        self.buffer = bytearray()
        self.greeted = False
        self.identified = True  # False between a ZMTP 2.0 greeting and its identity frame
        self.broken = False
        self.mechanism = None
        self.frame_number = 1  # number of the next message frame within its message
        self.timestamp = 0.0
        self.problems = 0

    def emit(self, text, output):
        """Print one line of the dissection."""
        output.append('%9.4f  #%-3d %-14s  %s' % (self.timestamp, self.connection, DIRECTION_TEXT[self.direction],
                                                  text))

    def emit_hex(self, data, output):
        """Print bytes as hex below the text column."""
        for start in range(0, len(data), HEX_BYTES_PER_LINE):
            row = data[start:start + HEX_BYTES_PER_LINE]
            output.append(' ' * TEXT_COLUMN + ' '.join('%02x' % byte for byte in row))

    def report_broken(self, text, output):
        """Print a malformed item and stop dissecting this stream: its framing is lost or not ZMTP 3."""
        self.emit('MALFORMED %s' % text, output)
        self.problems += 1
        self.broken = True

    def get_version(self):
        """Return the version this stream talks: the lower one of both greetings once the peer's is known."""
        version = self.state.versions[self.direction]
        return min(version, self.state.versions.get(OPPOSITE_DIRECTION[self.direction], version))

    def feed(self, timestamp, data, output):
        """Add the bytes of one chunk and print every item they complete."""
        self.timestamp = timestamp
        if self.broken:
            return
        self.buffer += data
        position = 0
        while position < len(self.buffer) and not self.broken:
            if self.websocket and self.upgraded:
                size = self.parse_websocket_frame(position, output)
            elif self.websocket:
                size = self.parse_http_head(position, output)
            elif self.greeted:
                size = self.parse_frame(position, output)
            else:
                size = self.parse_greeting(position, output)
            if size == 0:
                break
            position += size
        del self.buffer[:position]

    def finish(self, output):
        """Report the bytes of an incomplete item at the end of the log, return the number of problems."""
        if self.buffer and not self.broken:
            self.emit('TRUNCATED %d bytes of an incomplete %s at the end of the log' % (
                len(self.buffer), 'frame' if self.greeted or self.upgraded else
                'HTTP head' if self.websocket else 'greeting'), output)
            self.problems += 1
        return self.problems

    def parse_greeting(self, position, output):
        """Print the greeting at a position, return its size or 0 when more bytes are needed."""
        # the signature and the major version can be checked before the greeting is complete
        available = len(self.buffer) - position
        if self.buffer[position] != SIGNATURE_FIRST_BYTE:
            self.report_broken('not a ZMTP greeting, the first byte is 0x%02x instead of 0xff' % self.buffer[position],
                               output)
            return 0
        if available >= SIGNATURE_SIZE and self.buffer[position + SIGNATURE_SIZE - 1] != SIGNATURE_LAST_BYTE:
            self.report_broken('not a ZMTP greeting, the tenth byte is 0x%02x instead of 0x7f' % self.buffer[
                position + SIGNATURE_SIZE - 1], output)
            return 0
        if available <= MAJOR_OFFSET:
            return 0
        major = self.buffer[position + MAJOR_OFFSET]
        if major != OLD_REVISION and major < FIRST_MAJOR_VERSION:
            self.report_broken('the version byte %d is neither ZMTP 2.0 nor 3.x, the frames are not dissected' % major,
                               output)
            return 0
        if major == OLD_REVISION or self.state.versions.get(OPPOSITE_DIRECTION[self.direction]) == OLD_VERSION:
            return self.parse_old_greeting(position, output)
        if available < GREETING_SIZE:
            return 0
        greeting = bytes(self.buffer[position:position + GREETING_SIZE])
        self.greeted = True

        # version, mechanism and role
        minor = greeting[MINOR_OFFSET]
        self.state.versions[self.direction] = (major, minor)
        field = greeting[MECHANISM_OFFSET:AS_SERVER_OFFSET]
        mechanism = field.split(b'\x00', 1)[0]
        self.mechanism = mechanism.decode('latin-1')
        as_server = greeting[AS_SERVER_OFFSET]
        valid_name = set(mechanism) <= MECHANISM_CHARACTERS
        text = 'GREETING version=%d.%d mechanism=%s as-server=%d padding=0x%x' % (
            major, minor, self.mechanism if valid_name else '0x' + mechanism.hex(), as_server,
            get_number(greeting[1:SIGNATURE_SIZE - 1]))

        # the fields RFC 23 fixes, libzmq refuses a greeting with a damaged mechanism name
        errors = []
        if not valid_name:
            errors.append('the mechanism name has characters RFC 23 does not allow')
        if any(field[len(mechanism):]):
            errors.append('the mechanism name is not padded with zero bytes')
        if as_server > 1:
            errors.append('as-server is %d instead of 0 or 1' % as_server)
        if any(greeting[AS_SERVER_OFFSET + 1:]):
            errors.append('the filler is not zero')
        if errors:
            text += ' MALFORMED %s' % ', '.join(errors)
            self.problems += 1
        self.emit(text, output)
        if self.show_hex:
            self.emit_hex(greeting, output)
        return GREETING_SIZE

    def parse_old_greeting(self, position, output):
        """Print the 12-byte greeting of or towards a ZMTP 2.0 peer, return its size or 0 when more bytes are needed."""
        if len(self.buffer) - position < OLD_GREETING_SIZE:
            return 0
        greeting = bytes(self.buffer[position:position + OLD_GREETING_SIZE])
        self.greeted = True
        self.identified = False
        self.state.versions[self.direction] = OLD_VERSION

        # libzmq names its own major version and sends the socket type that ZMTP 2.0 wants behind it
        text = 'GREETING version=2.0'
        if greeting[MAJOR_OFFSET] != OLD_REVISION:
            text = 'GREETING version=%d towards a ZMTP 2.0 peer' % greeting[MAJOR_OFFSET]
        number = greeting[SOCKET_TYPE_OFFSET]
        known = number < len(OLD_SOCKET_TYPES)
        text += ' socket-type=%s padding=0x%x' % (OLD_SOCKET_TYPES[number] if known else number,
                                                  get_number(greeting[1:SIGNATURE_SIZE - 1]))
        if known:
            self.state.socket_types[self.direction] = OLD_SOCKET_TYPES[number]
        else:
            text += ' MALFORMED the socket type is not known'
            self.problems += 1
        self.emit(text, output)
        if self.show_hex:
            self.emit_hex(greeting, output)
        self.check_socket_types(output)
        return OLD_GREETING_SIZE

    def parse_http_head(self, position, output):
        """Print the HTTP upgrade request or response at a position, return its size or 0 when more bytes are needed."""
        end = self.buffer.find(HTTP_HEAD_END, position)
        if end < 0:
            if len(self.buffer) - position > MAXIMUM_HTTP_HEAD_SIZE:
                self.report_broken('an HTTP head of more than %d bytes' % MAXIMUM_HTTP_HEAD_SIZE, output)
            return 0
        lines = bytes(self.buffer[position:end]).decode('latin-1').split('\r\n')
        headers = {}
        for line in lines[1:]:
            name, _, value = line.partition(':')
            headers[name.strip().lower()] = value.strip()
        protocol = headers.get('sec-websocket-protocol', '')
        text = 'HTTP %s' % lines[0]
        if self.direction == CLIENT_TO_SERVER and headers.get('upgrade', '').lower() != 'websocket':
            self.emit(text + ' without "Upgrade: websocket", libzmq ends the connection', output)
            self.broken = True
            return 0
        if self.direction == SERVER_TO_CLIENT:
            self.state.websocket_mechanism = ZWS_MECHANISMS.get(protocol)
        text += ' subprotocol %s' % (protocol or 'none')
        if not set(name.strip() for name in protocol.split(',')) & set(ZWS_MECHANISMS):
            text += ', no ZWS 2.0 subprotocol, libzmq ends the connection'
        self.emit(text, output)
        if self.show_hex:
            self.emit_hex(self.buffer[position:end + len(HTTP_HEAD_END)], output)
        self.upgraded = True
        self.state.versions[self.direction] = FIRST_COMMAND_VERSION
        return end + len(HTTP_HEAD_END) - position

    def parse_websocket_frame(self, position, output):
        """Print the WebSocket frame at a position and the ZWS frame in it, return its size or 0 for more bytes."""
        available = len(self.buffer) - position
        if available < 2:
            return 0
        first = self.buffer[position]
        second = self.buffer[position + 1]
        header_size = 2 + {WEBSOCKET_SIZE_16: 2, WEBSOCKET_SIZE_64: 8}.get(second & WEBSOCKET_SIZE_MASK, 0)
        mask_size = WEBSOCKET_MASK_SIZE if second & WEBSOCKET_MASKED else 0
        if available < header_size + mask_size:
            return 0
        size = second & WEBSOCKET_SIZE_MASK
        if header_size > 2:
            size = get_number(self.buffer[position + 2:position + header_size])
        if size > MAXIMUM_FRAME_SIZE:
            self.report_broken('WebSocket frame of %d bytes, the stream is corrupted' % size, output)
            return 0
        if available < header_size + mask_size + size:
            return 0
        mask = self.buffer[position + header_size:position + header_size + mask_size]
        start = position + header_size + mask_size
        payload = bytes(self.buffer[start:start + size])
        if mask:
            payload = bytes(byte ^ mask[index % WEBSOCKET_MASK_SIZE] for index, byte in enumerate(payload))
        opcode = first & WEBSOCKET_OPCODE_MASK
        if self.mechanism is None:
            self.mechanism = self.state.websocket_mechanism
        if opcode not in (WEBSOCKET_BINARY, WEBSOCKET_CONTINUATION):
            self.emit('WEBSOCKET %s size=%d%s' % (WEBSOCKET_OPCODES.get(opcode, '0x%x' % opcode), size,
                                                  ' masked' if mask else ''), output)
        elif not payload or payload[0] & ~ZWS_FLAGS or payload[0] == ZWS_FLAGS:
            self.emit('WEBSOCKET BINARY size=%d MALFORMED a ZWS frame starts with the flag byte 0, 1 or 2' % size,
                      output)
            self.problems += 1
        elif payload[0] & ZWS_FLAG_COMMAND:
            self.print_command(payload[1:], output)
        else:
            self.print_message_frame(payload[0] & ZWS_FLAG_MORE, payload[1:], output)
        if self.show_hex:
            self.emit_hex(self.buffer[position:start + size], output)
        if not first & WEBSOCKET_FINAL:
            self.emit('WEBSOCKET the frame is not final, libzmq sends one ZeroMQ frame per message', output)
        return header_size + mask_size + size

    def parse_frame(self, position, output):
        """Print the frame at a position, return its size or 0 when more bytes are needed."""
        # the header, a reserved flag, a command with MORE or a huge size means the framing is lost
        available = len(self.buffer) - position
        flags = self.buffer[position]
        if flags & RESERVED_FLAGS or (flags & FLAG_COMMAND and flags & FLAG_MORE):
            self.report_broken('frame flags 0x%02x (%s)' % (flags, get_flags_text(flags)), output)
            return 0
        if flags & FLAG_COMMAND and self.get_version() == OLD_VERSION:
            self.report_broken('frame flags 0x%02x (%s), ZMTP 2.0 has no commands' % (flags, get_flags_text(flags)),
                               output)
            return 0
        header_size = FLAGS_SIZE + (LONG_SIZE_SIZE if flags & FLAG_LONG else SHORT_SIZE_SIZE)
        if available < header_size:
            return 0
        size = get_number(self.buffer[position + FLAGS_SIZE:position + header_size])
        if size > MAXIMUM_FRAME_SIZE:
            self.report_broken('frame of %d bytes with flags 0x%02x, the stream is corrupted' % (size, flags), output)
            return 0

        # the body
        if available < header_size + size:
            return 0
        body = bytes(self.buffer[position + header_size:position + header_size + size])
        if flags & FLAG_COMMAND:
            self.print_command(body, output)
        elif not self.identified:
            self.identified = True
            self.emit('IDENTITY size=%d %s' % (len(body), get_text(body, self.payload_limit)), output)
        else:
            self.print_message_frame(flags, body, output)
        if self.show_hex:
            self.emit_hex(self.buffer[position:position + header_size + size], output)
        return header_size + size

    def print_message_frame(self, flags, body, output):
        """Print one frame of a message, after a CURVE handshake a MESSAGE."""
        # a CURVE session sends nothing but MESSAGE frames after its handshake
        if self.mechanism == MECHANISM_CURVE:
            text = 'MESSAGE size=%d ' % len(body)
            if not body.startswith(CURVE_MESSAGE_PREFIX):
                text += 'MALFORMED a CURVE session sends only MESSAGE frames after its handshake'
                self.problems += 1
            else:
                try:
                    text += describe_curve_command('MESSAGE', body[len(CURVE_MESSAGE_PREFIX):])
                except MalformedError as error:
                    text += 'MALFORMED %s' % error
                    self.problems += 1
            self.emit(text, output)
            return

        # a single frame message of a subscriber is a subscription when one peer talks ZMTP 3.0 or 2.0
        more = flags & FLAG_MORE
        text = 'FRAME %d %s%s size=%d %s' % (self.frame_number, 'MORE' if more else 'last',
                                             ' LONG' if flags & FLAG_LONG else '', len(body),
                                             get_text(body, self.payload_limit))
        subscriber = self.state.socket_types.get(self.direction) in SUBSCRIBER_TYPES
        if self.frame_number == 1 and not more and body[:1] in (b'\x00', b'\x01') \
                and (subscriber or self.websocket and self.mechanism is None) \
                and (self.websocket or self.get_version() < FIRST_COMMAND_VERSION):
            text += ' (%s %s %s%s)' % ('ws' if self.websocket else 'ZMTP %d.%d' % self.get_version(),
                                       'SUBSCRIBE' if body[0] == 1 else 'CANCEL',
                                       get_text(body[1:], self.payload_limit),
                                       '' if subscriber else ' if a SUB sent it')
        self.emit(text, output)
        self.frame_number = self.frame_number + 1 if more else 1

    def print_command(self, body, output):
        """Print one command frame, a command that breaks its layout is counted and the stream goes on."""
        if not body or body[0] == 0 or 1 + body[0] > len(body):
            self.emit('COMMAND size=%d MALFORMED the command name is cut short' % len(body), output)
            self.problems += 1
            return
        name = body[1:1 + body[0]].decode('latin-1')
        data = body[1 + body[0]:]
        text = 'COMMAND %s size=%d' % (name, len(body))
        try:
            description = self.describe_command(name, data)
        except MalformedError as error:
            description = 'MALFORMED %s' % error
            self.problems += 1
        if description:
            text += ' ' + description
        if name in ZMTP_3_1_COMMANDS and self.get_version() < FIRST_COMMAND_VERSION:
            text += ' <ZMTP 3.0 has no %s>' % name
        self.emit(text, output)
        self.check_socket_types(output)

    def describe_command(self, name, data):
        """Return the fields of a command, the socket type of its metadata is recorded."""
        if name not in METADATA_COMMANDS.get(self.mechanism, ()):
            return describe_command(name, data, self.mechanism, self.payload_limit)
        properties = parse_properties(data)
        for property_name, value in properties:
            if property_name.lower() == SOCKET_TYPE_PROPERTY:
                self.state.socket_types[self.direction] = value.decode('latin-1')
        return get_properties_text(properties, self.payload_limit)

    def check_socket_types(self, output):
        """Print a MISMATCH line once both socket types are known and cannot talk to each other."""
        client_type = self.state.socket_types.get(CLIENT_TO_SERVER)
        server_type = self.state.socket_types.get(SERVER_TO_CLIENT)
        if self.state.pair_checked or client_type is None or server_type is None:
            return
        self.state.pair_checked = True
        if client_type in SOCKET_TYPE_PEERS and server_type in SOCKET_TYPE_PEERS \
                and server_type not in SOCKET_TYPE_PEERS[client_type]:
            action = 'libzmq ends the handshake'
            if self.get_version() == OLD_VERSION:
                action = 'libzmq does not check the type of a ZMTP 2.0 greeting'
            self.emit('MISMATCH a %s client and a %s server cannot talk, %s' % (client_type, server_type, action),
                      output)


def parse_log_line(line):
    """Return (seconds, connection, direction, bytes) of a log line, None for a comment, ValueError when malformed."""
    stripped = line.strip()
    if not stripped or stripped.startswith('#'):
        return None
    fields = stripped.split()
    if len(fields) != 4 or fields[2] not in DIRECTION_TEXT:
        raise ValueError('expected SECONDS CONNECTION c2s|s2c HEX, found "%s"' % stripped[:60])
    return float(fields[0]), int(fields[1]), fields[2], bytes.fromhex(fields[3])


def dissect(lines, connection=None, direction=None, payload_limit=DEFAULT_PAYLOAD_LIMIT, show_hex=False,
            websocket=False):
    """Return the output lines of a byte log and the number of problems, both of the selected streams only."""
    output = []
    hidden = []  # the output of the other direction, which is dissected for its greeting and socket type
    states = {}
    streams = {}
    problems = 0
    for number, line in enumerate(lines, 1):
        # parse the line
        try:
            entry = parse_log_line(line)
        except ValueError as error:
            output.append('line %d: MALFORMED %s' % (number, error))
            problems += 1
            continue
        if entry is None:
            continue
        seconds, entry_connection, entry_direction, data = entry
        if connection is not None and entry_connection != connection:
            continue

        # feed the stream
        key = (entry_connection, entry_direction)
        if key not in streams:
            state = states.setdefault(entry_connection, ConnectionState())
            streams[key] = Stream(entry_connection, entry_direction, state, payload_limit, show_hex, websocket)
        streams[key].feed(seconds, data, output if direction in (None, entry_direction) else hidden)
    for (entry_connection, entry_direction), stream in sorted(streams.items()):
        if direction in (None, entry_direction):
            problems += stream.finish(output)
    return output, problems


def build_log(chunks):
    """Return the log lines of (seconds, connection, direction, hex text) chunks."""
    return ['%.4f %d %s %s' % (seconds, connection, direction, text.replace(' ', ''))
            for seconds, connection, direction, text in chunks]


def self_test():
    """Dissect bytes from the layouts of RFC 15, 23, 24, 25, 26 and 37 and real captures, return the exit code."""
    failures = []

    def check(name, lines, expected_parts, expected_problems=0, **options):
        """Dissect the lines and require every expected text in the output."""
        output, problems = dissect(lines, **options)
        text = '\n'.join(output)
        for part in expected_parts:
            if part not in text:
                failures.append('%s: "%s" is missing in\n%s' % (name, part, text))
        if problems != expected_problems:
            failures.append('%s: %d problems instead of %d in\n%s' % (name, problems, expected_problems, text))
        return text

    # RFC 23: signature FF, eight padding bytes, 7F, version 3.1, mechanism NULL padded to 20 bytes, as-server, 31
    # filler bytes; libzmq puts the routing id size plus one into the padding for ZMTP 1.0 peers
    greeting = 'ff 0000000000000001 7f 03 01 4e554c4c' + '00' * 16 + '00' + '00' * 31
    # RFC 23: READY with Socket-Type=REQ (05 READY, 0b Socket-Type, 00000003 REQ) and the metadata of a DEALER
    ready_req = '04 19 05 5245414459 0b 536f636b65742d54797065 00000003 524551'
    ready_dealer = '04 29 05 5245414459 0b 536f636b65742d54797065 00000006 4445414c4552 08 4964656e74697479 00000000'
    # RFC 37: PING ttl 10 (1 second) with the context "ab", PONG echoing it, SUBSCRIBE "A", CANCEL "A"
    ping = '04 09 04 50494e47 000a 6162'
    pong = '04 07 04 504f4e47 6162'
    subscribe = '04 0b 09 535542534352494245 41'
    cancel = '04 08 06 43414e43454c 41'
    # RFC 23: short frame "Hello" (flags 0), MORE frame "foo" (flags 1), last frame "bar", long frame of 256 bytes
    hello = '00 05 48656c6c6f'
    more = '01 03 666f6f 00 03 626172'
    long_frame = '02 0000000000000100 ' + '61' * 256
    check('greeting and READY', build_log([(0.0, 1, 'c2s', greeting), (0.0, 1, 's2c', greeting),
                                           (0.001, 1, 'c2s', ready_req), (0.002, 1, 's2c', ready_dealer)]),
          ['GREETING version=3.1 mechanism=NULL as-server=0 padding=0x1', 'COMMAND READY size=25 Socket-Type="REQ"',
           'COMMAND READY size=41 Socket-Type="DEALER" Identity=""',
           'MISMATCH a REQ client and a DEALER server cannot talk, libzmq ends the handshake'])
    ready_rep = ready_req.replace('524551', '524550')
    text = check('a matching pair', build_log([(0.0, 1, 'c2s', greeting + ready_req),
                                               (0.0, 1, 's2c', greeting + ready_rep)]), ['Socket-Type="REP"'])
    if 'MISMATCH' in text:
        failures.append('a REQ client and a REP server were reported as a mismatch')
    check('heartbeats and subscriptions', build_log([(0.0, 1, 'c2s', greeting), (1.0, 1, 'c2s', ping),
                                                     (1.0, 1, 's2c', greeting), (1.0, 1, 's2c', pong),
                                                     (2.0, 1, 'c2s', subscribe), (3.0, 1, 'c2s', cancel)]),
          ['COMMAND PING size=9 ttl=10 (1.0 s) context="ab"', 'COMMAND PONG size=7 context="ab"',
           'COMMAND SUBSCRIBE size=11 subscription="A"', 'COMMAND CANCEL size=8 subscription="A"'])
    check('message frames', build_log([(0.0, 1, 'c2s', greeting), (0.1, 1, 'c2s', hello + more + long_frame)]),
          ['FRAME 1 last size=5 "Hello"', 'FRAME 1 MORE size=3 "foo"', 'FRAME 2 last size=3 "bar"',
           'FRAME 1 last LONG size=256 "aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa"...(208 more)'])

    # a greeting, a frame and a long frame header split into one byte chunks, as TCP may deliver them
    whole = (greeting + hello + long_frame).replace(' ', '')
    split = [(position / 2000.0, 2, 's2c', whole[position:position + 2]) for position in range(0, len(whole), 2)]
    check('one byte chunks', build_log(split), ['GREETING version=3.1', 'FRAME 1 last size=5 "Hello"',
                                                'FRAME 1 last LONG size=256'])

    # RFC 24 PLAIN: HELLO with the user name "admin" and the password "secret", WELCOME, INITIATE and READY with
    # metadata, the socket types of INITIATE and READY are checked as well
    plain_greeting = 'ff 0000000000000001 7f 03 01 504c41494e' + '00' * 15 + '00' + '00' * 31
    plain_hello = '04 13 05 48454c4c4f 05 61646d696e 06 736563726574'
    plain_welcome = '04 08 07 57454c434f4d45'
    plain_initiate = '04 1c 08 494e495449415445 0b 536f636b65742d54797065 00000003 535542'
    plain_ready = '04 19 05 5245414459 0b 536f636b65742d54797065 00000003 505542'
    check('PLAIN', build_log([(0.0, 3, 'c2s', plain_greeting + plain_hello),
                              (0.1, 3, 's2c', plain_greeting + plain_welcome),
                              (0.2, 3, 'c2s', plain_initiate), (0.3, 3, 's2c', plain_ready)]),
          ['mechanism=PLAIN', 'COMMAND HELLO size=19 username="admin" password="secret"',
           'COMMAND WELCOME size=8 (the credentials are accepted)', 'COMMAND INITIATE size=28 Socket-Type="SUB"',
           'COMMAND READY size=25 Socket-Type="PUB"'])

    # RFC 25 and 26 CURVE: HELLO of 200 bytes (05 HELLO, version 1.0, 72 zero bytes, 32 key bytes, 8 nonce bytes, 80
    # box bytes), WELCOME of 168 bytes, INITIATE of 257 bytes, READY of 30 bytes and MESSAGE commands
    curve_greeting = 'ff 0000000000000001 7f 03 01 4355525645' + '00' * 15 + '00' + '00' * 31
    curve_hello = '04 c8 05 48454c4c4f 0100' + '00' * 72 + 'ab' * 32 + '0000000000000001' + 'cd' * 80
    curve_welcome = '04 a8 07 57454c434f4d45' + '12345678' + '00' * 12 + 'ef' * 144
    curve_initiate = '06 0000000000000101 08 494e495449415445' + 'cc' * 96 + '0000000000000002' + 'dd' * 144
    curve_ready = '04 1e 05 5245414459 0000000000000001' + 'ee' * 16
    curve_message = '04 31 07 4d455353414745 0000000000000003' + 'ee' * 33
    check('CURVE', build_log([(0.0, 4, 'c2s', curve_greeting + curve_hello),
                              (0.1, 4, 's2c', curve_greeting + curve_welcome),
                              (0.2, 4, 'c2s', curve_initiate + curve_message), (0.3, 4, 's2c', curve_ready)]),
          ['mechanism=CURVE', 'COMMAND HELLO size=200 version=1.0 client-transient-key=abababab... nonce=1 '
           'signature-box=80 bytes', 'COMMAND WELCOME size=168 nonce=12345678... box=144 bytes',
           'COMMAND INITIATE size=257 cookie=96 bytes nonce=2 box=144 bytes',
           'COMMAND READY size=30 nonce=1 box=16 bytes (encrypted)',
           'COMMAND MESSAGE size=49 nonce=3 box=33 bytes (encrypted)'])

    # libzmq sends MESSAGE after the CURVE handshake in a frame without the COMMAND flag, the box hides its flags
    curve_data_message = '00 31 07 4d455353414745 0000000000000004' + 'ee' * 33
    check('CURVE data message', build_log([(0.0, 4, 's2c', curve_greeting + curve_data_message)]),
          ['MESSAGE size=49 nonce=4 box=33 bytes (encrypted)'])

    # a CURVE HELLO of the wrong size, a MESSAGE without its name and an ERROR, the stream goes on after each
    short_hello = curve_hello.replace('04 c8', '04 c7')[:-2]
    error = '04 0a 05 4552524f52 03 343030'
    check('CURVE damaged', build_log([(0.0, 4, 'c2s', curve_greeting + short_hello + '00 03 616263' + error)]),
          ['COMMAND HELLO size=199 MALFORMED a CURVE HELLO has 200 bytes, this one 199',
           'MESSAGE size=3 MALFORMED a CURVE session sends only MESSAGE frames', 'COMMAND ERROR size=10 reason="400"'],
          2)

    # ZMTP 3.0: a peer that greets with 3.0 gets subscriptions as messages that start with 1 or 0
    greeting_3_0 = greeting.replace('7f 03 01', '7f 03 00')
    ready_sub = ready_req.replace('524551', '535542')
    ready_pub = ready_req.replace('524551', '505542')
    check('ZMTP 3.0', build_log([(0.0, 1, 's2c', greeting_3_0), (0.0, 1, 'c2s', greeting + ready_sub + '00 02 01 41'),
                                 (0.1, 1, 's2c', ready_pub + ping)]),
          ['version=3.0', 'FRAME 1 last size=2 0x0141 (ZMTP 3.0 SUBSCRIBE "A")', '<ZMTP 3.0 has no PING>'])

    # RFC 15, ZMTP 2.0: signature, revision 1, socket type, an identity frame, then messages; libzmq answers with its
    # major version 3 and its socket type, in three parts as it learns the version of the peer
    signature = 'ff 0000000000000001 7f'
    old_pub = signature + '01 01'
    check('ZMTP 2.0', build_log([(0.0, 1, 's2c', old_pub), (0.1, 1, 'c2s', signature), (0.2, 1, 'c2s', '03'),
                                 (0.3, 1, 'c2s', '02 00 00 00 04 01 616263'), (0.4, 1, 's2c', '00 02 7031 ' + more)]),
          ['GREETING version=2.0 socket-type=PUB padding=0x1',
           'GREETING version=3 towards a ZMTP 2.0 peer socket-type=SUB padding=0x1', 'IDENTITY size=0 ""',
           'FRAME 1 last size=4 0x01616263 (ZMTP 2.0 SUBSCRIBE "abc")', 'IDENTITY size=2 "p1"',
           'FRAME 1 MORE size=3 "foo"', 'FRAME 2 last size=3 "bar"'])
    check('ZMTP 2.0 mismatch', build_log([(0.0, 1, 'c2s', old_pub), (0.0, 1, 's2c', signature + '01 07')]),
          ['MISMATCH a PUB client and a PULL server cannot talk, libzmq does not check the type of a ZMTP 2.0 '
           'greeting'])
    check('ZMTP 2.0 socket type', build_log([(0.0, 1, 'c2s', signature + '01 0b')]),
          ['socket-type=11 padding=0x1 MALFORMED the socket type is not known'], 1)
    check('ZMTP 2.0 command', build_log([(0.0, 1, 'c2s', old_pub + '00 00' + ping)]),
          ['MALFORMED frame flags 0x04 (COMMAND), ZMTP 2.0 has no commands'], 1)

    # a damaged mechanism name and filler break RFC 23, libzmq refuses such a greeting
    damaged_greeting = greeting.replace('4e554c4c' + '00' * 16, '4eb54c4c' + '00' * 15 + '37')[:-2] + '01'
    check('damaged greeting', build_log([(0.0, 1, 'c2s', damaged_greeting)]),
          ['GREETING version=3.1 mechanism=0x4eb54c4c as-server=0 padding=0x1 MALFORMED the mechanism name has '
           'characters RFC 23 does not allow, the mechanism name is not padded with zero bytes, the filler is not '
           'zero'], 1)

    # damaged streams: a wrong signature, the version byte 0 of ZMTP 1.0, a reserved flag, a command with MORE, a
    # truncated frame, a property cut short, a bad line
    check('not ZMTP', build_log([(0.0, 1, 'c2s', '474554202f20')]), ['MALFORMED not a ZMTP greeting'], 1)
    check('ZMTP 1.0', build_log([(0.0, 1, 'c2s', signature + '00 05')]),
          ['MALFORMED the version byte 0 is neither ZMTP 2.0 nor 3.x'], 1)
    check('reserved flag', build_log([(0.0, 1, 'c2s', greeting + '80')]), ['MALFORMED frame flags 0x80'], 1)
    check('command with MORE', build_log([(0.0, 1, 'c2s', greeting + '05 06 04 50494e47 00')]),
          ['MALFORMED frame flags 0x05 (MORE|COMMAND)'], 1)
    check('truncated', build_log([(0.0, 1, 'c2s', greeting + '00 05 48656c')]),
          ['TRUNCATED 5 bytes of an incomplete frame'], 1)
    check('property cut short', build_log([(0.0, 1, 'c2s', greeting + '04 10 05 5245414459 0b 536f636b65742d5479')]),
          ['COMMAND READY size=16 MALFORMED property 1 is cut short at byte 1'], 1)
    check('bad line', ['hello world'], ['line 1: MALFORMED expected SECONDS CONNECTION c2s|s2c HEX'], 1)

    # options: one connection, one direction, comments; the hidden direction still gives its greeting version
    lines = ['# relay log'] + build_log([(0.0, 1, 'c2s', greeting), (0.0, 2, 'c2s', greeting_3_0),
                                         (0.0, 2, 's2c', greeting + ping)])
    output, _ = dissect(lines, connection=2, direction='s2c')
    if len(output) != 2 or '#2 ' not in output[0] or 'server>client' not in output[0] or '<ZMTP 3.0' not in output[1]:
        failures.append('connection and direction filter: %s' % output)
    output, _ = dissect(build_log([(0.0, 1, 'c2s', greeting + hello)]), show_hex=True)
    indent = ' ' * TEXT_COLUMN
    zero_row = indent + ' '.join(['00'] * HEX_BYTES_PER_LINE)
    if output[1:5] != [indent + 'ff 00 00 00 00 00 00 00 01 7f 03 01 4e 55 4c 4c', zero_row, zero_row, zero_row] \
            or output[6:] != [indent + '00 05 48 65 6c 6c 6f']:
        failures.append('hex output: %s' % output)

    # the capture of a real libzmq 4.3.5 REQ and REP pair through the relay
    check('capture', REQ_REP_CAPTURE.splitlines(),
          ['GREETING version=3.1 mechanism=NULL', 'Socket-Type="REP"', 'Socket-Type="REQ" Identity=""',
           'FRAME 1 MORE size=0 ""', 'FRAME 2 last size=7 "hello 2"', 'FRAME 2 last size=12 "echo:hello 2"'])

    # the capture of a real libzmq 4.3.5 SUB and the ZMTP 2.0 PUB of tools/zmtp_old_peer.py through the relay
    check('ZMTP 2.0 capture', OLD_PEER_CAPTURE.splitlines(),
          ['GREETING version=2.0 socket-type=PUB', 'GREETING version=3 towards a ZMTP 2.0 peer socket-type=SUB',
           '(ZMTP 2.0 SUBSCRIBE "abc")'])

    # ws: the upgrade with both subprotocols of a libzmq client, ZWS2.0/NULL chosen, READY commands as ZWS frames
    # with the flag 02 (masked from the client), a REQ envelope with the MORE flag 01, a WebSocket PING
    upgrade = ('GET /netcom HTTP/1.1\r\nHost: 127.0.0.1:5549\r\nUpgrade: websocket\r\nConnection: Upgrade\r\n'
               'Sec-WebSocket-Key: dGhlIHNhbXBsZSBub25jZQ==\r\nSec-WebSocket-Protocol: ZWS2.0/NULL,ZWS2.0\r\n'
               'Sec-WebSocket-Version: 13\r\n\r\n').encode().hex()
    switching = ('HTTP/1.1 101 Switching Protocols\r\nUpgrade: websocket\r\nConnection: Upgrade\r\n'
                 'Sec-WebSocket-Accept: s3pPLMBiTxaQ9kYGzzhZRbK+xOo=\r\nSec-WebSocket-Protocol: ZWS2.0/NULL\r\n\r\n'
                 ).encode().hex()
    mask = bytes.fromhex('a1b2c3d4')
    ready_body = bytes.fromhex('02 05 5245414459 0b 536f636b65742d54797065 00000003 524551')
    masked_ready = '82 9a a1b2c3d4 ' + bytes(byte ^ mask[index % 4] for index, byte in enumerate(ready_body)).hex()
    server_ready = '82 1a 02 05 5245414459 0b 536f636b65742d54797065 00000003 524550'
    request = '82 81 00000000 01 82 85 00000000 00 70696e67'
    reply = '82 01 01 82 0a 00 706f6e6720746f2070'
    check('ws', build_log([(0.0, 5, 'c2s', upgrade), (0.1, 5, 's2c', switching), (0.2, 5, 'c2s', masked_ready),
                           (0.2, 5, 's2c', server_ready), (0.3, 5, 'c2s', request), (0.4, 5, 's2c', reply),
                           (0.5, 5, 's2c', '89 00')]),
          ['HTTP GET /netcom HTTP/1.1 subprotocol ZWS2.0/NULL,ZWS2.0',
           'HTTP HTTP/1.1 101 Switching Protocols subprotocol ZWS2.0/NULL', 'COMMAND READY size=25 Socket-Type="REQ"',
           'COMMAND READY size=25 Socket-Type="REP"', 'FRAME 1 MORE size=0 ""', 'FRAME 2 last size=4 "ping"',
           'FRAME 2 last size=9 "pong to p"', 'WEBSOCKET PING size=0'], websocket=True)

    # ws with bare ZWS2.0: no mechanism, a routing-id frame each way, a subscription as a message that starts with 1
    bare = switching.replace(b'ZWS2.0/NULL'.hex(), b'ZWS2.0'.hex())
    check('bare ws', build_log([(0.0, 6, 'c2s', upgrade), (0.1, 6, 's2c', bare), (0.2, 6, 'c2s', '82 81 00000000 00'),
                                (0.2, 6, 's2c', '82 01 00'), (0.3, 6, 'c2s', '82 85 00000000 0001616263')]),
          ['subprotocol ZWS2.0', 'FRAME 1 last size=0 ""',
           'FRAME 1 last size=4 0x01616263 (ws SUBSCRIBE "abc" if a SUB sent it)'], websocket=True)

    # a plain GET without the upgrade ends the stream, a broken flag byte and an incomplete head are problems
    check('plain GET', build_log([(0.0, 7, 'c2s', b'GET /netcom HTTP/1.1\r\nHost: x\r\n\r\n'.hex())]),
          ['without "Upgrade: websocket", libzmq ends the connection'], websocket=True)
    unknown = upgrade.replace(b'ZWS2.0/NULL,ZWS2.0'.hex(), b'ZWS3.0'.hex())
    check('unknown subprotocol', build_log([(0.0, 7, 'c2s', unknown)]),
          ['subprotocol ZWS3.0, no ZWS 2.0 subprotocol, libzmq ends the connection'], websocket=True)
    check('broken ws', build_log([(0.0, 8, 's2c', bare + '82 01 04'), (0.1, 9, 'c2s', '474554202f')]),
          ['MALFORMED a ZWS frame starts with the flag byte 0, 1 or 2', 'TRUNCATED 5 bytes of an incomplete HTTP head'],
          2, websocket=True)

    # the capture of a real libzmq 4.3.5 REQ and REP pair over ws:// through the relay
    check('ws capture', WS_CAPTURE.splitlines(),
          ['HTTP GET /netcom HTTP/1.1 subprotocol ZWS2.0/NULL,ZWS2.0', 'subprotocol ZWS2.0/NULL',
           'COMMAND READY size=25 Socket-Type="REP"', 'COMMAND READY size=38 Socket-Type="REQ" Identity=""',
           'FRAME 2 last size=7 "hello 1"', 'FRAME 2 last size=15 "pong to hello 1"'], websocket=True)

    # notify the user
    for failure in failures:
        print('self-test failed: %s' % failure)
    if failures:
        return 1
    print('self-test passed')
    return 0


def main():
    """Dissect a byte log and print it, return the exit code."""
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument('log', nargs='?', default='-',
                        help='byte log of hostile_relay.py --bytes, - for standard input (default -)')
    parser.add_argument('--connection', type=int, default=None, metavar='N',
                        help='show only this connection (default all)')
    parser.add_argument('--direction', choices=sorted(DIRECTION_TEXT), default=None,
                        help='show only c2s (client to server) or s2c (server to client) (default both)')
    parser.add_argument('--hex', action='store_true', help='print the bytes of every greeting and frame too')
    parser.add_argument('--payload-limit', type=int, default=DEFAULT_PAYLOAD_LIMIT, metavar='N',
                        help='bytes of a payload to print (default %d)' % DEFAULT_PAYLOAD_LIMIT)
    parser.add_argument('--websocket', action='store_true',
                        help='dissect ws:// connections: the HTTP upgrade, then ZWS 2.0 frames in WebSocket frames')
    parser.add_argument('--self-test', action='store_true', help='run the built-in checks and exit')
    arguments = parser.parse_args()
    if arguments.self_test:
        return self_test()

    # read the log
    try:
        if arguments.log == '-':
            text = sys.stdin.buffer.read().decode('ascii', 'replace')
        else:
            with open(arguments.log, encoding='ascii', errors='replace') as log:
                text = log.read()
    except OSError as error:
        print('cannot read %s: %s' % (arguments.log, error.strerror), file=sys.stderr)
        return 1

    # print the dissection
    output, problems = dissect(text.splitlines(), arguments.connection, arguments.direction, arguments.payload_limit,
                               arguments.hex, arguments.websocket)
    for line in output:
        print(line)
    if problems:
        print('%d problem(s) found' % problems)
        return 1
    return 0


if __name__ == '__main__':
    sys.exit(main())
