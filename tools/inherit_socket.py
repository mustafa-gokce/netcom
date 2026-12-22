"""Open a listening TCP socket and start a program that inherits it as descriptor 3, as systemd socket activation does.

    python3 tools/inherit_socket.py [--address ADDRESS] [--port PORT] [--backlog N] -- PROGRAM [ARGUMENT ...]
    python3 tools/inherit_socket.py --self-test

The supervisor binds ADDRESS:PORT (default 127.0.0.1 and a port of the system), listens with the backlog and starts
PROGRAM with the socket as descriptor 3, the first descriptor of systemd (SD_LISTEN_FDS_START). It sets LISTEN_FDS=1 and
LISTEN_FDNAMES=netcom in the environment of the program, as systemd does; LISTEN_PID is left out, the standard library
cannot know the process id before the start. The program adopts the descriptor, a libzmq server with ZMQ_USE_FD 3, and
needs no privilege for the port: a port below 1024 is bound by the supervisor.

The supervisor prints one line, "listening on 127.0.0.1:40311, passed as descriptor 3", closes its own copy of the
socket and ends with the exit code of the program; 1 when the port cannot be bound and 64 for a wrong command line.
POSIX only: Windows passes no descriptor numbers to a child.
"""

import argparse
import os
import socket
import subprocess
import sys

# the first descriptor that systemd passes and the names of its environment
INHERITED_DESCRIPTOR = 3
LISTEN_FDS_VARIABLE = 'LISTEN_FDS'
LISTEN_FDNAMES_VARIABLE = 'LISTEN_FDNAMES'
DESCRIPTOR_NAME = 'netcom'

# settings of the supervisor
DEFAULT_ADDRESS = '127.0.0.1'
DEFAULT_BACKLOG = 100
SELF_TEST_TIMEOUT_SECONDS = 30

# exit codes
EXIT_SUCCEEDED = 0
EXIT_FAILED = 1
EXIT_USAGE = 64

# the program of the self-test checks that descriptor 3 is a listening TCP socket on the port of its first argument
CHILD_CHECK = '''
import os, socket, sys
inherited = socket.socket(fileno=3)
listening = inherited.getsockopt(socket.SOL_SOCKET, socket.SO_ACCEPTCONN)
port = inherited.getsockname()[1]
count = os.environ.get('LISTEN_FDS')
print('child: descriptor 3 listening %d on port %d, LISTEN_FDS %s' % (listening, port, count))
sys.exit(0 if listening == 1 and port == int(sys.argv[1]) and count == '1' else 1)
'''


def open_listener(address, port, backlog):
    """Return a listening socket on the address and the port, None when it cannot be bound."""
    listener = socket.socket(socket.AF_INET, socket.SOCK_STREAM)
    listener.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
    try:
        listener.bind((address, port))
    except OSError as error:
        print('cannot bind %s:%d: %s' % (address, port, error.strerror), file=sys.stderr)
        listener.close()
        return None
    listener.listen(backlog)
    return listener


def run_with_socket(listener, command):
    """Start the command with the socket as descriptor 3 and return its exit code."""
    descriptor = listener.fileno()
    if descriptor != INHERITED_DESCRIPTOR:
        os.dup2(descriptor, INHERITED_DESCRIPTOR, inheritable=True)
    else:
        os.set_inheritable(INHERITED_DESCRIPTOR, True)
    environment = dict(os.environ)
    environment[LISTEN_FDS_VARIABLE] = '1'
    environment[LISTEN_FDNAMES_VARIABLE] = DESCRIPTOR_NAME
    address, port = listener.getsockname()[0], listener.getsockname()[1]
    print('listening on %s:%d, passed as descriptor %d' % (address, port, INHERITED_DESCRIPTOR), flush=True)
    try:
        child = subprocess.Popen(command, pass_fds=(INHERITED_DESCRIPTOR,), env=environment)
    except OSError as error:
        print('cannot start %s: %s' % (command[0], error.strerror), file=sys.stderr)
        return EXIT_FAILED
    finally:
        if descriptor != INHERITED_DESCRIPTOR:
            os.close(INHERITED_DESCRIPTOR)
        listener.close()
    return child.wait()


def self_test():
    """Pass a socket to a Python child that checks it, return the exit code."""
    listener = open_listener(DEFAULT_ADDRESS, 0, DEFAULT_BACKLOG)
    if listener is None:
        print('self-test failed: no port to bind')
        return EXIT_FAILED
    port = listener.getsockname()[1]
    status = run_with_socket(listener, [sys.executable, '-c', CHILD_CHECK, str(port)])
    if status != EXIT_SUCCEEDED:
        print('self-test failed: the child ended with %d' % status)
        return EXIT_FAILED
    print('self-test passed')
    return EXIT_SUCCEEDED


def main():
    """Run the program with an inherited socket or the self-test, return the exit code."""
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument('--address', default=DEFAULT_ADDRESS, metavar='ADDRESS',
                        help='IPv4 address to listen on (default %s)' % DEFAULT_ADDRESS)
    parser.add_argument('--port', type=int, default=0, metavar='PORT',
                        help='port to listen on, 0 for a port of the system (default 0)')
    parser.add_argument('--backlog', type=int, default=DEFAULT_BACKLOG, metavar='N',
                        help='backlog of listen() (default %d)' % DEFAULT_BACKLOG)
    parser.add_argument('--self-test', action='store_true', help='run the built-in checks and exit')
    parser.add_argument('command', nargs=argparse.REMAINDER, help='program and its arguments after --')
    try:
        arguments = parser.parse_args()
    except SystemExit as error:
        return EXIT_USAGE if error.code else EXIT_SUCCEEDED
    if arguments.self_test:
        return self_test()
    command = arguments.command[1:] if arguments.command[:1] == ['--'] else arguments.command
    if not command or not 0 <= arguments.port <= 65535:
        print('give a port of 0 to 65535 and the program after --', file=sys.stderr)
        return EXIT_USAGE
    listener = open_listener(arguments.address, arguments.port, arguments.backlog)
    if listener is None:
        return EXIT_FAILED
    return run_with_socket(listener, command)


if __name__ == '__main__':
    sys.exit(main())
