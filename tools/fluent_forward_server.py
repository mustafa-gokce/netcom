"""Receive the audit records that netcom_ledger_forwarder ships, as Fluentd's in_forward does, and check their chain.

    python3 tools/fluent_forward_server.py [--listen HOST:PORT] [--output FILE] [--summary FILE] [--drop-acks N]
    python3 tools/fluent_forward_server.py --check FILE [--records N]
    python3 tools/fluent_forward_server.py --golden DIRECTORY      (tests/test_data/fluent/*.msgpack)
    python3 tools/fluent_forward_server.py --self-test

The server speaks the Forward protocol v1 of Fluentd over TCP: it reads one MessagePack object after the other and
takes the four forms, Message [tag, time, record, option], Forward [tag, [[time, record], ...], option],
PackedForward [tag, entries as bin, option] and CompressedPackedForward (the bin is a gzip member, the option holds
"compressed": "gzip"). A time is an integer or the EventTime extension 0: seconds and nanoseconds as big-endian 32-bit
numbers. Every record {shard, sequence, entry, hash} is checked against the chain of its shard, the hash is
BLAKE2b-256 of the hash before it and the entry bytes, the first record of a shard follows 32 zero bytes. A record
with a sequence that was received before is a duplicate and is dropped, so every record is kept once.

The kept records are appended to --output as JSON lines and read again at the start, so a restarted server continues
the chains and still drops the duplicates. The option {"chunk": ID} of a message is answered with {"ack": ID} once
its records are written; a message with a record that does not follow the chain is refused and gets no ack, so its
sender keeps it. --drop-acks N leaves the first N acks of the run unanswered, as a lost ack would.
It prints "Started FluentForward on tcp://HOST:PORT" (port 0 picks a free one) and, at a stop, one summary line;
--summary FILE holds that line after every message, so it survives a kill as well.
--check reads an output file, computes the hash of every record again and tells whether every shard holds the
sequences 1..n once with an intact chain.
It uses the standard library and tools/msgpack_reference.py only and runs on Linux and Windows. The exit code is 1
for a failed check or self-test, 64 for a wrong command line.
"""

import argparse
import gzip
import hashlib
import json
import os
import selectors
import signal
import socket
import struct
import sys
import tempfile
import zlib

# the reference tools are next to this one, they share no code with msgpack-c
TOOLS_DIRECTORY = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, TOOLS_DIRECTORY)

import ledger_reference  # noqa: E402
import msgpack_reference as reference  # noqa: E402

# directory of the golden files below the root of a repository
GOLDEN_SUBDIRECTORY = os.path.join('tests', 'test_data', 'fluent')

# the Forward protocol: EventTime is the extension 0 of eight bytes
EVENT_TIME_TYPE = 0
EVENT_TIME_SIZE = 8

# the chain of apps/ledger AuditChain: BLAKE2b-256 over the hash before and the entry, 32 zero bytes before the first
HASH_SIZE = 32
GENESIS_HASH = bytes(HASH_SIZE)

# the chunk id of FluentForward::getChunkId: hex digits of the first 16 bytes of the hash of the record hashes
CHUNK_ID_SIZE = 16

# the records of the golden files, tag and time like netcom_ledger_forwarder's defaults
TAG = 'ledger.audit'
SEQUENCE_FIELD = 1

# most bytes that one message may hold before the connection is closed, and the largest gunzipped entries
MAXIMUM_MESSAGE_SIZE = 8 * 1024 * 1024
MAXIMUM_INFLATED_SIZE = 64 * 1024 * 1024

# window bits of zlib for a gzip member
GZIP_WINDOW_BITS = 31


class ForwardError(Exception):
    """A message that is no Forward protocol message of audit records."""


def get_record_hash(previous_hash, entry):
    """Return the hash of a record: BLAKE2b-256 of the hash before it and its entry bytes."""
    return hashlib.blake2b(previous_hash + entry, digest_size=HASH_SIZE).digest()


def get_chunk_id(record_hashes):
    """Return the chunk id of records: the upper-case hex of the first 16 bytes of the hash of their hashes."""
    return hashlib.blake2b(b''.join(record_hashes), digest_size=HASH_SIZE).digest()[:CHUNK_ID_SIZE].hex().upper()


def get_event_time(milliseconds):
    """Return the EventTime extension of a wall time in milliseconds."""
    return reference.Ext(EVENT_TIME_TYPE, struct.pack('>II', milliseconds // 1000, (milliseconds % 1000) * 1000000))


def get_record(shard, sequence, entry, record_hash):
    """Return the record map in the key order of FluentForward."""
    return reference.Map([('shard', shard), ('sequence', sequence), ('entry', entry), ('hash', record_hash)])


def get_entry_bytes(time, record):
    """Return the bytes of one entry [time, record] of the packed forms."""
    return reference.encode([time, record])


def gzip_member(data):
    """Return one gzip member with a zero time, so the same data gives the same bytes."""
    return gzip.compress(data, mtime=0)


def encode_forward(mode, tag, events, chunk_id):
    """Return a message of one of the four forms, events are (milliseconds, record)."""
    option = reference.Map([('chunk', chunk_id)])
    if mode == 'message':
        milliseconds, record = events[0]
        return reference.encode([tag, get_event_time(milliseconds), record, option])
    option = reference.Map([('size', len(events)), ('chunk', chunk_id)])
    if mode == 'forward':
        return reference.encode([tag, [[get_event_time(milliseconds), record] for milliseconds, record in events],
                                 option])
    entries = b''.join(get_entry_bytes(get_event_time(milliseconds), record) for milliseconds, record in events)
    if mode == 'compressed':
        option.append(('compressed', 'gzip'))
        entries = gzip_member(entries)
    return reference.encode([tag, entries, option])


def get_sample_records(count=2, shard='shard-0', previous_hash=GENESIS_HASH):
    """Return (milliseconds, record) of a chain of audit entries of ledger_reference with the sequences 1..count."""
    events = []
    for sequence in range(1, count + 1):
        kind = ledger_reference.KIND_OPEN if sequence == 1 else ledger_reference.KIND_TRANSFER
        postings = [['@external:EUR', -10000], ['alice-main', 10000]] if sequence == 1 else \
            [['alice-main', -2500], ['bob-main', 2500]]
        fields = ledger_reference.audit_entry(kind, 'alice-main', 10000 if sequence == 1 else 2500, b'', postings,
                                              'alice' if sequence == 1 else '')
        fields[0] = shard
        fields[SEQUENCE_FIELD] = sequence
        entry = reference.encode(fields)
        record_hash = get_record_hash(previous_hash, entry)
        previous_hash = record_hash
        events.append((ledger_reference.WALL_TIME, get_record(shard, sequence, entry, record_hash)))
    return events


def get_comparable_form(data):
    """Return the bytes of a golden file, a compressed form inflated: the gzip header differs between zlib builds."""
    message = reference.decode(data)
    if isinstance(message, list) and len(message) == 3 and isinstance(message[2], dict) \
            and message[2].get('compressed') == 'gzip':
        return [message[0], gzip.decompress(message[1]), message[2]]
    return data


def get_golden_entries():
    """Return the golden files as (file name, bytes): the two audit records, the four forms and the ack."""
    events = get_sample_records()
    hashes = [record[3][1] for _, record in events]
    chunk_id = get_chunk_id(hashes)
    files = [('audit_record_%d.msgpack' % (index + 1), reference.encode([record[2][1], record[3][1]]))
             for index, (_, record) in enumerate(events)]
    files.append(('message.msgpack', encode_forward('message', TAG, events[:1], get_chunk_id(hashes[:1]))))
    files.append(('forward.msgpack', encode_forward('forward', TAG, events, chunk_id)))
    files.append(('packed_forward.msgpack', encode_forward('packed', TAG, events, chunk_id)))
    files.append(('compressed_packed_forward.msgpack', encode_forward('compressed', TAG, events, chunk_id)))
    files.append(('ack.msgpack', reference.encode({'ack': chunk_id})))
    return files


# ---------------------------------------------------------------------------------------------------------------------
# receiver


def read_time(value):
    """Return the time of an entry as (seconds, nanoseconds): an integer or the EventTime extension."""
    if isinstance(value, int) and not isinstance(value, bool):
        return value, 0
    if isinstance(value, reference.Ext) and value.type == EVENT_TIME_TYPE and len(value.data) == EVENT_TIME_SIZE:
        return struct.unpack('>II', value.data)
    raise ForwardError('time is neither an integer nor an EventTime')


def get_fields(value):
    """Return the fields of a decoded map by their text keys, another key names no field."""
    if isinstance(value, dict):
        return value
    if isinstance(value, reference.Map):
        return {key: item for key, item in value if isinstance(key, str)}
    raise ForwardError('a map is expected')


def gunzip(data):
    """Return the content of gzip members, one above the limit is refused before the rest of it is inflated."""
    content = b''
    while data:
        member = zlib.decompressobj(wbits=GZIP_WINDOW_BITS)
        try:
            content += member.decompress(data, MAXIMUM_INFLATED_SIZE + 1 - len(content))
        except zlib.error as error:
            raise ForwardError('the entries are no gzip member: %s' % error)
        if len(content) > MAXIMUM_INFLATED_SIZE:
            raise ForwardError('the gunzipped entries are too large')
        if not member.eof:
            raise ForwardError('the gzip member is cut short')
        data = member.unused_data
    return content


def read_entries(message):
    """Return the mode, the entries as [(time, record)] and the option of one decoded message."""
    if not isinstance(message, list) or len(message) not in (2, 3, 4) or not isinstance(message[0], str):
        raise ForwardError('a message is an array that starts with its tag')
    second = message[1]
    if isinstance(second, list):
        option = get_fields(message[2]) if len(message) > 2 else {}
        return 'forward', [(entry[0], entry[1]) for entry in second if isinstance(entry, list) and len(entry) == 2], \
            option
    if isinstance(second, bytes):
        option = get_fields(message[2]) if len(message) > 2 else {}
        entries = second
        mode = 'packed'
        if option.get('compressed') == 'gzip':
            mode = 'compressed'
            entries = gunzip(entries)
        result = []
        offset = 0
        while offset < len(entries):
            try:
                entry, offset = reference.decode_prefix(entries, offset)
            except reference.DecodeError as error:
                raise ForwardError('the packed entries do not decode: %s' % error)
            if not isinstance(entry, list) or len(entry) != 2:
                raise ForwardError('a packed entry is no [time, record]')
            result.append((entry[0], entry[1]))
        return mode, result, option
    if len(message) < 3:
        raise ForwardError('a Message holds a time and a record')
    option = get_fields(message[3]) if len(message) > 3 else {}
    return 'message', [(message[1], message[2])], option


class Receiver:
    """The chains of the shards, the counters and the output file of the kept records."""

    def __init__(self, output_path=None, drop_acks=0, summary_path=None):
        self.output_path = output_path
        self.summary_path = summary_path
        self.drop_acks = drop_acks
        self.heads = {}
        self.counters = dict.fromkeys(('messages', 'received', 'duplicates', 'broken', 'gaps', 'acked',
                                       'dropped', 'refused'), 0)
        self.modes = {}
        self.output = None
        if output_path:
            self.load()
            self.output = open(output_path, 'a', encoding='ascii')

    def load(self):
        """Read the kept records of an earlier run, the last line of every shard is its head."""
        if not os.path.exists(self.output_path):
            return
        with open(self.output_path, encoding='ascii') as lines:
            for line in lines:
                if line.strip():
                    item = json.loads(line)
                    self.heads[item['shard']] = (item['sequence'], bytes.fromhex(item['hash']))

    def close(self):
        """Close the output file."""
        if self.output is not None:
            self.output.close()
            self.output = None

    def take_record(self, time, record):
        """Check one record against the chain of its shard and keep it once, return False for one that does not fit."""
        fields = get_fields(record)
        shard, sequence = fields.get('shard'), fields.get('sequence')
        entry, record_hash = fields.get('entry'), fields.get('hash')
        if not isinstance(shard, str) or not isinstance(sequence, int) or not isinstance(entry, bytes) \
                or not isinstance(record_hash, bytes):
            raise ForwardError('a record holds shard, sequence, entry and hash')
        seconds, nanoseconds = read_time(time)
        head_sequence, head_hash = self.heads.get(shard, (0, GENESIS_HASH))
        if sequence <= head_sequence:
            self.counters['duplicates'] += 1
            return True
        if sequence != head_sequence + 1:
            self.counters['gaps'] += 1
            return False
        try:
            entry_fields = reference.decode(entry)
        except reference.DecodeError as error:
            raise ForwardError('an entry does not decode: %s' % error)
        if not isinstance(entry_fields, list) or len(entry_fields) <= SEQUENCE_FIELD \
                or entry_fields[0] != shard or entry_fields[SEQUENCE_FIELD] != sequence \
                or get_record_hash(head_hash, entry) != record_hash:
            self.counters['broken'] += 1
            return False
        self.heads[shard] = (sequence, record_hash)
        self.counters['received'] += 1
        if self.output is not None:
            self.output.write(json.dumps({'shard': shard, 'sequence': sequence, 'entry': entry.hex(),
                                          'hash': record_hash.hex(), 'time': [seconds, nanoseconds]}) + '\n')
        return True

    def take_message(self, message):
        """Take the records of one decoded message and return the ack bytes, or None for no ack."""
        mode, entries, option = read_entries(message)
        self.counters['messages'] += 1
        self.modes[mode] = self.modes.get(mode, 0) + 1
        kept = [self.take_record(time, record) for time, record in entries]
        if 'size' in option and option['size'] != len(entries):
            raise ForwardError('the option size %r does not match %d entries' % (option['size'], len(entries)))
        if self.output is not None:
            self.output.flush()
        chunk = option.get('chunk')
        ack = None
        if not all(kept):
            self.counters['refused'] += 1
        elif isinstance(chunk, str) and self.drop_acks > 0:
            self.drop_acks -= 1
            self.counters['dropped'] += 1
        elif isinstance(chunk, str):
            self.counters['acked'] += 1
            ack = reference.encode({'ack': chunk})
        if self.summary_path:
            with open(self.summary_path, 'w', encoding='ascii') as summary:
                summary.write(self.get_summary() + '\n')
        return ack

    def get_summary(self):
        """Return the summary line."""
        return 'summary ' + ' '.join('%s=%d' % item for item in self.counters.items())


class Connection:
    """The bytes of one TCP connection that wait for the end of their message."""

    def __init__(self, connection):
        self.connection = connection
        self.buffer = b''

    def feed(self, data, receiver):
        """Add bytes and take every complete message, return the ack bytes to send."""
        self.buffer += data
        answer = b''
        while self.buffer:
            try:
                message, offset = reference.decode_prefix(self.buffer)
            except reference.DecodeError as error:
                if error.kind == 'TRUNCATED' and len(self.buffer) < MAXIMUM_MESSAGE_SIZE:
                    break
                raise ForwardError(str(error))
            self.buffer = self.buffer[offset:]
            ack = receiver.take_message(message)
            if ack is not None:
                answer += ack
        return answer


def parse_listen(text):
    """Return (host, port) of HOST:PORT."""
    host, _, port = text.rpartition(':')
    if not host or not port.isdigit():
        raise argparse.ArgumentTypeError('expected HOST:PORT, got %s' % text)
    return host, int(port)


def serve(listen, receiver):
    """Accept connections and take their messages until SIGINT or SIGTERM."""
    listener = socket.socket(socket.AF_INET, socket.SOCK_STREAM)
    listener.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
    listener.bind(listen)
    listener.listen(8)
    listener.setblocking(False)
    host, port = listener.getsockname()
    print('Started FluentForward on tcp://%s:%d' % (host, port), flush=True)
    selector = selectors.DefaultSelector()
    selector.register(listener, selectors.EVENT_READ, None)
    stopping = []
    signal.signal(signal.SIGINT, lambda number, frame: stopping.append(number))
    signal.signal(signal.SIGTERM, lambda number, frame: stopping.append(number))
    while not stopping:
        for key, _ in selector.select(timeout=0.2):
            if key.data is None:
                connection, _ = listener.accept()
                connection.setblocking(True)
                selector.register(connection, selectors.EVENT_READ, Connection(connection))
                continue
            state = key.data
            try:
                data = state.connection.recv(65536)
                answer = state.feed(data, receiver) if data else None
                if answer:
                    state.connection.sendall(answer)
            except (OSError, ForwardError) as error:
                print('fluent_forward_server: %s, the connection is closed' % error, file=sys.stderr, flush=True)
                data = None
            if not data:
                selector.unregister(state.connection)
                state.connection.close()
    for key in list(selector.get_map().values()):
        key.fileobj.close()
    receiver.close()
    print(receiver.get_summary(), flush=True)


def check_output(path, records):
    """Check that every shard of an output file holds 1..n once with an intact chain, return the exit code."""
    heads = {}
    count = 0
    with open(path, encoding='ascii') as lines:
        for number, line in enumerate(lines, 1):
            item = json.loads(line)
            sequence, previous_hash = heads.get(item['shard'], (0, GENESIS_HASH))
            if item['sequence'] != sequence + 1:
                print('check failed: line %d holds sequence %d of %s after %d' % (number, item['sequence'],
                                                                                  item['shard'], sequence))
                return 1
            record_hash = get_record_hash(previous_hash, bytes.fromhex(item['entry']))
            if record_hash.hex() != item['hash']:
                print('check failed: line %d does not follow the chain of %s' % (number, item['shard']))
                return 1
            heads[item['shard']] = (item['sequence'], record_hash)
            count += 1
    if records is not None and count != records:
        print('check failed: %d records instead of %d' % (count, records))
        return 1
    print('checked %d records of %d shards: each one once, in sequence, chain intact' % (count, len(heads)))
    return 0


# ---------------------------------------------------------------------------------------------------------------------
# self-test and golden files


def self_test():
    """Check the four forms, the chain check, the duplicates, the dropped acks and the golden files."""
    failures = []

    def check(name, actual, expected):
        if actual != expected:
            failures.append('%s: %r instead of %r' % (name, actual, expected))

    # EventTime and the chunk id against bytes typed from the protocol and from BLAKE2b
    check('event time', reference.encode(get_event_time(1700000000123)),
          bytes.fromhex('d7006553f1000754d4c0'))
    check('chunk id of nothing', get_chunk_id([]), hashlib.blake2b(b'', digest_size=32).hexdigest()[:32].upper())

    # every form of the same records is received once, the second copy is a duplicate
    events = get_sample_records(3)
    hashes = [record[3][1] for _, record in events]
    for mode in ('message', 'forward', 'packed', 'compressed'):
        directory = tempfile.mkdtemp()
        path = os.path.join(directory, 'received.jsonl')
        receiver = Receiver(path)
        chunks = [events[index:index + 1] for index in range(3)] if mode == 'message' else [events]
        stream = b''.join(encode_forward(mode, TAG, chunk, get_chunk_id([r[3][1] for _, r in chunk]))
                          for chunk in chunks)
        connection = Connection(None)
        answer = connection.feed(stream[:7], receiver) + connection.feed(stream[7:], receiver)
        check('%s acks' % mode, answer, b''.join(reference.encode({'ack': get_chunk_id([r[3][1] for _, r in c])})
                                                 for c in chunks))
        connection.feed(stream, receiver)
        check('%s received' % mode, receiver.counters['received'], 3)
        check('%s duplicates' % mode, receiver.counters['duplicates'], 3)
        receiver.close()
        restarted = Receiver(path)
        restarted.take_message(reference.decode(encode_forward('forward', TAG, events, get_chunk_id(hashes))))
        check('%s duplicates after a restart' % mode, restarted.counters['duplicates'], 3)
        restarted.close()
        check('%s output' % mode, check_output(path, 3), 0)

        # one changed digit of an entry breaks the chain of the file
        with open(path, encoding='ascii') as lines:
            text = lines.read()
        start = text.index('"entry": "') + len('"entry": "')
        with open(path, 'w', encoding='ascii') as lines:
            lines.write(text[:start + 1] + ('0' if text[start + 1] != '0' else '1') + text[start + 2:])
        check('%s changed output' % mode, check_output(path, 3), 1)
        os.remove(path)
        os.rmdir(directory)

    def take(receiver, events):
        """Return the ack of one message of the events."""
        return receiver.take_message(reference.decode(encode_forward('forward', TAG, events, 'A')))

    # a dropped ack, a broken chain and a gap
    receiver = Receiver(drop_acks=1)
    check('dropped ack', take(receiver, events[:1]), None)
    check('ack after the drop', take(receiver, events[:1]), reference.encode({'ack': 'A'}))
    broken = (events[1][0], get_record('shard-0', 2, events[1][1][2][1], bytes(HASH_SIZE)))
    check('ack of a broken chain', take(receiver, [broken]), None)
    check('broken chain', receiver.counters['broken'], 1)
    check('ack of a gap', take(receiver, events[2:]), None)
    check('gap', receiver.counters['gaps'], 1)
    check('refused messages', receiver.counters['refused'], 2)
    check('ack of the missing record', take(receiver, events[1:]), reference.encode({'ack': 'A'}))

    # messages that end their connection and not the server
    damaged = bytearray(gzip_member(b'\x90' * 1000))
    damaged[10] = 0xFF
    bad_entry = (events[0][0], get_record('shard-1', 1, b'\xc1', bytes(HASH_SIZE)))
    bad_messages = [
        ('a cut packed entry', ['tag', b'\x92\x01']),
        ('a damaged gzip member', ['tag', bytes(damaged), {'compressed': 'gzip'}]),
        ('a cut gzip member', ['tag', gzip_member(b'\x90' * 1000)[:-1], {'compressed': 'gzip'}]),
        ('a gzip member above the limit',
         ['tag', gzip_member(bytes(MAXIMUM_INFLATED_SIZE + 1)), {'compressed': 'gzip'}]),
        ('an entry that does not decode', ['tag', [[get_event_time(bad_entry[0]), bad_entry[1]]]]),
        ('an array as a key of a record', ['tag', [[1, reference.Map([([1], 2)])]]]),
    ]
    for name, bad_message in bad_messages:
        try:
            receiver.take_message(bad_message)
            failures.append('%s was taken' % name)
        except ForwardError:
            pass

    # the golden files of the repository match the generated bytes
    directory = os.path.join(os.path.dirname(TOOLS_DIRECTORY), GOLDEN_SUBDIRECTORY)
    for name, data in get_golden_entries():
        path = os.path.join(directory, name)
        if not os.path.exists(path):
            failures.append('%s is missing, write it with --golden' % path)
            continue
        with open(path, 'rb') as stored:
            if get_comparable_form(stored.read()) != get_comparable_form(data):
                failures.append('%s differs from the generated bytes' % path)

    for failure in failures:
        print('self-test failed: %s' % failure)
    if failures:
        return 1
    print('self-test passed')
    return 0


def main():
    """Parse the command line and run the mode, return the exit code."""
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument('--listen', type=parse_listen, default=('127.0.0.1', 24224),
                        help='HOST:PORT to listen on, port 0 picks a free one (default 127.0.0.1:24224)')
    parser.add_argument('--output', metavar='FILE', help='JSON lines of the kept records, read again at the start')
    parser.add_argument('--summary', metavar='FILE', help='the summary line, written again after every message')
    parser.add_argument('--drop-acks', metavar='N', type=int, default=0, help='leave the first N acks unanswered')
    parser.add_argument('--check', metavar='FILE', help='check an output file and exit')
    parser.add_argument('--records', metavar='N', type=int, help='with --check: the number of records expected')
    parser.add_argument('--golden', metavar='DIRECTORY', help='write the golden files of the four forms')
    parser.add_argument('--self-test', action='store_true', help='run the built-in checks')
    try:
        arguments = parser.parse_args()
    except SystemExit as exit_request:
        return 0 if exit_request.code == 0 else 64
    if arguments.self_test:
        return self_test()
    if arguments.check:
        return check_output(arguments.check, arguments.records)
    if arguments.golden:
        files = dict(get_golden_entries())
        changed = reference.write_files(arguments.golden, files)
        print('%s: %d files, %d written' % (arguments.golden, len(files), changed))
        return 0
    receiver = Receiver(arguments.output, max(arguments.drop_acks, 0), arguments.summary)
    try:
        serve(arguments.listen, receiver)
    except OSError as error:
        print('fluent_forward_server: %s' % error, file=sys.stderr)
        return 1
    return 0


if __name__ == '__main__':
    sys.exit(main())
