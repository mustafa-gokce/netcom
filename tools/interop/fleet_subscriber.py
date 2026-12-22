"""Subscribe to the fleetscope telemetry with pyzmq and pip msgpack, the client of another language.

    build/venv/bin/python tools/interop/fleet_subscriber.py tcp://127.0.0.1:5562 site1.

The first argument is the public XPUB of netcom_fleet_proxy or the last value cache, the second the topic prefix.
The packages of requirements.txt are installed once in a venv (see README.md). The script decodes every message of the
prefix with pip msgpack alone: the topic frame, the envelope array [version, type, request id, sent time, body] and the
body of a SAMPLE as [sensor kind, sample time as timestamp extension -1, value, quality flags]. It prints one line per
sample, topic, time, value and flags, counts the gaps of every topic from the request id, which is the sequence of the
topic, and prints the counts when it stops: after --count samples, after --seconds, or on Ctrl-C.
An envelope of another message type or a body it does not read is counted as skipped, never an error.
The exit code is 0 when it received at least one sample, 1 when none arrived or the pip packages are missing.
"""

import argparse
import datetime
import sys
import time

# the pip packages of requirements.txt, main reports when they are missing
try:
    import msgpack
    import zmq
    MISSING_PACKAGE = None
except ImportError as error:
    MISSING_PACKAGE = str(error)

# message type of a SAMPLE envelope, FleetMessageType::SAMPLE of apps/fleet/include/FleetDefinitions.h
SAMPLE_MESSAGE_TYPE = 0x0301

# envelope version that the script reads
ENVELOPE_VERSION = 1

# fields of an envelope and of a sample, Definitions::ENVELOPE_FIELD_COUNT and FleetDefinitions::SAMPLE_FIELD_COUNT
ENVELOPE_FIELD_COUNT = 5
SAMPLE_FIELD_COUNT = 4

# limits of the decoder, the default message limits of CMakeLists.txt, so a hostile peer can not make it allocate more
MAXIMUM_MESSAGE_SIZE = 65536
MAXIMUM_STRING_SIZE = 4096
MAXIMUM_BINARY_SIZE = 61440
MAXIMUM_ARRAY_SIZE = 4096
MAXIMUM_MAP_SIZE = 64
MAXIMUM_EXTENSION_SIZE = 16

# factor of the integer encoding of every sensor kind, FleetDefinitions::getSensorProperties, a float needs none
SENSOR_SCALES = {
    1: ('temp', 100.0),
    2: ('hum', 100.0),
    3: ('pres', 1.0),
    4: ('volt', 1000.0),
    5: ('energy', 1.0),
    6: ('vib', 1.0),
    7: ('batt', 10.0),
    8: ('rssi', 1.0),
}

# longest wait of one poll in milliseconds, so Ctrl-C and --seconds are noticed in time
POLL_PERIOD_MSEC = 100


class SequenceTracker:
    """Track the sequence of every topic like netcom's SequenceTracker: gaps, duplicates and restarts."""

    def __init__(self):
        self.expected_sequences = {}
        self.gap_counts = {}
        self.duplicate_count = 0
        self.restart_count = 0

    def track(self, topic, sequence):
        """Return False for a duplicate that must be dropped, count the missing sequences of a gap."""
        expected = self.expected_sequences.get(topic)

        # the first message of a topic sets the expectation, the expected one moves it on
        if expected is None or sequence == expected:
            self.expected_sequences[topic] = sequence + 1
            return True

        # a later message counts the missing ones and moves the expectation past itself
        if sequence > expected:
            self.gap_counts[topic] = self.gap_counts.get(topic, 0) + sequence - expected
            self.expected_sequences[topic] = sequence + 1
            return True

        # sequence 1 after sequence 2 or later is a restarted publisher, a repeat of the first message is a duplicate
        if sequence == 1 and expected > 2:
            self.expected_sequences[topic] = sequence + 1
            self.restart_count += 1
            return True
        self.duplicate_count += 1
        return False

    def get_gap_count(self):
        """Return the missing sequences of every topic together."""
        return sum(self.gap_counts.values())


def unpack(data):
    """Return the value of MessagePack bytes within the limits of netcom, raise ValueError when they do not decode."""
    try:
        return msgpack.unpackb(data, raw=False, strict_map_key=True, max_str_len=MAXIMUM_STRING_SIZE,
                               max_bin_len=MAXIMUM_BINARY_SIZE, max_array_len=MAXIMUM_ARRAY_SIZE,
                               max_map_len=MAXIMUM_MAP_SIZE, max_ext_len=MAXIMUM_EXTENSION_SIZE)
    except (msgpack.UnpackException, ValueError, TypeError) as error:
        raise ValueError(str(error)) from error


def read_envelope(data):
    """Return the message type, the request id and the body of an envelope, raise ValueError for anything else."""
    envelope = unpack(data)
    if not isinstance(envelope, list) or len(envelope) != ENVELOPE_FIELD_COUNT:
        raise ValueError('the envelope is no array of %d fields' % ENVELOPE_FIELD_COUNT)
    version, message_type, request_id, sent_time, body = envelope
    if version != ENVELOPE_VERSION or not isinstance(message_type, int) or not isinstance(request_id, int) \
            or not isinstance(sent_time, int) or not isinstance(body, bytes):
        raise ValueError('the envelope fields have the wrong types or version %r' % (version,))
    if request_id < 1:
        raise ValueError('the request id of a publication is a sequence from 1')
    return message_type, request_id, body


def read_sample(body):
    """Return the sensor name, the sample time, the value and the flags of a SAMPLE body, raise ValueError otherwise."""
    sample = unpack(body)
    if not isinstance(sample, list) or len(sample) != SAMPLE_FIELD_COUNT:
        raise ValueError('the sample is no array of %d fields' % SAMPLE_FIELD_COUNT)
    sensor_kind, sample_time, value, quality_flags = sample

    # an unknown sensor kind is skipped, as the C++ decoders do
    if sensor_kind not in SENSOR_SCALES:
        raise ValueError('the sensor kind %r is unknown' % (sensor_kind,))
    sensor_name, scale = SENSOR_SCALES[sensor_kind]
    if not isinstance(sample_time, msgpack.Timestamp) or not isinstance(quality_flags, int):
        raise ValueError('the sample time is no timestamp or the flags are no integer')

    # the value is a float or an integer scaled by the factor of its kind
    if isinstance(value, bool) or not isinstance(value, (int, float)):
        raise ValueError('the value is no number')
    if isinstance(value, int):
        value = value / scale
    return sensor_name, sample_time, value, quality_flags


def get_time_text(sample_time):
    """Return a timestamp as UTC text with milliseconds."""
    seconds = sample_time.seconds + sample_time.nanoseconds / 1e9
    try:
        moment = datetime.datetime.fromtimestamp(seconds, tz=datetime.timezone.utc)
    except (OverflowError, OSError, ValueError):
        return '%d.%09ds' % (sample_time.seconds, sample_time.nanoseconds)
    return moment.strftime('%Y-%m-%dT%H:%M:%S.') + '%03dZ' % (moment.microsecond // 1000)


def print_counts(sample_count, skipped_count, sequence_tracker):
    """Print the counts of the run, the gaps of every topic that missed messages included."""
    print('samples: %d' % sample_count)
    print('skipped: %d' % skipped_count)
    print('gaps: %d' % sequence_tracker.get_gap_count())
    print('duplicates: %d' % sequence_tracker.duplicate_count)
    print('restarts: %d' % sequence_tracker.restart_count)
    for topic in sorted(sequence_tracker.gap_counts):
        print('gaps %s: %d' % (topic, sequence_tracker.gap_counts[topic]))


def receive(socket, arguments):
    """Receive and print the samples until a limit or Ctrl-C, return the sample count, the skipped count and the tracker."""
    sequence_tracker = SequenceTracker()
    sample_count = 0
    skipped_count = 0
    poller = zmq.Poller()
    poller.register(socket, zmq.POLLIN)
    deadline = time.monotonic() + arguments.seconds if arguments.seconds > 0 else None
    try:
        while arguments.count <= 0 or sample_count < arguments.count:
            # the time must not be over
            if deadline is not None and time.monotonic() >= deadline:
                break
            if not poller.poll(POLL_PERIOD_MSEC):
                continue

            # a publication is a topic frame and an envelope frame
            frames = socket.recv_multipart(zmq.NOBLOCK)
            if len(frames) != 2:
                skipped_count += 1
                continue
            topic = frames[0].decode('utf-8', errors='replace')
            try:
                message_type, sequence, body = read_envelope(frames[1])
            except ValueError:
                skipped_count += 1
                continue

            # the request id is the sequence of the topic, a duplicate is dropped
            if not sequence_tracker.track(topic, sequence):
                continue

            # only a sample that reads is printed, anything else is counted
            if message_type != SAMPLE_MESSAGE_TYPE:
                skipped_count += 1
                continue
            try:
                sensor_name, sample_time, value, quality_flags = read_sample(body)
            except ValueError:
                skipped_count += 1
                continue
            sample_count += 1
            print('%s %s %s %r flags 0x%02x' % (topic, get_time_text(sample_time), sensor_name, value, quality_flags),
                  flush=True)
    except KeyboardInterrupt:
        pass
    return sample_count, skipped_count, sequence_tracker


def main():
    """Subscribe, print the samples and the counts, return 0 when a sample arrived."""
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument('endpoint', help='public XPUB of the proxy or of the last value cache, such as '
                                         'tcp://127.0.0.1:5562')
    parser.add_argument('prefix', nargs='?', default='', help='topic prefix of the subscription, such as site1.')
    parser.add_argument('--count', type=int, default=0, help='samples after which the script stops, 0 for no limit')
    parser.add_argument('--seconds', type=float, default=0.0, help='seconds after which the script stops, 0 for no '
                                                                  'limit')
    arguments = parser.parse_args()

    # the pip packages must be installed
    if MISSING_PACKAGE is not None:
        print('fleet_subscriber: %s, install tools/interop/requirements.txt in a venv' % MISSING_PACKAGE,
              file=sys.stderr)
        return 1

    # the SUB connects and subscribes, nothing lingers on close and a frame above the limit drops the connection
    context = zmq.Context()
    socket = context.socket(zmq.SUB)
    socket.setsockopt(zmq.LINGER, 0)
    socket.setsockopt(zmq.MAXMSGSIZE, MAXIMUM_MESSAGE_SIZE)
    try:
        socket.connect(arguments.endpoint)
        socket.setsockopt(zmq.SUBSCRIBE, arguments.prefix.encode('utf-8'))
        sample_count, skipped_count, sequence_tracker = receive(socket, arguments)
    except zmq.ZMQError as error:
        print('fleet_subscriber: %s: %s' % (arguments.endpoint, error), file=sys.stderr)
        return 1
    finally:
        socket.close()
        context.term()

    # the counts of the run, a run without a sample failed
    print_counts(sample_count, skipped_count, sequence_tracker)
    return 0 if sample_count > 0 else 1


if __name__ == '__main__':
    sys.exit(main())
