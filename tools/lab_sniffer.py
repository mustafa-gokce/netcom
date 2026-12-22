"""Print the IPv4 headers that a device of the multicast lab sends: ToS, TTL, IGMP, TCP, UDP and PGM, one per line.

    python3 tools/lab_sniffer.py [--device NAME] [--seconds N] [--count N] [--pgm-port PORT] [--both-directions]
    python3 tools/lab_sniffer.py --self-test

The sniffer opens an AF_PACKET socket of the standard library on one device and decodes every IPv4 packet. It needs
CAP_NET_RAW, which the root of the user and network namespace of tools/multicast_lab.sh has over its own devices; run
it as tools/multicast_lab.sh sniff DEVICE -- COMMAND. tcpdump does not work there: it cannot drop its privileges to its
own user inside the namespace. Linux only.

Every line starts with the protocol, the addresses, the ToS byte with its DSCP and the TTL:

    IGMP 0.0.0.0 -> 224.0.0.22 tos 0xC0 (DSCP 48) ttl 1 IGMP type 0x22 v3 report: 239.192.20.1 join
    TCP 127.0.0.1 -> 127.0.0.1 tos 0xB8 (DSCP 46) ttl 64 ports 39274 -> 5554 flags PSH,ACK bytes 10
    UDP 127.0.0.1 -> 239.192.20.1 tos 0x00 (DSCP 0) ttl 3 ports 40001 -> 5540 bytes 21
    PGM 10.9.0.1 -> 239.192.20.3 tos 0x00 (DSCP 0) ttl 1 PGM type ODATA sqn 7 bytes 30

A TCP line names the flags of the segment and the bytes of its payload, after the options of the TCP header. An IGMPv3
report names each group with join (CHANGE_TO_EXCLUDE_MODE) or leave (CHANGE_TO_INCLUDE_MODE). PGM is the IP
protocol 113 of raw pgm://; epgm:// carries the same PGM header inside UDP, so --pgm-port names the UDP ports whose
payload is decoded as PGM too (the port of the endpoint, libzmq uses it for the encapsulation). The PGM types of
RFC 3208 are SPM, POLL, POLR, ODATA, RDATA, NAK, NNAK, NCF, SPMR and ACK: ODATA is original data, a receiver that
misses a sequence sends a NAK, the source confirms it with an NCF and repairs it with RDATA from its transmit window.

Without --both-directions only the packets that leave the device are printed, which is every packet once on lo and on
the dummy device d0 of the lab. The sniffer prints "listening on DEVICE" on the standard error when its socket is
ready, ends after --seconds, --count, Ctrl-C or SIGTERM, and exits with 0; 1 means that the socket could not be opened.
"""

import argparse
import signal
import socket
import struct
import sys
import time

# protocol numbers of the IPv4 header
PROTOCOL_IGMP = 2
PROTOCOL_TCP = 6
PROTOCOL_UDP = 17
PROTOCOL_PGM = 113

# Ethernet types of every protocol and of IPv4, and the packet type of an outgoing packet of AF_PACKET; the kernel
# copies outgoing packets only to a socket of every protocol, so the sniffer takes all and keeps IPv4
ETHERNET_TYPE_ALL = 0x0003
ETHERNET_TYPE_IPV4 = 0x0800
PACKET_OUTGOING = 4

# sizes of the fixed headers
IPV4_MINIMUM_HEADER_SIZE = 20
UDP_HEADER_SIZE = 8
TCP_MINIMUM_HEADER_SIZE = 20
PGM_HEADER_SIZE = 16
IGMP_V3_REPORT_HEADER_SIZE = 8
IGMP_V3_RECORD_HEADER_SIZE = 8

# TCP flags of the 13th byte of the header in the order that tcpdump prints them (RFC 9293)
TCP_FLAGS = ((0x02, 'SYN'), (0x01, 'FIN'), (0x04, 'RST'), (0x08, 'PSH'), (0x10, 'ACK'), (0x20, 'URG'))

# IGMP message types and the record types of an IGMPv3 report (RFC 3376)
IGMP_TYPES = {0x11: 'query', 0x12: 'v1 report', 0x16: 'v2 report', 0x17: 'v2 leave', 0x22: 'v3 report'}
IGMP_V3_REPORT = 0x22
IGMP_RECORD_TYPES = {1: 'include', 2: 'exclude', 3: 'leave', 4: 'join', 5: 'allow', 6: 'block'}

# PGM packet types (RFC 3208) and the types that carry a data sequence or a requested sequence
PGM_TYPES = {0x00: 'SPM', 0x01: 'POLL', 0x02: 'POLR', 0x04: 'ODATA', 0x05: 'RDATA', 0x08: 'NAK', 0x09: 'NNAK',
             0x0A: 'NCF', 0x0C: 'SPMR', 0x0D: 'ACK'}
PGM_SEQUENCE_TYPES = frozenset((0x00, 0x04, 0x05, 0x08, 0x09, 0x0A))

# the largest packet that the socket reads
MAXIMUM_PACKET_SIZE = 65535

# the time that one wait of the socket lasts, so the end of the run is noticed
POLL_PERIOD_SECONDS = 0.2


def get_address(data):
    """Return the dotted text of four address bytes."""
    return socket.inet_ntoa(bytes(data))


def describe_pgm(data):
    """Return the text of a PGM header and its sequence, or a text that names the broken header."""
    if len(data) < PGM_HEADER_SIZE:
        return 'PGM broken header of %d bytes' % len(data)
    packet_type = data[4]
    name = PGM_TYPES.get(packet_type, 'type 0x%02X' % packet_type)
    text = 'PGM type %s' % name
    if packet_type in PGM_SEQUENCE_TYPES and len(data) >= PGM_HEADER_SIZE + 4:
        sequence = struct.unpack('!I', bytes(data[PGM_HEADER_SIZE:PGM_HEADER_SIZE + 4]))[0]
        text += ' sqn %d' % sequence
    return text + ' bytes %d' % len(data)


def describe_igmp(data):
    """Return the text of an IGMP message, with the groups of an IGMPv3 report."""
    if not data:
        return 'IGMP broken message'
    message_type = data[0]
    text = 'IGMP type 0x%02X %s' % (message_type, IGMP_TYPES.get(message_type, 'unknown'))
    if message_type != IGMP_V3_REPORT or len(data) < IGMP_V3_REPORT_HEADER_SIZE:
        return text
    record_count = struct.unpack('!H', bytes(data[6:8]))[0]
    position = IGMP_V3_REPORT_HEADER_SIZE
    records = []
    for _ in range(record_count):
        if position + IGMP_V3_RECORD_HEADER_SIZE > len(data):
            records.append('broken record')
            break
        record_type = data[position]
        auxiliary_words = data[position + 1]
        source_count = struct.unpack('!H', bytes(data[position + 2:position + 4]))[0]
        group = get_address(data[position + 4:position + 8])
        records.append('%s %s' % (group, IGMP_RECORD_TYPES.get(record_type, 'type %d' % record_type)))
        position += IGMP_V3_RECORD_HEADER_SIZE + 4 * source_count + 4 * auxiliary_words
    return text + ': ' + ', '.join(records)


def describe_tcp(payload):
    """Return the ports, the flags and the payload size of a TCP segment."""
    if len(payload) < TCP_MINIMUM_HEADER_SIZE:
        return 'TCP broken header of %d bytes' % len(payload)
    source_port, destination_port = struct.unpack('!HH', bytes(payload[0:4]))
    header_size = (payload[12] >> 4) * 4
    flags = ','.join(name for bit, name in TCP_FLAGS if payload[13] & bit) or 'none'
    return 'ports %d -> %d flags %s bytes %d' % (source_port, destination_port, flags,
                                                 max(len(payload) - header_size, 0))


def describe_packet(packet, pgm_ports=()):
    """Return the line of an IPv4 packet, None for a packet that is no IPv4."""
    if len(packet) < IPV4_MINIMUM_HEADER_SIZE or packet[0] >> 4 != 4:
        return None
    header_size = (packet[0] & 0x0F) * 4
    if header_size < IPV4_MINIMUM_HEADER_SIZE or len(packet) < header_size:
        return None
    tos = packet[1]
    ttl = packet[8]
    protocol = packet[9]
    source = get_address(packet[12:16])
    destination = get_address(packet[16:20])
    payload = packet[header_size:]
    names = {PROTOCOL_IGMP: 'IGMP', PROTOCOL_TCP: 'TCP', PROTOCOL_UDP: 'UDP', PROTOCOL_PGM: 'PGM'}
    text = '%s %s -> %s tos 0x%02X (DSCP %d) ttl %d' % (names.get(protocol, 'IP%d' % protocol), source,
                                                        destination, tos, tos >> 2, ttl)
    if protocol == PROTOCOL_IGMP:
        return text + ' ' + describe_igmp(payload)
    if protocol == PROTOCOL_PGM:
        return text + ' ' + describe_pgm(payload)
    if protocol == PROTOCOL_TCP:
        return text + ' ' + describe_tcp(payload)
    if protocol != PROTOCOL_UDP or len(payload) < UDP_HEADER_SIZE:
        return text + ' bytes %d' % len(payload)
    source_port, destination_port = struct.unpack('!HH', bytes(payload[0:4]))
    body = payload[UDP_HEADER_SIZE:]
    text += ' ports %d -> %d' % (source_port, destination_port)
    if source_port in pgm_ports or destination_port in pgm_ports:
        return text + ' ' + describe_pgm(body)
    return text + ' bytes %d' % len(body)


def capture(device, seconds, count, pgm_ports, both_directions):
    """Print the packets of the device until the time or the count is reached, return the exit code."""
    try:
        sniffer = socket.socket(socket.AF_PACKET, socket.SOCK_DGRAM, socket.htons(ETHERNET_TYPE_ALL))
        sniffer.bind((device, ETHERNET_TYPE_ALL))
    except (OSError, AttributeError) as error:
        print('cannot open an AF_PACKET socket on %s: %s (CAP_NET_RAW is needed, run it inside '
              'tools/multicast_lab.sh)' % (device, getattr(error, 'strerror', None) or error), file=sys.stderr)
        return 1
    sniffer.settimeout(POLL_PERIOD_SECONDS)
    signal.signal(signal.SIGTERM, lambda number, frame: sys.exit(0))
    print('listening on %s' % device, file=sys.stderr, flush=True)
    deadline = time.monotonic() + seconds if seconds > 0 else None
    printed = 0
    try:
        while (deadline is None or time.monotonic() < deadline) and (count == 0 or printed < count):
            try:
                packet, address = sniffer.recvfrom(MAXIMUM_PACKET_SIZE)
            except socket.timeout:
                continue
            if address[1] != ETHERNET_TYPE_IPV4 or (not both_directions and address[2] != PACKET_OUTGOING):
                continue
            line = describe_packet(packet, pgm_ports)
            if line is not None:
                print(line, flush=True)
                printed += 1
    except KeyboardInterrupt:
        pass
    finally:
        sniffer.close()
    return 0


def build_ipv4(protocol, source, destination, payload, tos=0, ttl=1, options=b''):
    """Return an IPv4 packet with a header of the given fields, the checksum left zero."""
    header_size = IPV4_MINIMUM_HEADER_SIZE + len(options)
    header = struct.pack('!BBHHHBBH4s4s', 0x40 | header_size // 4, tos, header_size + len(payload), 0, 0, ttl,
                         protocol, 0, socket.inet_aton(source), socket.inet_aton(destination))
    return header + options + payload


def build_pgm(packet_type, sequence):
    """Return a PGM header of RFC 3208 with ports 5546, a GSI and the data sequence."""
    header = struct.pack('!HHBBH6sH', 5546, 5546, packet_type, 0, 0, b'\x01\x02\x03\x04\x05\x06', 4)
    return header + struct.pack('!II', sequence, 0) + b'tick'


def self_test():
    """Decode packets written from the layouts of RFC 791, 768, 9293, 3376 and 3208, return the exit code."""
    failures = []

    def check(name, packet, expected, pgm_ports=()):
        """Decode the packet and require the expected line."""
        line = describe_packet(packet, pgm_ports)
        if line != expected:
            failures.append('%s: "%s" instead of "%s"' % (name, line, expected))

    # RFC 3376: a report with one CHANGE_TO_EXCLUDE record (join) and one CHANGE_TO_INCLUDE record (leave), sent with
    # the router alert option, ToS 0xC0 and TTL 1 as Linux sends it
    records = struct.pack('!BBH4s', 4, 0, 0, socket.inet_aton('239.192.20.1'))
    records += struct.pack('!BBH4s', 3, 0, 0, socket.inet_aton('239.192.20.2'))
    report = struct.pack('!BBHHH', 0x22, 0, 0, 0, 2) + records
    check('IGMPv3 report', build_ipv4(PROTOCOL_IGMP, '0.0.0.0', '224.0.0.22', report, 0xC0, 1, b'\x94\x04\x00\x00'),
          'IGMP 0.0.0.0 -> 224.0.0.22 tos 0xC0 (DSCP 48) ttl 1 IGMP type 0x22 v3 report: 239.192.20.1 join, '
          '239.192.20.2 leave')
    check('IGMPv2 leave', build_ipv4(PROTOCOL_IGMP, '10.9.0.1', '224.0.0.2', struct.pack('!BBH4s', 0x17, 0, 0,
                                     socket.inet_aton('239.192.20.1'))),
          'IGMP 10.9.0.1 -> 224.0.0.2 tos 0x00 (DSCP 0) ttl 1 IGMP type 0x17 v2 leave')

    # RFC 768: a RADIO datagram with the hops 3 and a ToS that udp:// never sets
    datagram = struct.pack('!HHHH', 40001, 5540, UDP_HEADER_SIZE + 5, 0) + b'room7'
    check('UDP datagram', build_ipv4(PROTOCOL_UDP, '127.0.0.1', '239.192.20.1', datagram, 0x00, 3),
          'UDP 127.0.0.1 -> 239.192.20.1 tos 0x00 (DSCP 0) ttl 3 ports 40001 -> 5540 bytes 5')
    check('UDP with DSCP 46', build_ipv4(PROTOCOL_UDP, '127.0.0.1', '239.192.20.1', datagram, 0xB8, 1),
          'UDP 127.0.0.1 -> 239.192.20.1 tos 0xB8 (DSCP 46) ttl 1 ports 40001 -> 5540 bytes 5')

    # RFC 9293: a segment of a PUSH marked with ZMQ_TOS 0xB8, with the 12 bytes of timestamp options of Linux, the
    # handshake of its connection and a header cut short
    segment = struct.pack('!HHIIBBHHH', 41822, 5554, 1, 1, 0x80, 0x18, 512, 0, 0) + b'\x01\x01\x08\x0a' + b'\x00' * 8
    check('TCP with DSCP 46', build_ipv4(PROTOCOL_TCP, '127.0.0.1', '127.0.0.1', segment + b'sample 1 of 15', 0xB8, 64),
          'TCP 127.0.0.1 -> 127.0.0.1 tos 0xB8 (DSCP 46) ttl 64 ports 41822 -> 5554 flags PSH,ACK bytes 14')
    synchronize = struct.pack('!HHIIBBHHH', 41822, 5554, 0, 0, 0x50, 0x02, 512, 0, 0)
    check('TCP SYN', build_ipv4(PROTOCOL_TCP, '127.0.0.2', '127.0.0.1', synchronize, 0x00, 64),
          'TCP 127.0.0.2 -> 127.0.0.1 tos 0x00 (DSCP 0) ttl 64 ports 41822 -> 5554 flags SYN bytes 0')
    check('short TCP header', build_ipv4(PROTOCOL_TCP, '127.0.0.1', '127.0.0.1', b'\x00' * 8),
          'TCP 127.0.0.1 -> 127.0.0.1 tos 0x00 (DSCP 0) ttl 1 TCP broken header of 8 bytes')

    # RFC 3208: ODATA, NAK, NCF and RDATA over raw IP, and ODATA inside UDP on the port of an epgm endpoint
    for packet_type, name in ((0x04, 'ODATA'), (0x08, 'NAK'), (0x0A, 'NCF'), (0x05, 'RDATA'), (0x00, 'SPM')):
        check('raw PGM %s' % name, build_ipv4(PROTOCOL_PGM, '10.9.0.1', '239.192.20.3', build_pgm(packet_type, 7)),
              'PGM 10.9.0.1 -> 239.192.20.3 tos 0x00 (DSCP 0) ttl 1 PGM type %s sqn 7 bytes 28' % name)
    encapsulated = struct.pack('!HHHH', 5546, 5546, UDP_HEADER_SIZE + 28, 0) + build_pgm(0x04, 9)
    check('epgm ODATA', build_ipv4(PROTOCOL_UDP, '127.0.0.1', '239.192.20.3', encapsulated),
          'UDP 127.0.0.1 -> 239.192.20.3 tos 0x00 (DSCP 0) ttl 1 ports 5546 -> 5546 PGM type ODATA sqn 9 bytes 28',
          pgm_ports=(5546,))
    check('epgm without --pgm-port', build_ipv4(PROTOCOL_UDP, '127.0.0.1', '239.192.20.3', encapsulated),
          'UDP 127.0.0.1 -> 239.192.20.3 tos 0x00 (DSCP 0) ttl 1 ports 5546 -> 5546 bytes 28')
    check('short PGM header', build_ipv4(PROTOCOL_PGM, '10.9.0.1', '239.192.20.3', b'\x00' * 8),
          'PGM 10.9.0.1 -> 239.192.20.3 tos 0x00 (DSCP 0) ttl 1 PGM broken header of 8 bytes')

    # packets that are no IPv4
    if describe_packet(b'\x60' + b'\x00' * 39) is not None or describe_packet(b'\x45\x00') is not None:
        failures.append('an IPv6 or a short packet was decoded')

    # notify the user
    for failure in failures:
        print('self-test failed: %s' % failure)
    if failures:
        return 1
    print('self-test passed')
    return 0


def main():
    """Print the packets of a device or run the self-test, return the exit code."""
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument('--device', default='lo', metavar='NAME', help='device to listen on (default lo)')
    parser.add_argument('--seconds', type=float, default=10.0, metavar='N',
                        help='time to listen in seconds, 0 until Ctrl-C (default 10)')
    parser.add_argument('--count', type=int, default=0, metavar='N',
                        help='packets to print before the end, 0 for no limit (default 0)')
    parser.add_argument('--pgm-port', type=int, action='append', default=[], metavar='PORT',
                        help='UDP port whose payload is PGM, the port of an epgm endpoint (repeatable)')
    parser.add_argument('--both-directions', action='store_true',
                        help='print the received packets too, lo shows each packet twice then')
    parser.add_argument('--self-test', action='store_true', help='run the built-in checks and exit')
    arguments = parser.parse_args()
    if arguments.self_test:
        return self_test()
    return capture(arguments.device, arguments.seconds, arguments.count, tuple(arguments.pgm_port),
                   arguments.both_directions)


if __name__ == '__main__':
    sys.exit(main())
