"""Encode, decode and dump MessagePack with a second implementation of the format, and write the golden files.

    python3 tools/msgpack_reference.py --self-test
    python3 tools/msgpack_reference.py --dump FILE [limit options]     (- reads standard input)
    python3 tools/msgpack_reference.py --dump-hex "dd ff ff ff ff" [limit options]
    python3 tools/msgpack_reference.py --hex FILE
    python3 tools/msgpack_reference.py --encode JSON [--binary]
    python3 tools/msgpack_reference.py --first-byte-table
    python3 tools/msgpack_reference.py --golden DIRECTORY [--protocol DIRECTORY] [--corpus DIRECTORY]
    python3 tools/msgpack_reference.py --repository DIRECTORY
    python3 tools/msgpack_reference.py --list

The C++ library (msgpack-c behind MessageWriter and MessageReader) is the production implementation, this one
cross-checks it and works from a shell without a build. It is written from the MessagePack specification
(github.com/msgpack/msgpack/blob/master/spec.md) and shares no code with msgpack-c. The self-test checks it against
byte strings typed from the specification, never against its own encoder alone.

    --dump FILE           print every object of the file, one after another (a journal holds a stream of records),
                          with offset, bytes and meaning; --max-size, --max-depth, --max-nodes, --max-array,
                          --max-map, --max-str, --max-bin and --max-ext set the limits (default none)
    --golden DIRECTORY    write one file per format family and boundary (tests/test_data/format/*.msgpack)
    --protocol DIRECTORY  write the released envelopes (tests/test_data/protocol/envelope-v1-*.msgpack)
    --corpus DIRECTORY    write the seed corpus of the fuzz targets, one subdirectory per target (fuzz/corpus/<target>/)
    --repository DIRECTORY  the three of them below the root of a repository (tests/test_data/format, tests/test_data/protocol, fuzz/corpus);
                          every file is written only when its bytes changed

Python values and their MessagePack types: None nil, bool, int (the shortest form; Wide(value, marker) gives another
width), float (float 64; Float32 gives float 32), str, bytes bin, list array, dict or Map map (Map keeps duplicate keys
and any key type), Ext(type, data) ext, Timestamp(seconds, nanoseconds) the timestamp extension -1 in its shortest
layout, Raw(data, value) the bytes data written as they are, standing for value. The decoder returns the same types and
raises DecodeError with one of the kinds below.

Decode error kinds: TOO_LARGE (the whole input is above the size limit), TRUNCATED, INVALID_FORMAT (the never used
byte 0xc1), INVALID_UTF8, INVALID_TIMESTAMP (length other than 4, 8 or 12, nanoseconds above 999999999),
LIMIT_EXCEEDED (depth, nodes, array, map, str, bin or ext limit), TRAILING_BYTES. The size of a declared array, map,
str, bin or ext is checked against the limit first and against the bytes that are left second, so a five byte message
that declares four billion elements ends with LIMIT_EXCEEDED or TRUNCATED without allocating anything. A depth of 1 is
one array or map, as msgpack-c's unpack_limit counts it.

The same input in netcom's MessageReader (MessageStatusType of core/include/Definitions.h): TOO_LARGE, TRUNCATED,
LIMIT_EXCEEDED and TRAILING_BYTES keep their names, INVALID_FORMAT is MALFORMED_PAYLOAD (msgpack::parse_error),
INVALID_UTF8 and INVALID_TIMESTAMP pass msgpack-c's unpack and are refused by readString and readTimestamp. Two rules
of msgpack-c differ from this decoder: a str, bin or ext is checked against its limit only once all its bytes have
arrived (a truncated str above the limit is TRUNCATED there), and the ext limit counts the type byte (a fixext 16
needs an ext limit of 17).

The envelopes are the netcom envelope of version 1 with the message types of core/include/Definitions.h. Their bodies are
small example documents: the envelope carries its body as opaque bin, the generic messages have golden files of their
own. The seeds of the stream reader fuzzer start with one byte that selects the chunk size, as the seeds of sercom's
fuzzers do, followed by journal records [sequence, wall time, record type, payload bin, CRC32]. The CRC32 is
CRC-32/ISO-HDLC (binascii.crc32, the CRC32 of core/) of the MessagePack bytes of the first four fields.
"""

import argparse
import binascii
import json
import math
import os
import struct
import sys
import tempfile
from collections import namedtuple

# largest value of the limits that stand for none, as in the C++ settings
NO_LIMIT = 0xFFFFFFFF

# number of bytes of one hex dump line
HEX_DUMP_WIDTH = 16

# number of item bytes shown in a dump line, longer items end with ..
DUMP_BYTE_COLUMNS = 9

# characters of a str shown in a dump line
DUMP_TEXT_LIMIT = 40

# range of the timestamp layouts
TIMESTAMP_32_LIMIT = 1 << 32
TIMESTAMP_64_LIMIT = 1 << 34
MAXIMUM_NANOSECONDS = 999999999

# range of the seconds of the 96 bit layout, a signed 64 bit integer
MINIMUM_TIMESTAMP_SECONDS = -(1 << 63)
MAXIMUM_TIMESTAMP_SECONDS = (1 << 63) - 1

# type number of the timestamp extension
TIMESTAMP_EXTENSION_TYPE = -1

# sizes of the fixext formats by marker
FIXEXT_MARKERS = {1: 0xD4, 2: 0xD5, 4: 0xD6, 8: 0xD7, 16: 0xD8}

# struct format and marker of the width forms of integers
INTEGER_FORMATS = {
    0xCC: '>B', 0xCD: '>H', 0xCE: '>I', 0xCF: '>Q',
    0xD0: '>b', 0xD1: '>h', 0xD2: '>i', 0xD3: '>q',
}

# chunk size selector of the stream reader seeds, the fuzzer adds one
STREAM_CHUNK_SELECTOR = 3

# envelope version of the released messages, PROTOCOL_VERSION of core/include/Definitions.h
ENVELOPE_VERSION = 1

# message types of the generic range of core/include/Definitions.h
HEARTBEAT = 0x0001
ERROR_RESPONSE = 0x0002
CONTROL_REQUEST = 0x0003
CONTROL_RESPONSE = 0x0004

# message status type of a request that can not be decoded, core/include/Definitions.h
MALFORMED_PAYLOAD = 4

# CRC32 of the bytes 123456789, the check value of CRC-32/ISO-HDLC
CRC32_CHECK_VALUE = 0xCBF43926
CRC32_MASK = 0xFFFFFFFF

# largest seed of the corpus, libFuzzer's default -max_len is 4096 bytes when no seed is longer
MAXIMUM_SEED_SIZE = 4096


class Float32(float):
    """A float that is written as MessagePack float 32."""


Ext = namedtuple('Ext', 'type data')
Timestamp = namedtuple('Timestamp', 'seconds nanoseconds')
Raw = namedtuple('Raw', 'data value')
Wide = namedtuple('Wide', 'value marker')


class Map(list):
    """A map as a list of (key, value) pairs: duplicate keys, any key type and the byte order are kept."""


class DecodeError(Exception):
    """A rejected input with its kind (see the module documentation), the offset of the failure and a message."""

    def __init__(self, kind, offset, message=''):
        super().__init__('%s at offset %d%s' % (kind, offset, ': ' + message if message else ''))
        self.kind = kind
        self.offset = offset


class Limits:
    """The limits of the decoder, all of them unlimited by default (the C++ defaults are 0xFFFFFFFF as well)."""

    def __init__(self, maximum_size=NO_LIMIT, maximum_depth=NO_LIMIT, maximum_nodes=NO_LIMIT,
                 maximum_array=NO_LIMIT, maximum_map=NO_LIMIT, maximum_str=NO_LIMIT, maximum_bin=NO_LIMIT,
                 maximum_ext=NO_LIMIT):
        self.maximum_size = maximum_size
        self.maximum_depth = maximum_depth
        self.maximum_nodes = maximum_nodes
        self.maximum_array = maximum_array
        self.maximum_map = maximum_map
        self.maximum_str = maximum_str
        self.maximum_bin = maximum_bin
        self.maximum_ext = maximum_ext


# ---------------------------------------------------------------------------------------------------------------------
# encoder


def encode_integer(value):
    """Return the shortest MessagePack form of an integer."""
    if 0 <= value <= 127:
        return bytes([value])
    if -32 <= value < 0:
        return bytes([value & 0xFF])
    if value > 0:
        for marker in (0xCC, 0xCD, 0xCE, 0xCF):
            if value < (1 << (8 * struct.calcsize(INTEGER_FORMATS[marker]))):
                return bytes([marker]) + struct.pack(INTEGER_FORMATS[marker], value)
        raise ValueError('integer %d does not fit into 64 bits' % value)
    for marker in (0xD0, 0xD1, 0xD2, 0xD3):
        if value >= -(1 << (8 * struct.calcsize(INTEGER_FORMATS[marker]) - 1)):
            return bytes([marker]) + struct.pack(INTEGER_FORMATS[marker], value)
    raise ValueError('integer %d does not fit into 64 bits' % value)


def encode_header(length, fix_base, fix_limit, markers):
    """Return the header of a str, bin, array or map: the fix form when there is one, else the 8, 16 or 32 bit form.

    fix_base is the first byte of the fix form (0 for none), fix_limit its largest length, markers the first bytes of
    the 8, 16 and 32 bit forms (None where the family has no such form).
    """
    if fix_base and length <= fix_limit:
        return bytes([fix_base | length])
    for marker, size_format in zip(markers, ('>B', '>H', '>I')):
        if marker is not None and length < (1 << (8 * struct.calcsize(size_format))):
            return bytes([marker]) + struct.pack(size_format, length)
    raise ValueError('length %d does not fit into 32 bits' % length)


def encode_timestamp(timestamp):
    """Return the extension -1 in its shortest layout: 32, 64 or 96 bit."""
    seconds, nanoseconds = timestamp
    if not 0 <= nanoseconds <= MAXIMUM_NANOSECONDS:
        raise ValueError('nanoseconds %d are out of range' % nanoseconds)
    if not MINIMUM_TIMESTAMP_SECONDS <= seconds <= MAXIMUM_TIMESTAMP_SECONDS:
        raise ValueError('seconds %d do not fit into 64 bits' % seconds)
    if nanoseconds == 0 and 0 <= seconds < TIMESTAMP_32_LIMIT:
        return bytes([0xD6, 0xFF]) + struct.pack('>I', seconds)
    if 0 <= seconds < TIMESTAMP_64_LIMIT:
        return bytes([0xD7, 0xFF]) + struct.pack('>Q', (nanoseconds << 34) | seconds)
    return bytes([0xC7, 12, 0xFF]) + struct.pack('>Iq', nanoseconds, seconds)


def encode_extension(extension):
    """Return an ext: a fixext when the data has 1, 2, 4, 8 or 16 bytes, else the 8, 16 or 32 bit form."""
    extension_type, data = extension
    data = bytes(data)
    if not -128 <= extension_type <= 127:
        raise ValueError('extension type %d does not fit into one byte' % extension_type)
    type_byte = struct.pack('>b', extension_type)
    if len(data) in FIXEXT_MARKERS:
        return bytes([FIXEXT_MARKERS[len(data)]]) + type_byte + data
    return encode_header(len(data), 0, 0, (0xC7, 0xC8, 0xC9)) + type_byte + data


def encode_into(value, output):
    """Append the MessagePack bytes of a Python value to a bytearray."""
    if value is None:
        output.append(0xC0)
    elif isinstance(value, bool):
        output.append(0xC3 if value else 0xC2)
    elif isinstance(value, int):
        output += encode_integer(value)
    elif isinstance(value, Float32):
        output += b'\xca' + struct.pack('>f', value)
    elif isinstance(value, float):
        output += b'\xcb' + struct.pack('>d', value)
    elif isinstance(value, str):
        data = value.encode('utf-8')
        output += encode_header(len(data), 0xA0, 31, (0xD9, 0xDA, 0xDB)) + data
    elif isinstance(value, (bytes, bytearray, memoryview)):
        output += encode_header(len(value), 0, 0, (0xC4, 0xC5, 0xC6)) + bytes(value)
    elif isinstance(value, Raw):
        output += value.data
    elif isinstance(value, Wide):
        output += bytes([value.marker]) + struct.pack(INTEGER_FORMATS[value.marker], value.value)
    elif isinstance(value, Timestamp):
        output += encode_timestamp(value)
    elif isinstance(value, Ext):
        output += encode_extension(value)
    elif isinstance(value, (list, tuple)) and not isinstance(value, Map):
        output += encode_header(len(value), 0x90, 15, (None, 0xDC, 0xDD))
        for element in value:
            encode_into(element, output)
    elif isinstance(value, (dict, Map)):
        pairs = list(value.items()) if isinstance(value, dict) else list(value)
        output += encode_header(len(pairs), 0x80, 15, (None, 0xDE, 0xDF))
        for key, element in pairs:
            encode_into(key, output)
            encode_into(element, output)
    else:
        raise TypeError('cannot encode %s' % type(value).__name__)


def encode(value):
    """Return the MessagePack bytes of one Python value."""
    output = bytearray()
    encode_into(value, output)
    return bytes(output)


# ---------------------------------------------------------------------------------------------------------------------
# decoder


def classify(marker):
    """Return the name of the format family of a first byte."""
    if marker <= 0x7F:
        return 'positive fixint'
    if marker <= 0x8F:
        return 'fixmap'
    if marker <= 0x9F:
        return 'fixarray'
    if marker <= 0xBF:
        return 'fixstr'
    if marker >= 0xE0:
        return 'negative fixint'
    return {
        0xC0: 'nil', 0xC1: 'never used', 0xC2: 'false', 0xC3: 'true',
        0xC4: 'bin 8', 0xC5: 'bin 16', 0xC6: 'bin 32', 0xC7: 'ext 8', 0xC8: 'ext 16', 0xC9: 'ext 32',
        0xCA: 'float 32', 0xCB: 'float 64', 0xCC: 'uint 8', 0xCD: 'uint 16', 0xCE: 'uint 32', 0xCF: 'uint 64',
        0xD0: 'int 8', 0xD1: 'int 16', 0xD2: 'int 32', 0xD3: 'int 64',
        0xD4: 'fixext 1', 0xD5: 'fixext 2', 0xD6: 'fixext 4', 0xD7: 'fixext 8', 0xD8: 'fixext 16',
        0xD9: 'str 8', 0xDA: 'str 16', 0xDB: 'str 32', 0xDC: 'array 16', 0xDD: 'array 32', 0xDE: 'map 16',
        0xDF: 'map 32',
    }[marker]


def decode_timestamp(data, offset):
    """Return the Timestamp of the data of an extension -1."""
    if len(data) == 4:
        return Timestamp(struct.unpack('>I', data)[0], 0)
    if len(data) == 8:
        (packed,) = struct.unpack('>Q', data)
        timestamp = Timestamp(packed & (TIMESTAMP_64_LIMIT - 1), packed >> 34)
    elif len(data) == 12:
        nanoseconds, seconds = struct.unpack('>Iq', data)
        timestamp = Timestamp(seconds, nanoseconds)
    else:
        raise DecodeError('INVALID_TIMESTAMP', offset, 'data of %d bytes' % len(data))
    if timestamp.nanoseconds > MAXIMUM_NANOSECONDS:
        raise DecodeError('INVALID_TIMESTAMP', offset, '%d nanoseconds' % timestamp.nanoseconds)
    return timestamp


def build_map(items):
    """Return a dict when every key is a distinct str, else a Map that keeps the pairs."""
    pairs = list(zip(items[0::2], items[1::2]))
    keys = [key for key, _ in pairs]
    if all(isinstance(key, str) for key in keys) and len(set(keys)) == len(keys):
        return dict(pairs)
    return Map(pairs)


class Frame:
    """An array or map being decoded: how many items it needs and those it has."""

    def __init__(self, is_map, expected):
        self.is_map = is_map
        self.expected = expected
        self.items = []

    def build(self):
        """Return the finished array or map."""
        return build_map(self.items) if self.is_map else self.items


def decode_prefix(data, offset=0, limits=None, trace=None, validate_utf8=True, decode_timestamps=True):
    """Decode one object at offset and return (value, offset after it).

    trace is a list that receives (offset, depth, end offset, text) for every object, also when the decoding fails.
    The decoder is iterative: a depth bomb costs memory for its frames, not Python recursion.
    """
    limits = limits or Limits()
    stack = []
    nodes = 0
    position = offset

    def take(count):
        """Return the next count bytes and move on, TRUNCATED when they are not there."""
        nonlocal position
        if count > len(data) - position:
            raise DecodeError('TRUNCATED', position, 'need %d bytes, %d left' % (count, len(data) - position))
        chunk = data[position:position + count]
        position += count
        return chunk

    def check_limit(count, maximum, name, at):
        """Raise LIMIT_EXCEEDED when a declared size is above its limit."""
        if count > maximum:
            raise DecodeError('LIMIT_EXCEEDED', at, '%s of %d is above the limit %d' % (name, count, maximum))

    if len(data) > limits.maximum_size:
        raise DecodeError('TOO_LARGE', 0, '%d bytes, limit %d' % (len(data), limits.maximum_size))
    while True:
        start = position
        depth = len(stack)

        # every object, map keys included, is a node
        nodes += 1
        if nodes > limits.maximum_nodes:
            raise DecodeError('LIMIT_EXCEEDED', start, 'more than %d nodes' % limits.maximum_nodes)
        marker = take(1)[0]
        family = classify(marker)
        opened = None
        text = family
        value = None

        # scalars
        if marker <= 0x7F:
            value = marker
        elif marker >= 0xE0:
            value = marker - 256
        elif marker == 0xC0:
            value = None
        elif marker in (0xC2, 0xC3):
            value = marker == 0xC3
        elif marker == 0xC1:
            raise DecodeError('INVALID_FORMAT', start, 'the byte 0xc1 is never used')
        elif marker in INTEGER_FORMATS:
            (value,) = struct.unpack(INTEGER_FORMATS[marker], take(struct.calcsize(INTEGER_FORMATS[marker])))
        elif marker == 0xCA:
            value = Float32(struct.unpack('>f', take(4))[0])
        elif marker == 0xCB:
            (value,) = struct.unpack('>d', take(8))

        # str, bin and ext: the declared size is checked against the limit before the bytes are taken
        elif 0xA0 <= marker <= 0xBF or marker in (0xD9, 0xDA, 0xDB):
            if marker <= 0xBF:
                length = marker & 0x1F
            else:
                length = int.from_bytes(take({0xD9: 1, 0xDA: 2, 0xDB: 4}[marker]), 'big')
            check_limit(length, limits.maximum_str, 'str', start)
            raw = take(length)
            try:
                value = raw.decode('utf-8')
            except UnicodeDecodeError:
                if validate_utf8:
                    raise DecodeError('INVALID_UTF8', start, 'str of %d bytes' % length)
                value = raw.decode('utf-8', 'replace')
            text = '%s, %d bytes, %s' % (family, length, json.dumps(value[:DUMP_TEXT_LIMIT], ensure_ascii=False))
        elif marker in (0xC4, 0xC5, 0xC6):
            length = int.from_bytes(take({0xC4: 1, 0xC5: 2, 0xC6: 4}[marker]), 'big')
            check_limit(length, limits.maximum_bin, 'bin', start)
            value = take(length)
            text = '%s, %d bytes' % (family, length)
        elif marker in (0xC7, 0xC8, 0xC9) or 0xD4 <= marker <= 0xD8:
            if marker in (0xC7, 0xC8, 0xC9):
                length = int.from_bytes(take({0xC7: 1, 0xC8: 2, 0xC9: 4}[marker]), 'big')
            else:
                length = 1 << (marker - 0xD4)
            check_limit(length, limits.maximum_ext, 'ext', start)
            extension_type = struct.unpack('>b', take(1))[0]
            payload = take(length)
            if extension_type == TIMESTAMP_EXTENSION_TYPE and decode_timestamps:
                value = decode_timestamp(payload, start)
                text = '%s, timestamp %d s %d ns' % (family, value.seconds, value.nanoseconds)
            else:
                value = Ext(extension_type, payload)
                text = '%s, type %d, %d bytes' % (family, extension_type, length)

        # array and map: the declared count must be allowed and fit into the bytes that are left
        else:
            is_map = marker in (0xDE, 0xDF) or 0x80 <= marker <= 0x8F
            if marker <= 0x9F:
                count = marker & 0x0F
            else:
                count = int.from_bytes(take(2 if marker in (0xDC, 0xDE) else 4), 'big')
            check_limit(count, limits.maximum_map if is_map else limits.maximum_array,
                        'map' if is_map else 'array', start)
            check_limit(depth + 1, limits.maximum_depth, 'depth', start)
            needed = count * 2 if is_map else count
            if needed > len(data) - position:
                raise DecodeError('TRUNCATED', start, '%s declares %d objects, %d bytes left' % (
                    family, needed, len(data) - position))
            opened = Frame(is_map, needed)
            text = '%s, %d %s' % (family, count, 'pairs' if is_map else 'elements')
            if count == 0:
                value = opened.build()
                opened = None
        if trace is not None:
            if opened is None and text == family and (marker <= 0x7F or marker >= 0xE0 or marker in INTEGER_FORMATS
                                                      or marker in (0xCA, 0xCB)):
                text = '%s %s' % (family, format_value(value))
            trace.append((start, depth, position, text))
        if opened is not None:
            stack.append(opened)
            continue

        # a finished value completes the containers it was the last item of
        while True:
            if not stack:
                return value, position
            frame = stack[-1]
            frame.items.append(value)
            if len(frame.items) < frame.expected:
                break
            stack.pop()
            value = frame.build()


def format_value(value):
    """Return the text of a scalar for a dump line."""
    if isinstance(value, float):
        return repr(float(value))
    if isinstance(value, bool):
        return 'true' if value else 'false'
    return repr(value)


def decode(data, limits=None, trace=None, validate_utf8=True, decode_timestamps=True):
    """Decode exactly one object, TRAILING_BYTES when more bytes follow it."""
    value, end = decode_prefix(bytes(data), 0, limits, trace, validate_utf8, decode_timestamps)
    if end != len(data):
        raise DecodeError('TRAILING_BYTES', end, '%d bytes after the object' % (len(data) - end))
    return value


# ---------------------------------------------------------------------------------------------------------------------
# comparison and text


def logical(value):
    """Return the value a Raw or Wide stands for, in containers as well."""
    if isinstance(value, Raw):
        return value.value
    if isinstance(value, Wide):
        return value.value
    if isinstance(value, (Ext, Timestamp)):
        return value
    if isinstance(value, Map):
        return Map((logical(key), logical(element)) for key, element in value)
    if isinstance(value, dict):
        return {logical(key): logical(element) for key, element in value.items()}
    if isinstance(value, (list, tuple)):
        return [logical(element) for element in value]
    return value


def as_pairs(value):
    """Return the pairs of a dict or Map."""
    return list(value.items()) if isinstance(value, dict) else list(value)


def same(first, second):
    """Compare two values by type and bits: 1 is not True, float 32 is not float 64, NaN equals NaN, an Ext no list."""
    if isinstance(first, bool) or isinstance(second, bool):
        return isinstance(first, bool) and isinstance(second, bool) and first == second
    if isinstance(first, float) or isinstance(second, float):
        if type(first) is not type(second):
            return False
        pack_format = '>f' if isinstance(first, Float32) else '>d'
        return struct.pack(pack_format, first) == struct.pack(pack_format, second)
    if isinstance(first, (Ext, Timestamp)) or isinstance(second, (Ext, Timestamp)):
        return type(first) is type(second) and all(same(a, b) for a, b in zip(first, second))
    if isinstance(first, (dict, Map)) or isinstance(second, (dict, Map)):
        if not isinstance(first, (dict, Map)) or not isinstance(second, (dict, Map)):
            return False
        first_pairs = as_pairs(first)
        second_pairs = as_pairs(second)
        return len(first_pairs) == len(second_pairs) and all(
            same(first_key, second_key) and same(first_element, second_element)
            for (first_key, first_element), (second_key, second_element) in zip(first_pairs, second_pairs))
    if isinstance(first, (list, tuple)) or isinstance(second, (list, tuple)):
        if not isinstance(first, (list, tuple)) or not isinstance(second, (list, tuple)):
            return False
        return len(first) == len(second) and all(same(a, b) for a, b in zip(first, second))
    return type(first) is type(second) and first == second


def get_hex_text(data):
    """Return bytes as lower case hex pairs separated by spaces."""
    return ' '.join('%02x' % byte for byte in data)


def get_hex_dump(data):
    """Return a classic hex dump: offset, 16 bytes, the printable characters."""
    lines = []
    for offset in range(0, len(data), HEX_DUMP_WIDTH):
        chunk = data[offset:offset + HEX_DUMP_WIDTH]
        left = ' '.join('%02x' % byte for byte in chunk[:8])
        right = ' '.join('%02x' % byte for byte in chunk[8:])
        text_part = ''.join(chr(byte) if 32 <= byte < 127 else '.' for byte in chunk)
        lines.append('%08x  %-23s  %-23s  |%s|' % (offset, left, right, text_part))
    lines.append('%08x' % len(data))
    return '\n'.join(lines)


def get_dump(data, limits=None):
    """Return the annotated dump of the objects of a file, one after another, and the error that ended it.

    The error is None when the bytes are one object or a stream of objects, an empty input is TRUNCATED.
    """
    data = bytes(data)
    trace = []
    error = None
    count = 0
    position = 0
    try:
        while count == 0 or position < len(data):
            _, position = decode_prefix(data, position, limits, trace)
            count += 1
    except DecodeError as caught:
        error = caught

    # the offsets get as many digits as the largest one needs
    offset_width = max(4, len('%x' % max(len(data) - 1, 0)))
    lines = []
    for start, depth, end, text in trace:
        shown = get_hex_text(data[start:min(end, start + DUMP_BYTE_COLUMNS)]) + (
            ' ..' if end - start > DUMP_BYTE_COLUMNS else '')
        lines.append('%0*x  %-30s %s%s' % (offset_width, start, shown, '  ' * depth, text))
    if error is None:
        lines.append('OK %d %s, %d bytes' % (count, 'object' if count == 1 else 'objects', len(data)))
    else:
        lines.append('ERROR %s' % error)
    return '\n'.join(lines), error


def get_first_byte_table():
    """Return the first byte map as text: one line per run of first bytes with the same family."""
    lines = []
    start = 0
    for marker in range(1, 257):
        if marker < 256 and classify(marker) == classify(start):
            continue
        last = marker - 1
        lines.append('%-10s  %s' % ('0x%02x' % start if last == start else '0x%02x..0x%02x' % (start, last),
                                    classify(start)))
        start = marker
    return '\n'.join(lines)


# ---------------------------------------------------------------------------------------------------------------------
# golden files, envelopes and seeds

Entry = namedtuple('Entry', 'name data value error')


def make_valid(name, specification):
    """Return the golden entry of a value: the bytes of its encoding and the value a decoder must return."""
    return Entry(name, encode(specification), logical(specification), None)


def make_invalid(name, data, error):
    """Return the golden entry of bytes that a decoder must reject with the given error kind."""
    return Entry(name, bytes(data), None, error)


def get_format_entries():
    """Return the golden entries of tests/test_data/format: one per format family and boundary."""
    entries = []

    def add(name, specification):
        entries.append(make_valid(name, specification))

    # nil and bool
    add('nil', None)
    add('bool_false', False)
    add('bool_true', True)

    # unsigned integers at every boundary
    for name, value in (('fixint_0', 0), ('fixint_127', 127), ('uint8_128', 128), ('uint8_255', 255),
                        ('uint16_256', 256), ('uint16_65535', 65535), ('uint32_65536', 65536),
                        ('uint32_4294967295', 4294967295), ('uint64_4294967296', 4294967296),
                        ('uint64_max', (1 << 64) - 1)):
        add('int_' + name, value)

    # signed integers at every boundary
    for name, value in (('fixint_minus_1', -1), ('fixint_minus_32', -32), ('int8_minus_33', -33),
                        ('int8_minus_128', -128), ('int16_minus_129', -129), ('int16_minus_32768', -32768),
                        ('int32_minus_32769', -32769), ('int32_minus_2147483648', -(1 << 31)),
                        ('int64_minus_2147483649', -(1 << 31) - 1), ('int64_min', -(1 << 63))):
        add('int_' + name, value)

    # the number 5 in every width: a decoder accepts them all
    for marker in sorted(INTEGER_FORMATS):
        add('int_wide_5_%s' % classify(marker).replace(' ', ''), Wide(5, marker))

    # floats: bits are compared, so NaN, infinities and the negative zero are golden files too
    add('float32_2_5', Float32(2.5))
    add('float32_nan', Float32(float('nan')))
    add('float32_infinity', Float32(float('inf')))
    add('float64_1_5', 1.5)
    add('float64_0_1', 0.1)
    add('float64_minus_zero', -0.0)
    add('float64_nan', float('nan'))
    add('float64_infinity', float('inf'))
    add('float64_minus_infinity', float('-inf'))
    add('float64_maximum', sys.float_info.max)

    # str at every boundary and the UTF-8 rule
    add('str_empty', '')
    add('str_fixstr_1', 'a')
    add('str_fixstr_31', 'a' * 31)
    add('str_str8_32', 'a' * 32)
    add('str_str8_255', 'a' * 255)
    add('str_str16_256', 'a' * 256)
    add('str_str16_65535', 'a' * 65535)
    add('str_str32_65536', 'a' * 65536)
    add('str_utf8', 'héllo € \U0001f600')
    add('str_wide_str16_3', Raw(b'\xda\x00\x03abc', 'abc'))
    add('str_wide_str32_3', Raw(b'\xdb\x00\x00\x00\x03abc', 'abc'))

    # bin at every boundary
    add('bin_empty', b'')
    add('bin_bin8_1', b'\x00')
    add('bin_bin8_255', bytes(range(255)))
    add('bin_bin16_256', bytes(range(256)))
    add('bin_bin16_65535', bytes(index % 251 for index in range(65535)))
    add('bin_bin32_65536', bytes(index % 251 for index in range(65536)))

    # arrays and maps at the sizes 0, 1, 15, 16, 65535 and 65536
    add('array_empty', [])
    add('array_fix_1', [1])
    add('array_fix_15', list(range(15)))
    add('array_array16_16', list(range(16)))
    add('array_array16_65535', [None] * 65535)
    add('array_array32_65536', [None] * 65536)
    add('array_nested', [[], [[]], [1, [2, [3, [4]]]]])
    add('array_mixed', [1, -1, 1.5, 'two', b'\x03', None, True, False, [], {}])
    add('map_empty', {})
    add('map_fix_1', {'a': 1})
    add('map_fix_15', {'k%d' % index: index for index in range(15)})
    add('map_map16_16', {'k%d' % index: index for index in range(16)})
    add('map_map16_65535', {index: None for index in range(65535)})
    add('map_map32_65536', {index: None for index in range(65536)})
    add('map_mixed', {'a': 1, 'b': [1, 2.5, None]})
    add('map_compact_schema', {'compact': True, 'schema': 0})
    add('map_integer_keys', Map([(1, 'one'), (2, 'two'), (-1, 'minus one')]))
    add('map_duplicate_keys', Map([('a', 1), ('a', 2)]))
    add('map_nested', {'outer': {'inner': {'leaf': [1, 2, 3]}}})

    # ext, fixext and the application type of the ledger money
    add('ext_fixext1', Ext(1, b'\xab'))
    add('ext_fixext2', Ext(2, b'\xab\xcd'))
    add('ext_fixext4', Ext(3, b'\x01\x02\x03\x04'))
    add('ext_fixext8', Ext(4, bytes(range(8))))
    add('ext_fixext16', Ext(5, bytes(range(16))))
    add('ext_ext8_empty', Ext(6, b''))
    add('ext_ext8_3', Ext(7, b'\x01\x02\x03'))
    add('ext_ext8_255', Ext(-2, bytes(range(255))))
    add('ext_ext16_256', Ext(8, bytes(range(256))))
    add('ext_ext32_65536', Ext(9, bytes(index % 251 for index in range(65536))))
    add('ext_type_minus_128', Ext(-128, b'\x00'))
    add('ext_type_127', Ext(127, b'\x00'))

    # timestamps: 32, 64 and 96 bit layouts, before 1970 as well
    add('timestamp_32_zero', Timestamp(0, 0))
    add('timestamp_32_maximum', Timestamp(TIMESTAMP_32_LIMIT - 1, 0))
    add('timestamp_64_one_nanosecond', Timestamp(0, 1))
    add('timestamp_64_32bit_seconds_and_nanoseconds', Timestamp(1700000000, 123456789))
    add('timestamp_64_seconds_2_32', Timestamp(TIMESTAMP_32_LIMIT, 0))
    add('timestamp_64_maximum', Timestamp(TIMESTAMP_64_LIMIT - 1, MAXIMUM_NANOSECONDS))
    add('timestamp_96_seconds_2_34', Timestamp(TIMESTAMP_64_LIMIT, 0))
    add('timestamp_96_before_1970', Timestamp(-1, 500000000))
    add('timestamp_96_minimum', Timestamp(-(1 << 63), 0))
    add('timestamp_96_maximum', Timestamp((1 << 63) - 1, MAXIMUM_NANOSECONDS))

    # rejected input: what every decoder must refuse
    entries.append(make_invalid('invalid_0xc1', b'\xc1', 'INVALID_FORMAT'))
    entries.append(make_invalid('invalid_empty', b'', 'TRUNCATED'))
    entries.append(make_invalid('invalid_truncated_uint32', b'\xce\x00\x01', 'TRUNCATED'))
    entries.append(make_invalid('invalid_truncated_str8', b'\xd9\x05ab', 'TRUNCATED'))
    entries.append(make_invalid('invalid_truncated_array', b'\x93\x01\x02', 'TRUNCATED'))
    entries.append(make_invalid('invalid_truncated_map', b'\x82\xa1a\x01\xa1b', 'TRUNCATED'))
    entries.append(make_invalid('invalid_truncated_ext', b'\xc7\x05\x07\x01\x02', 'TRUNCATED'))
    entries.append(make_invalid('invalid_trailing_bytes', b'\xc0\xc0', 'TRAILING_BYTES'))
    entries.append(make_invalid('invalid_utf8_str', b'\xa2\xff\xfe', 'INVALID_UTF8'))
    entries.append(make_invalid('invalid_utf8_overlong', b'\xa2\xc0\x80', 'INVALID_UTF8'))
    entries.append(make_invalid('invalid_timestamp_length_5', b'\xc7\x05\xff\x00\x00\x00\x00\x01', 'INVALID_TIMESTAMP'))
    entries.append(make_invalid('invalid_timestamp_nanoseconds',
                                b'\xd7\xff' + struct.pack('>Q', (MAXIMUM_NANOSECONDS + 1) << 34),
                                'INVALID_TIMESTAMP'))
    return entries


# the released envelopes: version, message type, request id, sent time (wall milliseconds), the body's own bytes
EnvelopeSpecification = namedtuple('EnvelopeSpecification', 'name message_type request_id sent_time body')


def get_envelope_specifications():
    """Return the envelopes of tests/test_data/protocol, the released form of the netcom envelope (version 1)."""
    return [
        EnvelopeSpecification('heartbeat', HEARTBEAT, 0, 1700000000000, encode([])),
        EnvelopeSpecification('request', CONTROL_REQUEST, 1, 1700000000123, encode({'name': 'ping', 'count': 3})),
        EnvelopeSpecification('response', CONTROL_RESPONSE, 1, 1700000000130, encode({'status': 0, 'text': 'pong'})),
        EnvelopeSpecification('error', ERROR_RESPONSE, 42, 1700000000200, encode([MALFORMED_PAYLOAD, 42])),
        EnvelopeSpecification('empty-body', HEARTBEAT, 300, 1700000001000, b''),
        EnvelopeSpecification('largest-ids', 65535, (1 << 64) - 1, (1 << 63) - 1, encode(None)),
        EnvelopeSpecification('before-1970', CONTROL_REQUEST, 7, -1, encode([])),
        EnvelopeSpecification('binary-body', CONTROL_RESPONSE, 65536, 1700000002000, encode(bytes(range(64)))),
    ]


def encode_envelope(version, message_type, request_id, sent_time, body):
    """Return an envelope: array of 5 = version, message type, request id, sent time, body as bin."""
    return encode([version, message_type, request_id, sent_time, body])


def get_protocol_entries():
    """Return the golden files of tests/test_data/protocol as (file name, bytes)."""
    return [('envelope-v1-%s.msgpack' % specification.name,
             encode_envelope(ENVELOPE_VERSION, specification.message_type, specification.request_id,
                             specification.sent_time, specification.body))
            for specification in get_envelope_specifications()]


def get_hostile_seeds():
    """Return the hostile MessagePack inputs of L041 as (name, bytes)."""
    return [
        ('bomb_array32', b'\xdd\xff\xff\xff\xff'),
        ('bomb_map32', b'\xdf\xff\xff\xff\xff'),
        ('bomb_str32', b'\xdb\xff\xff\xff\xffa'),
        ('bomb_bin32', b'\xc6\xff\xff\xff\xff'),
        ('bomb_ext32', b'\xc9\xff\xff\xff\xff\x01'),
        ('bomb_array16_truncated', b'\xdc\xff\xff\x01\x02'),
        ('bomb_depth_array', b'\x91' * 1000 + b'\xc0'),
        ('bomb_depth_map', b'\x81\xc0' * 500 + b'\xc0'),
        ('bomb_nodes', b'\xdc\x0f\xa0' + b'\xc0' * 4000),
        ('bomb_nodes_nested', b'\x92' * 12 + b'\xc0' * 13),
        ('invalid_0xc1', b'\xc1'),
        ('invalid_utf8', b'\xa2\xff\xfe'),
        ('invalid_timestamp_length', b'\xc7\x05\xff\x00\x00\x00\x00\x01'),
        ('invalid_timestamp_nanoseconds', b'\xd7\xff' + struct.pack('>Q', (MAXIMUM_NANOSECONDS + 1) << 34)),
        ('trailing_bytes', b'\xc0\xc0'),
        ('truncated_str8', b'\xd9\x05ab'),
        ('truncated_map', b'\x82\xa1a\x01\xa1b'),
        ('nan_float64', encode(float('nan'))),
        ('enum_out_of_range', encode([300, -1, 70000, (1 << 64) - 1])),
    ]


def get_message_seeds():
    """Return the valid MessagePack inputs of the message fuzzers as (name, bytes): the golden files that are small."""
    seeds = [(entry.name, entry.data) for entry in get_format_entries()
             if entry.error is None and len(entry.data) <= MAXIMUM_SEED_SIZE]
    seeds.append(('typical_request', encode({'name': 'ping', 'count': 3, 'tags': ['a', 'b'], 'ratio': 0.25})))
    seeds.append(('typical_money', encode([1, Ext(1, b'\x00\x00\x00\x00\x00\x00\x03\xe8'), 'EUR'])))
    return seeds


def get_envelope_seeds():
    """Return the inputs of the envelope fuzzer as (name, bytes): the released envelopes and damaged copies."""
    seeds = [(name[len('envelope-v1-'):-len('.msgpack')].replace('-', '_'), data)
             for name, data in get_protocol_entries()]
    heartbeat = encode_envelope(ENVELOPE_VERSION, HEARTBEAT, 0, 1700000000000, encode([]))
    seeds.append(('damaged_version_0', encode_envelope(0, HEARTBEAT, 0, 1700000000000, encode([]))))
    seeds.append(('damaged_version_255', encode_envelope(255, HEARTBEAT, 0, 1700000000000, encode([]))))
    seeds.append(('damaged_type_above_uint16', encode_envelope(ENVELOPE_VERSION, 70000, 0, 0, b'')))
    seeds.append(('damaged_request_id_negative', encode_envelope(ENVELOPE_VERSION, HEARTBEAT, -1, 0, b'')))
    seeds.append(('damaged_sent_time_float', encode([ENVELOPE_VERSION, HEARTBEAT, 0, 1.5, b''])))
    seeds.append(('damaged_body_str', encode([ENVELOPE_VERSION, HEARTBEAT, 0, 0, 'body'])))
    seeds.append(('damaged_four_fields', encode([ENVELOPE_VERSION, HEARTBEAT, 0, 0])))
    seeds.append(('damaged_six_fields', encode([ENVELOPE_VERSION, HEARTBEAT, 0, 0, b'', None])))
    seeds.append(('damaged_not_an_array', encode({'version': ENVELOPE_VERSION})))
    seeds.append(('damaged_nested_envelope', encode_envelope(ENVELOPE_VERSION, HEARTBEAT, 0, 0, heartbeat)))
    seeds.append(('damaged_body_bomb', b'\x95\x01\x01\x00\x00\xc6\xff\xff\xff\xff'))
    seeds.append(('damaged_trailing_bytes', heartbeat + b'\x00'))
    for length in (1, 3, 5, 8, len(heartbeat) - 1):
        seeds.append(('damaged_truncated_%d' % length, heartbeat[:length]))
    return seeds


def encode_journal_record(sequence, wall_time, record_type, payload):
    """Return one journal record: [sequence, wall time, record type, payload bin, CRC32 of the first four fields]."""
    head = encode(sequence) + encode(wall_time) + encode(record_type) + encode(payload)
    return b'\x95' + head + encode(binascii.crc32(head) & CRC32_MASK)


def get_stream_seeds():
    """Return the inputs of the stream reader fuzzer as (name, bytes), each with its chunk selector byte."""
    records = [encode_journal_record(index + 1, 1700000000000 + index, 1 + index % 3, encode([index, 'record']))
               for index in range(3)]
    stream = b''.join(records)
    corrupt = bytearray(records[1])
    corrupt[-8] ^= 0x01
    selector = bytes([STREAM_CHUNK_SELECTOR])
    return [
        ('three_records', selector + stream),
        ('one_record', selector + records[0]),
        ('empty_payload', selector + encode_journal_record(1, 1700000000000, 1, b'')),
        ('torn_tail', selector + stream[:-3]),
        ('corrupt_middle_record', selector + records[0] + bytes(corrupt) + records[2]),
        ('garbage_between_records', selector + records[0] + b'\xc1\xff\x00' + records[2]),
        ('bomb_record', selector + b'\x95\xdd\xff\xff\xff\xff'),
        ('trailing_nil', selector + stream + b'\xc0'),
    ]


def get_corpus():
    """Return the seed corpus as {directory: {file name: bytes}}, fuzz/fuzz_MessageReader.cpp reads message_reader."""
    corpus = {}
    reader = dict(('%s.bin' % name, data) for name, data in get_message_seeds())
    reader.update(('%s.bin' % name, data) for name, data in get_hostile_seeds())
    corpus['message_reader'] = reader
    corpus['message_inspector'] = dict(reader)
    corpus['envelope'] = dict(('%s.bin' % name, data) for name, data in get_envelope_seeds())
    corpus['message_stream_reader'] = dict(('%s.bin' % name, data) for name, data in get_stream_seeds())
    return corpus


def write_files(directory, files):
    """Write files (a dict name -> bytes) into a directory and return how many changed."""
    os.makedirs(directory, exist_ok=True)
    changed = 0
    for name, data in sorted(files.items()):
        path = os.path.join(directory, name)

        # rewrite a file only when its bytes differ, the count of written files names only real changes
        if os.path.exists(path):
            with open(path, 'rb') as existing:
                if existing.read() == data:
                    continue
        with open(path, 'wb') as output:
            output.write(data)
        changed += 1
    return changed


def write_golden(directory):
    """Write tests/test_data/format and print a summary."""
    files = dict(('%s.msgpack' % entry.name, entry.data) for entry in get_format_entries())
    changed = write_files(directory, files)
    print('%s: %d files, %d written' % (directory, len(files), changed))


def write_protocol(directory):
    """Write tests/test_data/protocol and print a summary."""
    files = dict(get_protocol_entries())
    changed = write_files(directory, files)
    print('%s: %d files, %d written' % (directory, len(files), changed))


def write_corpus(directory):
    """Write fuzz/corpus/<target>/ and print a summary."""
    for target, files in sorted(get_corpus().items()):
        changed = write_files(os.path.join(directory, target), files)
        print('%s: %d files, %d written' % (os.path.join(directory, target), len(files), changed))


def print_list():
    """Print every golden file with its size and the start of its bytes, a rejected one with its error kind."""
    for entry in get_format_entries():
        print('format/%-46s %6d bytes  %s%s%s' % (entry.name + '.msgpack', len(entry.data),
                                                  get_hex_text(entry.data[:10]), ' ..' if len(entry.data) > 10 else '',
                                                  '  (%s)' % entry.error if entry.error else ''))
    for name, data in get_protocol_entries():
        print('protocol/%-44s %6d bytes  %s%s' % (name, len(data), get_hex_text(data[:10]),
                                                  ' ..' if len(data) > 10 else ''))
    for target, files in sorted(get_corpus().items()):
        print('corpus/%s: %d seeds' % (target, len(files)))


# ---------------------------------------------------------------------------------------------------------------------
# self-test


def get_spec_vectors():
    """Return (value, bytes) pairs typed from the specification, every byte string written by hand."""
    return [
        (None, 'c0'), (False, 'c2'), (True, 'c3'),

        # integers: every boundary of the specification's tables
        (0, '00'), (127, '7f'), (128, 'cc80'), (255, 'ccff'), (256, 'cd0100'), (65535, 'cdffff'),
        (65536, 'ce00010000'), (4294967295, 'ceffffffff'), (4294967296, 'cf0000000100000000'),
        ((1 << 64) - 1, 'cfffffffffffffffff'),
        (-1, 'ff'), (-32, 'e0'), (-33, 'd0df'), (-128, 'd080'), (-129, 'd1ff7f'), (-32768, 'd18000'),
        (-32769, 'd2ffff7fff'), (-2147483648, 'd280000000'), (-2147483649, 'd3ffffffff7fffffff'),
        (-(1 << 63), 'd38000000000000000'),

        # floats: float 32 of 2.5 is 0x40200000, float 64 of 1.5 is 0x3ff8000000000000
        (Float32(2.5), 'ca40200000'), (1.5, 'cb3ff8000000000000'), (-0.0, 'cb8000000000000000'),
        (float('inf'), 'cb7ff0000000000000'), (Float32(float('-inf')), 'caff800000'),
        (float('nan'), 'cb7ff8000000000000'),

        # str and bin
        ('', 'a0'), ('a', 'a161'), ('a' * 31, 'bf' + '61' * 31), ('a' * 32, 'd920' + '61' * 32),
        ('a' * 255, 'd9ff' + '61' * 255), ('a' * 256, 'da0100' + '61' * 256),
        ('€', 'a3e282ac'), ('compact', 'a7636f6d70616374'),
        (b'', 'c400'), (b'\x01\x02', 'c4020102'), (bytes(256), 'c50100' + '00' * 256),

        # array and map: the example of the front page of msgpack.org is {"compact":true,"schema":0}
        ([], '90'), ([1, 2, 3], '93010203'), (list(range(15)), '9f' + ''.join('%02x' % index for index in range(15))),
        (list(range(16)), 'dc0010' + ''.join('%02x' % index for index in range(16))),
        ({}, '80'), ({'compact': True, 'schema': 0}, '82a7636f6d70616374c3a6736368656d6100'),
        ({'a': 1, 'b': [1, 2.5, None]}, '82a16101a16293' + '01cb4004000000000000c0'),
        (Map([(1, 2)]), '810102'),

        # ext and the timestamp layouts of the specification
        (Ext(1, b'\xab'), 'd401ab'), (Ext(2, b'\x01\x02'), 'd50201' + '02'), (Ext(3, b'\x00' * 4), 'd603' + '00' * 4),
        (Ext(4, b'\x00' * 8), 'd704' + '00' * 8), (Ext(5, b'\x00' * 16), 'd805' + '00' * 16),
        (Ext(6, b''), 'c70006'), (Ext(7, b'\x01\x02\x03'), 'c70307010203'), (Ext(-5, b'\x01'), 'd4fb01'),
        (Ext(8, bytes(256)), 'c8010008' + '00' * 256),
        (Timestamp(1, 0), 'd6ff00000001'),
        (Timestamp(0, 0), 'd6ff00000000'),
        (Timestamp(1, 1), 'd7ff0000000400000001'),
        (Timestamp(TIMESTAMP_64_LIMIT - 1, 0), 'd7ff00000003ffffffff'),
        (Timestamp(-1, 0), 'c70cff00000000ffffffffffffffff'),
        (Timestamp(TIMESTAMP_64_LIMIT, 1), 'c70cff00000001' + '0000000400000000'),
    ]


def check_vectors(failures):
    """Check the encoder and the decoder against the vectors typed from the specification."""
    for value, hex_text in get_spec_vectors():
        expected = bytes.fromhex(hex_text)
        encoded = encode(value)
        if encoded != expected:
            failures.append('encode %r gives %s instead of %s' % (value, encoded.hex(), hex_text))
        try:
            decoded = decode(expected)
        except DecodeError as error:
            failures.append('decode %s failed: %s' % (hex_text[:40], error))
            continue
        if not same(decoded, value):
            failures.append('decode %s gives %r instead of %r' % (hex_text[:40], decoded, value))


def check_decoder_rules(failures):
    """Check the rejected inputs, the limits and the width forms of the decoder."""

    def expect(name, data, kind, limits=None):
        """Record a failure unless the decoder rejects data with the given kind."""
        try:
            decode(data, limits)
        except DecodeError as error:
            if error.kind != kind:
                failures.append('%s: %s instead of %s' % (name, error.kind, kind))
            return
        failures.append('%s: accepted, expected %s' % (name, kind))

    expect('never used byte', b'\xc1', 'INVALID_FORMAT')
    expect('empty input', b'', 'TRUNCATED')
    expect('trailing byte', b'\x01\x02', 'TRAILING_BYTES')
    expect('allocation bomb', b'\xdd\xff\xff\xff\xff', 'TRUNCATED')
    expect('allocation bomb with limit', b'\xdd\xff\xff\xff\xff', 'LIMIT_EXCEEDED', Limits(maximum_array=1000))
    expect('map bomb with limit', b'\xdf\xff\xff\xff\xff', 'LIMIT_EXCEEDED', Limits(maximum_map=1000))
    expect('str bomb with limit', b'\xdb\xff\xff\xff\xff', 'LIMIT_EXCEEDED', Limits(maximum_str=1000))
    expect('bin bomb with limit', b'\xc6\xff\xff\xff\xff', 'LIMIT_EXCEEDED', Limits(maximum_bin=1000))
    expect('ext bomb with limit', b'\xc9\xff\xff\xff\xff\x01', 'LIMIT_EXCEEDED', Limits(maximum_ext=1000))
    expect('depth bomb', b'\x91' * 100000 + b'\xc0', 'LIMIT_EXCEEDED', Limits(maximum_depth=32))
    expect('depth exactly above the limit', b'\x91' * 33 + b'\xc0', 'LIMIT_EXCEEDED', Limits(maximum_depth=32))
    expect('node flood', b'\x9f' + b'\xc0' * 15, 'LIMIT_EXCEEDED', Limits(maximum_nodes=15))
    expect('size limit', b'\xc4\x02\x01\x02', 'TOO_LARGE', Limits(maximum_size=3))
    expect('truncated float', b'\xcb\x00\x00', 'TRUNCATED')
    expect('truncated ext header', b'\xc8\x00', 'TRUNCATED')
    expect('truncated map value', b'\x81\x01', 'TRUNCATED')
    expect('bad utf-8', b'\xa1\xff', 'INVALID_UTF8')
    expect('utf-8 surrogate', b'\xa3\xed\xa0\x80', 'INVALID_UTF8')
    expect('timestamp of 5 bytes', b'\xc7\x05\xff\x00\x00\x00\x00\x00', 'INVALID_TIMESTAMP')
    expect('timestamp with 10^9 nanoseconds', b'\xd7\xff' + struct.pack('>Q', 1000000000 << 34), 'INVALID_TIMESTAMP')

    # limits are inclusive: exactly the limit passes
    for name, data, limits in (('depth at the limit', b'\x91' * 32 + b'\xc0', Limits(maximum_depth=32)),
                               ('nodes at the limit', b'\x9e' + b'\xc0' * 14, Limits(maximum_nodes=15)),
                               ('array at the limit', b'\x93\x01\x02\x03', Limits(maximum_array=3)),
                               ('str at the limit', b'\xa3abc', Limits(maximum_str=3)),
                               ('size at the limit', b'\xc4\x01\x01', Limits(maximum_size=3))):
        try:
            decode(data, limits)
        except DecodeError as error:
            failures.append('%s: rejected with %s' % (name, error.kind))

    # a decoder accepts every width of 5, and the value is the same
    for hex_text in ('05', 'cc05', 'cd0005', 'ce00000005', 'cf0000000000000005', 'd005', 'd10005', 'd200000005',
                     'd30000000000000005'):
        if decode(bytes.fromhex(hex_text)) != 5:
            failures.append('width form %s is not 5' % hex_text)

    # a non-UTF-8 str passes when the validation is off, an unknown extension stays an Ext
    if decode(b'\xa1\xff', validate_utf8=False) != '�':
        failures.append('non-UTF-8 str without validation')
    if decode(b'\xd4\xff\x01', decode_timestamps=False) != Ext(-1, b'\x01'):
        failures.append('timestamp left as extension')

    # a Map keeps duplicate keys, a dict decodes to a dict
    if decode(b'\x82\xa1a\x01\xa1a\x02') != Map([('a', 1), ('a', 2)]):
        failures.append('duplicate keys were merged')
    if not isinstance(decode(b'\x81\xa1a\x01'), dict):
        failures.append('a str keyed map is not a dict')

    # a deep but allowed document decodes without recursion
    if decode(b'\x91' * 20000 + b'\xc0') is None:
        failures.append('deep document decoded to nothing')


def check_round_trip(failures):
    """Check decode(encode(x)) == x on the boundaries of every length class and on a deterministic mix."""
    values = []
    for length in (0, 1, 15, 16, 31, 32, 255, 256, 65535, 65536):
        values.append('x' * length)
        values.append(bytes(length))
        values.append([None] * length)
        values.append(Ext(3, bytes(length)))
    for magnitude in range(0, 64):
        for value in ((1 << magnitude) - 1, 1 << magnitude, -(1 << magnitude), -(1 << magnitude) - 1):
            if -(1 << 63) <= value < (1 << 64):
                values.append(value)
    values += [Timestamp(seconds, nanoseconds) for seconds in (-(1 << 40), -1, 0, 1, TIMESTAMP_32_LIMIT - 1,
                                                               TIMESTAMP_32_LIMIT, TIMESTAMP_64_LIMIT - 1,
                                                               TIMESTAMP_64_LIMIT, 1 << 40)
               for nanoseconds in (0, 1, MAXIMUM_NANOSECONDS)]
    values.append({str(index): [index, Float32(index / 4), index / 3] for index in range(40)})
    for value in values:
        data = encode(value)
        if not same(decode(data), value):
            failures.append('round trip of a %s of size %d' % (type(value).__name__, len(data)))

        # every proper prefix is a truncation, no offset decodes
        if len(data) <= 300:
            for length in range(len(data)):
                try:
                    decode_prefix(data[:length])
                except DecodeError as error:
                    if error.kind != 'TRUNCATED':
                        failures.append('prefix %d of %r gives %s' % (length, value, error.kind))
                else:
                    failures.append('prefix %d of %r decodes' % (length, value))


def check_golden(failures):
    """Check the golden entries: each one decodes to its value, or fails with its error kind."""
    names = set()
    for entry in get_format_entries():
        if entry.name in names:
            failures.append('duplicate golden name %s' % entry.name)
        names.add(entry.name)
        if entry.error is None:
            try:
                value = decode(entry.data)
            except DecodeError as error:
                failures.append('golden %s: %s' % (entry.name, error))
                continue
            if not same(value, entry.value):
                failures.append('golden %s decodes to another value' % entry.name)
        else:
            try:
                decode(entry.data)
            except DecodeError as error:
                if error.kind != entry.error:
                    failures.append('golden %s: %s instead of %s' % (entry.name, error.kind, entry.error))
            else:
                failures.append('golden %s is accepted' % entry.name)

    # the boundary files have the exact header of the specification
    expected_starts = {
        'str_fixstr_31': 'bf', 'str_str8_32': 'd920', 'str_str8_255': 'd9ff', 'str_str16_256': 'da0100',
        'str_str16_65535': 'daffff', 'str_str32_65536': 'db00010000', 'bin_bin8_255': 'c4ff',
        'bin_bin16_256': 'c50100', 'bin_bin32_65536': 'c600010000', 'array_fix_15': '9f',
        'array_array16_16': 'dc0010', 'array_array16_65535': 'dcffff', 'array_array32_65536': 'dd00010000',
        'map_fix_15': '8f', 'map_map16_16': 'de0010', 'map_map16_65535': 'deffff', 'map_map32_65536': 'df00010000',
        'ext_ext16_256': 'c8010008', 'ext_ext32_65536': 'c900010000' + '09',
        'timestamp_64_32bit_seconds_and_nanoseconds': 'd7ff', 'timestamp_96_before_1970': 'c70cff',
        'int_wide_5_uint16': 'cd0005', 'map_mixed': '82a16101a16293',
    }
    entries = dict((entry.name, entry) for entry in get_format_entries())
    for name, start in expected_starts.items():
        if name not in entries or not entries[name].data.hex().startswith(start):
            failures.append('golden %s does not start with %s' % (name, start))

    # a Python reference of the 1.7e12 envelope: array of 5, uint16 type, uint64 request id, int64 time, bin body
    envelope = encode_envelope(1, 1, 0, 1700000000000, b'\x91\x07')
    if envelope.hex() != '95' + '01' + '01' + '00' + 'cf0000018bcfe56800' + 'c4' + '02' + '9107':
        failures.append('envelope bytes %s' % envelope.hex())
    for name, data in get_protocol_entries():
        value = decode(data)
        if not isinstance(value, list) or len(value) != 5 or not isinstance(value[4], bytes):
            failures.append('envelope %s has the wrong shape' % name)
        else:
            if value[4]:
                decode(value[4])

    # every seed of the corpus is a sized input the fuzzers can load
    for target, files in get_corpus().items():
        for name, data in files.items():
            if len(data) > MAXIMUM_SEED_SIZE + 1:
                failures.append('seed %s/%s has %d bytes' % (target, name, len(data)))

    # a journal record carries the CRC-32/ISO-HDLC of its first four fields, the CRC32 of core/
    if binascii.crc32(b'123456789') & CRC32_MASK != CRC32_CHECK_VALUE:
        failures.append('CRC32 check value mismatch')
    journal = encode_journal_record(1, 2, 3, b'\x04')
    if journal.hex() != '95' + '01' + '02' + '03' + 'c40104' + 'ce' + '%08x' % (
            binascii.crc32(bytes.fromhex('010203c40104')) & CRC32_MASK):
        failures.append('journal record bytes %s' % journal.hex())


def check_files(failures):
    """Check that the writers create the files and leave a second run alone."""
    with tempfile.TemporaryDirectory() as directory:
        format_directory = os.path.join(directory, 'format')
        files = dict(('%s.msgpack' % entry.name, entry.data) for entry in get_format_entries())
        if write_files(format_directory, files) != len(files):
            failures.append('first write did not create every file')
        if write_files(format_directory, files) != 0:
            failures.append('second write changed files')
        for entry in get_format_entries():
            with open(os.path.join(format_directory, entry.name + '.msgpack'), 'rb') as stored:
                if stored.read() != entry.data:
                    failures.append('file %s differs from its entry' % entry.name)
                    break


def check_dump(failures):
    """Check the text of a dump and of the hex dump."""
    dump, error = get_dump(bytes.fromhex('82a16101a16293' + '01cb4004000000000000c0'))
    expected = [
        '0000  82                             fixmap, 2 pairs',
        '0001  a1 61                            fixstr, 1 bytes, "a"',
        '0003  01                               positive fixint 1',
        '0004  a1 62                            fixstr, 1 bytes, "b"',
        '0006  93                               fixarray, 3 elements',
        '0007  01                                 positive fixint 1',
        '0008  cb 40 04 00 00 00 00 00 00         float 64 2.5',
        '0011  c0                                 nil',
        'OK 1 object, 18 bytes',
    ]
    if error is not None or dump.split('\n') != expected:
        failures.append('dump text differs:\n' + dump)

    # a stream of objects is dumped object by object, an empty input and a bomb end with their error
    dump, error = get_dump(b'\x01\xc0')
    expected = ['0000  01' + ' ' * 29 + 'positive fixint 1', '0001  c0' + ' ' * 29 + 'nil', 'OK 2 objects, 2 bytes']
    if error is not None or dump.split('\n') != expected:
        failures.append('dump of a stream differs:\n' + dump)
    for data in (b'', b'\xdd\xff\xff\xff\xff', b'\x01\x92\x01'):
        text, error = get_dump(data)
        if error is None or error.kind != 'TRUNCATED' or not text.endswith('ERROR %s' % error):
            failures.append('dump of %s: %s' % (data.hex(), text))
    if get_hex_dump(b'ABC\x00').split('\n')[0] != '00000000  ' + '41 42 43 00'.ljust(23) + '  ' + ' ' * 23 + '  |ABC.|':
        failures.append('hex dump line: %r' % get_hex_dump(b'ABC\x00').split('\n')[0])
    table = get_first_byte_table().split('\n')
    if table[0] != '0x00..0x7f  positive fixint' or table[-1] != '0xe0..0xff  negative fixint' or len(table) != 37:
        failures.append('first byte table: %d lines' % len(table))


def self_test():
    """Check the encoder and decoder against the specification, return the exit code."""
    failures = []
    check_vectors(failures)
    check_decoder_rules(failures)
    check_round_trip(failures)
    check_golden(failures)
    check_files(failures)
    check_dump(failures)

    # notify the user
    for failure in failures:
        print('self-test failed: %s' % failure)
    if failures:
        return 1
    print('self-test passed')
    return 0


# ---------------------------------------------------------------------------------------------------------------------
# command line


def read_input(name):
    """Return the bytes of a file, - reads standard input."""
    if name == '-':
        return sys.stdin.buffer.read()
    with open(name, 'rb') as source:
        return source.read()


def get_limits(arguments):
    """Return the limits of the command line."""
    return Limits(arguments.max_size, arguments.max_depth, arguments.max_nodes, arguments.max_array,
                  arguments.max_map, arguments.max_str, arguments.max_bin, arguments.max_ext)


def parse_arguments():
    """Parse the command line."""
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument('--self-test', action='store_true', help='run the built-in checks')
    parser.add_argument('--dump', metavar='FILE', help='print the objects of a file with offsets, bytes and meaning')
    parser.add_argument('--dump-hex', metavar='HEX', help='the same for bytes given as hex text, spaces allowed')
    parser.add_argument('--hex', metavar='FILE', help='print a hex dump of a file (the same on every platform)')
    parser.add_argument('--encode', metavar='JSON', help='print the MessagePack of a JSON document as hex')
    parser.add_argument('--binary', action='store_true', help='with --encode: write the raw bytes to standard output')
    parser.add_argument('--first-byte-table', action='store_true', help='print the families of the 256 first bytes')
    parser.add_argument('--golden', metavar='DIRECTORY', help='write the golden files of the format families')
    parser.add_argument('--protocol', metavar='DIRECTORY', help='write the released envelopes')
    parser.add_argument('--corpus', metavar='DIRECTORY', help='write the seed corpus of the fuzz targets')
    parser.add_argument('--repository', metavar='DIRECTORY',
                        help='write golden files, envelopes and corpus below the root of a repository')
    parser.add_argument('--list', action='store_true', help='list the golden files and the corpus')
    for name in ('size', 'depth', 'nodes', 'array', 'map', 'str', 'bin', 'ext'):
        parser.add_argument('--max-%s' % name, type=int, default=NO_LIMIT,
                            help='limit of the decoder for --dump (default %d, none)' % NO_LIMIT)
    return parser, parser.parse_args()


def main():
    """Run the mode of the command line, a file that cannot be read or text that is no hex or JSON is exit code 1."""
    parser, arguments = parse_arguments()
    if arguments.self_test:
        return self_test()
    try:
        return run_modes(parser, arguments)
    except (OSError, ValueError) as error:
        print('msgpack_reference: %s' % error, file=sys.stderr)
        return 1


def run_modes(parser, arguments):
    """Run every mode the command line names, return the exit code."""
    handled = False
    result = 0
    if arguments.dump is not None or arguments.dump_hex is not None:
        handled = True
        data = read_input(arguments.dump) if arguments.dump is not None else bytes.fromhex(
            arguments.dump_hex.replace(' ', ''))
        text, error = get_dump(data, get_limits(arguments))
        print(text)
        result = 0 if error is None else 1
    if arguments.hex is not None:
        handled = True
        print(get_hex_dump(read_input(arguments.hex)))
    if arguments.encode is not None:
        handled = True
        data = encode(json.loads(arguments.encode))
        if arguments.binary:
            sys.stdout.buffer.write(data)
        else:
            print(get_hex_text(data))
    if arguments.first_byte_table:
        handled = True
        print(get_first_byte_table())
    if arguments.list:
        handled = True
        print_list()
    if arguments.golden is not None:
        handled = True
        write_golden(arguments.golden)
    if arguments.protocol is not None:
        handled = True
        write_protocol(arguments.protocol)
    if arguments.corpus is not None:
        handled = True
        write_corpus(arguments.corpus)
    if arguments.repository is not None:
        handled = True
        write_golden(os.path.join(arguments.repository, 'tests', 'test_data', 'format'))
        write_protocol(os.path.join(arguments.repository, 'tests', 'test_data', 'protocol'))
        write_corpus(os.path.join(arguments.repository, 'fuzz', 'corpus'))

    # nothing to do
    if not handled:
        parser.print_help()
        return 2
    return result


if __name__ == '__main__':
    sys.exit(main())
