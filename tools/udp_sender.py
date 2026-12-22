"""Play a GPS receiver that sends NMEA sentences as plain UDP datagrams to a DGRAM gateway and checks its replies.

    python3 tools/udp_sender.py [--port PORT] [--from-port PORT] [--sentence TEXT] [--count N] [--seconds N]
                                [--reply TEXT] [-- GATEWAY COMMAND ...]
    python3 tools/udp_sender.py --self-test

The sender binds a plain socket of the standard library on 127.0.0.1:--from-port, so the address frame that the
gateway receives is "127.0.0.1:5845" by default. With a gateway command after --, it starts the gateway, prints its
lines and waits for the line that starts with "ready on" before the first sentence; example 44 prints that line once
its socket returned its own probe, so no sentence falls into the gap after zmq_bind (ZP50). Without a command the
gateway runs elsewhere and the sender repeats each sentence every 100 ms until the reply arrives.

Every sentence must be answered by a datagram with the reply text from the gateway's port. The sender prints
"sent N sentences, received N replies "ack" from 127.0.0.1:5541" and exits with 0 when every sentence got its
reply and a started gateway ended with 0; 1 means a missing reply, a wrong reply or a failed gateway, 64 a wrong
command line. Standard library only.

    python3 tools/udp_sender.py --port 5541 -- ./build-drafts/netcom_example_44_dgram_gateway --external --port 5541
"""

import argparse
import socket
import subprocess
import sys
import threading
import time

# defaults of the GPS receiver and of the gateway of example 44
LOOPBACK_ADDRESS = '127.0.0.1'
GATEWAY_PORT = 5541
DEVICE_PORT = 5845
SENTENCE = '$GPGGA,123519,4807.038,N,01131.000,E,1,08,0.9,545.4,M,46.9,M,,*47'
REPLY = 'ack'
READY_PREFIX = 'ready on'

# timing of the repeated sends, of a reply and of a started gateway
REPEAT_PERIOD_SECONDS = 0.1
GATEWAY_EXIT_SECONDS = 10.0
MAXIMUM_DATAGRAM_SIZE = 65535

# exit codes of the sender
SUCCEEDED_EXIT_CODE = 0
FAILED_EXIT_CODE = 1
USAGE_EXIT_CODE = 64


def send_sentences(sender, gateway_port, sentence, count, seconds, reply, repeat):
    """Send the sentences one after the other and get the count of correct replies; repeat resends until a reply."""
    replied_count = 0
    gateway_address = (LOOPBACK_ADDRESS, gateway_port)
    for _ in range(count):
        deadline = time.monotonic() + seconds
        answered = False
        while not answered and time.monotonic() < deadline:
            sender.sendto(sentence.encode(), gateway_address)
            answered = wait_for_reply(sender, gateway_address, reply,
                                      min(deadline, time.monotonic() + REPEAT_PERIOD_SECONDS) if repeat else deadline)
        if not answered:
            print(f'no reply "{reply}" from {gateway_address[0]}:{gateway_address[1]} in {seconds} s', flush=True)
            break
        replied_count += 1
    return replied_count


def wait_for_reply(sender, gateway_address, reply, deadline):
    """Read datagrams until the reply text arrives from the gateway or the deadline passes."""
    while True:
        remaining = deadline - time.monotonic()
        if remaining <= 0:
            return False
        sender.settimeout(remaining)
        try:
            data, address = sender.recvfrom(MAXIMUM_DATAGRAM_SIZE)
        except socket.timeout:
            return False
        except ConnectionRefusedError:
            # the ICMP port unreachable of a send before the gateway exists
            continue
        if address == gateway_address and data == reply.encode():
            return True
        print(f'unexpected datagram from {address[0]}:{address[1]}: {data[:40]!r}', flush=True)


def start_gateway(command, seconds):
    """Start the gateway, print its lines until the ready line and get the process, None when it never got ready."""
    try:
        process = subprocess.Popen(command, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True)
    except OSError as error:
        print(f'can not start the gateway: {error}', flush=True)
        return None
    ready = threading.Event()
    lines = []

    def read_lines():
        for line in process.stdout:
            print(f'gateway| {line.rstrip()}', flush=True)
            lines.append(line)
            if line.startswith(READY_PREFIX):
                ready.set()
        ready.set()

    reader = threading.Thread(target=read_lines, daemon=True)
    reader.start()
    process.reader = reader
    if not ready.wait(seconds) or not any(line.startswith(READY_PREFIX) for line in lines):
        print('the gateway did not print its ready line', flush=True)
        stop_gateway(process)
        return None
    return process


def stop_gateway(process):
    """Wait for a started gateway to end, kill it after the deadline, and get its exit code."""
    try:
        exit_code = process.wait(GATEWAY_EXIT_SECONDS)
    except subprocess.TimeoutExpired:
        process.kill()
        exit_code = process.wait()
    process.reader.join(GATEWAY_EXIT_SECONDS)
    return exit_code


def run(arguments, command):
    """Send the sentences, check the replies and get the exit code."""
    sender = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
    try:
        sender.bind((LOOPBACK_ADDRESS, arguments.from_port))
    except OSError as error:
        print(f'can not bind {LOOPBACK_ADDRESS}:{arguments.from_port}: {error}', flush=True)
        sender.close()
        return FAILED_EXIT_CODE
    process = None
    if command:
        process = start_gateway(command, arguments.seconds)
        if process is None:
            sender.close()
            return FAILED_EXIT_CODE
    replied_count = send_sentences(sender, arguments.port, arguments.sentence, arguments.count, arguments.seconds,
                                   arguments.reply, process is None)
    sender.close()
    print(f'sent {arguments.count} sentences, received {replied_count} replies "{arguments.reply}" from '
          f'{LOOPBACK_ADDRESS}:{arguments.port}', flush=True)
    gateway_exit_code = SUCCEEDED_EXIT_CODE
    if process is not None:
        gateway_exit_code = stop_gateway(process)
        print(f'the gateway ended with {gateway_exit_code}', flush=True)
    if replied_count != arguments.count or gateway_exit_code != SUCCEEDED_EXIT_CODE:
        return FAILED_EXIT_CODE
    return SUCCEEDED_EXIT_CODE


def free_port():
    """Get a UDP port of the loopback address that no socket holds right now."""
    with socket.socket(socket.AF_INET, socket.SOCK_DGRAM) as probe:
        probe.bind((LOOPBACK_ADDRESS, 0))
        return probe.getsockname()[1]


def self_test():
    """Check the sender against gateways of the standard library and get the exit code."""
    failures = []

    def check(name, correct):
        print(f'{"PASS" if correct else "FAIL"} {name}', flush=True)
        if not correct:
            failures.append(name)

    # a gateway that starts late and answers every sentence: the repeats bridge the gap
    gateway_port = free_port()
    device_port = free_port()
    received = []

    def late_gateway():
        time.sleep(0.3)
        with socket.socket(socket.AF_INET, socket.SOCK_DGRAM) as gateway:
            gateway.bind((LOOPBACK_ADDRESS, gateway_port))
            gateway.settimeout(2.0)
            try:
                while len(received) < 2:
                    data, address = gateway.recvfrom(MAXIMUM_DATAGRAM_SIZE)
                    received.append((data.decode(), address))
                    gateway.sendto(REPLY.encode(), address)
            except socket.timeout:
                return

    thread = threading.Thread(target=late_gateway, daemon=True)
    thread.start()
    arguments = parse_arguments(['--port', str(gateway_port), '--from-port', str(device_port), '--count', '2',
                                 '--seconds', '3'])[0]
    check('a late gateway answered both sentences', run(arguments, []) == SUCCEEDED_EXIT_CODE)
    thread.join()
    check('the gateway saw the sentence from the port of the device',
          bool(received) and received[0] == (SENTENCE, (LOOPBACK_ADDRESS, device_port)))

    # a gateway command that prints its ready line and answers once
    gateway_port = free_port()
    program = ('import socket, sys\n'
               f's = socket.socket(socket.AF_INET, socket.SOCK_DGRAM); s.bind(("{LOOPBACK_ADDRESS}", {gateway_port}))\n'
               f'print("{READY_PREFIX} udp://{LOOPBACK_ADDRESS}:{gateway_port}", flush=True)\n'
               'data, address = s.recvfrom(65535)\n'
               f's.sendto(b"{REPLY}", address)\n'
               'print("address frame", address[0] + ":" + str(address[1]), flush=True)\n')
    arguments = parse_arguments(['--port', str(gateway_port), '--from-port', str(free_port()), '--seconds', '3'])[0]
    check('a started gateway got ready, answered and ended with 0',
          run(arguments, [sys.executable, '-c', program]) == SUCCEEDED_EXIT_CODE)

    # a gateway that never answers and one that ends without the ready line fail
    arguments = parse_arguments(['--port', str(free_port()), '--from-port', str(free_port()), '--seconds', '0.5'])[0]
    check('a silent gateway fails the run', run(arguments, []) == FAILED_EXIT_CODE)
    check('a gateway without the ready line fails the run',
          run(arguments, [sys.executable, '-c', 'print("starting")']) == FAILED_EXIT_CODE)

    # a wrong command line is refused
    check('a count of 0 is refused', parse_arguments(['--count', '0'])[0] is None)
    check('a port above 65535 is refused', parse_arguments(['--port', '70000'])[0] is None)
    print(f'self-test: {"failed " + str(len(failures)) if failures else "passed"}', flush=True)
    return FAILED_EXIT_CODE if failures else SUCCEEDED_EXIT_CODE


def parse_arguments(given_arguments):
    """Parse the options before -- and get them with the gateway command after it, None for a wrong command line."""
    command = []
    if '--' in given_arguments:
        separator = given_arguments.index('--')
        command = given_arguments[separator + 1:]
        given_arguments = given_arguments[:separator]
    parser = argparse.ArgumentParser(prog='tools/udp_sender.py', description=__doc__,
                                     formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument('--port', type=int, default=GATEWAY_PORT, metavar='PORT',
                        help=f'UDP port of the gateway on {LOOPBACK_ADDRESS} (default {GATEWAY_PORT})')
    parser.add_argument('--from-port', type=int, default=DEVICE_PORT, metavar='PORT',
                        help=f'UDP port that the sender binds, the port of its address frame (default {DEVICE_PORT})')
    parser.add_argument('--sentence', default=SENTENCE, metavar='TEXT', help='sentence of every datagram')
    parser.add_argument('--count', type=int, default=1, metavar='N', help='sentences to send (default 1)')
    parser.add_argument('--seconds', type=float, default=10.0, metavar='N',
                        help='longest wait for the ready line and for each reply (default 10)')
    parser.add_argument('--reply', default=REPLY, metavar='TEXT', help=f'expected reply (default {REPLY})')
    parser.add_argument('--self-test', action='store_true', help='run the built-in checks and exit')
    try:
        arguments = parser.parse_args(given_arguments)
    except SystemExit as exit_request:
        if exit_request.code == 0:
            raise
        return None, command
    if not 1 <= arguments.port <= 65535 or not 1 <= arguments.from_port <= 65535 or arguments.count < 1 \
            or arguments.seconds <= 0:
        print('a port takes 1 to 65535, --count at least 1 and --seconds more than 0', file=sys.stderr)
        return None, command
    return arguments, command


def main():
    """Send the sentences or run the self-test, return the exit code."""
    arguments, command = parse_arguments(sys.argv[1:])
    if arguments is None:
        return USAGE_EXIT_CODE
    if arguments.self_test:
        return self_test()
    return run(arguments, command)


if __name__ == '__main__':
    sys.exit(main())
