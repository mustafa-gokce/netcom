"""Run a small SOCKS5 proxy of RFC 1928 with the user and password method of RFC 1929, standard library only.

    python3 tools/socks5_server.py [--address ADDRESS] [--port PORT] [--user NAME --password TEXT] [--seconds N]
    python3 tools/socks5_server.py --self-test

The proxy listens on ADDRESS:PORT (default 127.0.0.1:5554) and serves the CONNECT command for IPv4 addresses, domain
names and IPv6 addresses. Without --user it offers the method 0x00, no authentication; with --user and --password it
offers only the method 0x02 and checks the name and the password of the subnegotiation of RFC 1929. A client that
offers no acceptable method gets 0xFF and is closed, a wrong name or password gets the status 0x01 and is closed.
After a CONNECT reply 0x00 the proxy relays the bytes of both directions until one side closes.

Every event is one line on the standard output, so a lecture or a test can read what happened:
    listening on 127.0.0.1:5554, method user and password
    greeting from 127.0.0.1:40112 offers 00 02, chosen 02
    login of alice accepted
    CONNECT 127.0.0.1:5553 from 127.0.0.1:40112, reply 00
    closed 127.0.0.1:40112 after 52 bytes up and 46 bytes down
A target that refuses the connection gets the reply 0x05 (connection refused), a command other than CONNECT gets 0x07
(command not supported) and an unknown address type 0x08 (address type not supported).

The proxy ends after --seconds (0 runs until Ctrl-C or SIGTERM) with exit code 0, 1 when its port cannot be bound and
64 for a wrong command line. --self-test runs a proxy and a target in threads and checks every reply above.
"""

import argparse
import ipaddress
import select
import signal
import socket
import struct
import sys
import threading
import time

# version byte of SOCKS5 and of the subnegotiation of RFC 1929
SOCKS_VERSION = 0x05
LOGIN_VERSION = 0x01

# methods of RFC 1928
METHOD_NO_AUTHENTICATION = 0x00
METHOD_USER_PASSWORD = 0x02
METHOD_NONE_ACCEPTABLE = 0xFF

# commands and address types of RFC 1928
COMMAND_CONNECT = 0x01
ADDRESS_IPV4 = 0x01
ADDRESS_DOMAIN = 0x03
ADDRESS_IPV6 = 0x04

# replies of RFC 1928 and the statuses of RFC 1929
REPLY_SUCCEEDED = 0x00
REPLY_GENERAL_FAILURE = 0x01
REPLY_CONNECTION_REFUSED = 0x05
REPLY_COMMAND_NOT_SUPPORTED = 0x07
REPLY_ADDRESS_TYPE_NOT_SUPPORTED = 0x08
LOGIN_SUCCEEDED = 0x00
LOGIN_FAILED = 0x01

# settings of the proxy
DEFAULT_ADDRESS = '127.0.0.1'
DEFAULT_PORT = 5554
CONNECT_TIMEOUT_SECONDS = 5.0
RELAY_BUFFER_SIZE = 65536
POLL_PERIOD_SECONDS = 0.2

# exit codes
EXIT_SUCCEEDED = 0
EXIT_FAILED = 1
EXIT_USAGE = 64


def receive_exactly(connection, size):
    """Return exactly size bytes of the connection, None when it closed before."""
    data = b''
    while len(data) < size:
        chunk = connection.recv(size - len(data))
        if not chunk:
            return None
        data += chunk
    return data


def get_peer_text(address):
    """Return HOST:PORT of a socket address, an IPv6 host in brackets."""
    host, port = address[0], address[1]
    if ':' in host:
        return '[%s]:%d' % (host, port)
    return '%s:%d' % (host, port)


def build_reply(reply, bound_address=('0.0.0.0', 0)):
    """Return a reply of RFC 1928 with the bound address of the proxy side."""
    host, port = bound_address[0], bound_address[1]
    if ':' in host:
        return struct.pack('!BBBB', SOCKS_VERSION, reply, 0, ADDRESS_IPV6) + socket.inet_pton(
            socket.AF_INET6, host) + struct.pack('!H', port)
    return struct.pack('!BBBB', SOCKS_VERSION, reply, 0, ADDRESS_IPV4) + socket.inet_aton(host) + struct.pack(
        '!H', port)


class Proxy:
    """A SOCKS5 proxy that serves each client in its own thread."""

    def __init__(self, address, port, user, password, output=None):
        self.address = address
        self.port = port
        self.user = user
        self.password = password
        self.output = output if output is not None else sys.stdout
        self.listener = None
        self.running = False
        self.lock = threading.Lock()

    def log(self, text):
        """Print one event line."""
        with self.lock:
            print(text, file=self.output, flush=True)

    def open(self):
        """Bind and listen, return False when the port cannot be bound."""
        family = socket.AF_INET6 if ':' in self.address else socket.AF_INET
        self.listener = socket.socket(family, socket.SOCK_STREAM)
        self.listener.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
        try:
            self.listener.bind((self.address, self.port))
        except OSError as error:
            print('cannot bind %s:%d: %s' % (self.address, self.port, error.strerror), file=sys.stderr)
            self.listener.close()
            return False
        self.listener.listen(16)
        self.port = self.listener.getsockname()[1]
        self.listener.settimeout(POLL_PERIOD_SECONDS)
        self.running = True
        method = 'user and password' if self.user is not None else 'no authentication'
        self.log('listening on %s, method %s' % (get_peer_text((self.address, self.port)), method))
        return True

    def serve(self, seconds):
        """Accept clients until the time is over or stop() is called."""
        deadline = time.monotonic() + seconds if seconds > 0 else None
        while self.running and (deadline is None or time.monotonic() < deadline):
            try:
                connection, peer = self.listener.accept()
            except socket.timeout:
                continue
            except OSError:
                break
            worker = threading.Thread(target=self.handle, args=(connection, peer), daemon=True)
            worker.start()
        self.listener.close()

    def stop(self):
        """End the loop of serve()."""
        self.running = False

    def choose_method(self, connection, peer):
        """Read the greeting and answer with the method, return it or None."""
        head = receive_exactly(connection, 2)
        if head is None or head[0] != SOCKS_VERSION:
            self.log('greeting from %s is no SOCKS5' % get_peer_text(peer))
            return None
        methods = receive_exactly(connection, head[1])
        if methods is None:
            return None
        wanted = METHOD_USER_PASSWORD if self.user is not None else METHOD_NO_AUTHENTICATION
        chosen = wanted if wanted in methods else METHOD_NONE_ACCEPTABLE
        self.log('greeting from %s offers %s, chosen %02X' % (get_peer_text(peer),
                                                             ' '.join('%02X' % method for method in methods), chosen))
        connection.sendall(struct.pack('!BB', SOCKS_VERSION, chosen))
        return None if chosen == METHOD_NONE_ACCEPTABLE else chosen

    def check_login(self, connection):
        """Read the subnegotiation of RFC 1929 and answer it, return True for a valid name and password."""
        head = receive_exactly(connection, 2)
        if head is None or head[0] != LOGIN_VERSION:
            return False
        name = receive_exactly(connection, head[1])
        size = receive_exactly(connection, 1)
        if name is None or size is None:
            return False
        password = receive_exactly(connection, size[0])
        if password is None:
            return False
        name_text = name.decode('utf-8', 'replace')
        accepted = name_text == self.user and password.decode('utf-8', 'replace') == self.password
        self.log('login of %s %s' % (name_text, 'accepted' if accepted else 'refused'))
        connection.sendall(struct.pack('!BB', LOGIN_VERSION, LOGIN_SUCCEEDED if accepted else LOGIN_FAILED))
        return accepted

    def read_request(self, connection):
        """Read a request, return (command, host, port) or (command, None, reply) for an unknown address type."""
        head = receive_exactly(connection, 4)
        if head is None or head[0] != SOCKS_VERSION:
            return None
        command, address_type = head[1], head[3]
        if address_type == ADDRESS_IPV4:
            raw = receive_exactly(connection, 4)
            host = socket.inet_ntoa(raw) if raw is not None else None
        elif address_type == ADDRESS_DOMAIN:
            size = receive_exactly(connection, 1)
            raw = receive_exactly(connection, size[0]) if size is not None else None
            host = raw.decode('idna') if raw is not None else None
        elif address_type == ADDRESS_IPV6:
            raw = receive_exactly(connection, 16)
            host = socket.inet_ntop(socket.AF_INET6, raw) if raw is not None else None
        else:
            return command, None, REPLY_ADDRESS_TYPE_NOT_SUPPORTED
        port = receive_exactly(connection, 2)
        if host is None or port is None:
            return None
        return command, host, struct.unpack('!H', port)[0]

    def handle(self, connection, peer):
        """Serve one client: method, login, request and relay."""
        with connection:
            method = self.choose_method(connection, peer)
            if method is None:
                return
            if method == METHOD_USER_PASSWORD and not self.check_login(connection):
                return
            request = self.read_request(connection)
            if request is None:
                return
            command, host, port = request
            if host is None:
                self.log('request of %s with an unknown address type, reply %02X' % (get_peer_text(peer), port))
                connection.sendall(build_reply(port))
                return
            target_text = get_peer_text((host, port))
            if command != COMMAND_CONNECT:
                self.log('command %02X to %s from %s, reply %02X' % (command, target_text, get_peer_text(peer),
                                                                     REPLY_COMMAND_NOT_SUPPORTED))
                connection.sendall(build_reply(REPLY_COMMAND_NOT_SUPPORTED))
                return
            try:
                target = socket.create_connection((host, port), timeout=CONNECT_TIMEOUT_SECONDS)
            except ConnectionRefusedError:
                self.log('CONNECT %s from %s, reply %02X' % (target_text, get_peer_text(peer),
                                                             REPLY_CONNECTION_REFUSED))
                connection.sendall(build_reply(REPLY_CONNECTION_REFUSED))
                return
            except OSError:
                self.log('CONNECT %s from %s, reply %02X' % (target_text, get_peer_text(peer), REPLY_GENERAL_FAILURE))
                connection.sendall(build_reply(REPLY_GENERAL_FAILURE))
                return
            with target:
                target.settimeout(None)
                self.log('CONNECT %s from %s, reply %02X' % (target_text, get_peer_text(peer), REPLY_SUCCEEDED))
                connection.sendall(build_reply(REPLY_SUCCEEDED, target.getsockname()))
                up, down = self.relay(connection, target)
            self.log('closed %s after %d bytes up and %d bytes down' % (get_peer_text(peer), up, down))

    def relay(self, connection, target):
        """Copy the bytes of both directions until one side closes, return the counts."""
        counts = {connection: 0, target: 0}
        other = {connection: target, target: connection}
        while self.running:
            readable, _, _ = select.select([connection, target], [], [], POLL_PERIOD_SECONDS)
            for source in readable:
                try:
                    data = source.recv(RELAY_BUFFER_SIZE)
                except OSError:
                    data = b''
                if not data:
                    return counts[connection], counts[target]
                other[source].sendall(data)
                counts[source] += len(data)
        return counts[connection], counts[target]


def connect_through(proxy_port, target_host, target_port, methods, login=None, command=COMMAND_CONNECT,
                    address_type=None):
    """Open a client connection through the proxy, return (socket, method byte, login status, reply byte)."""
    client = socket.create_connection(('127.0.0.1', proxy_port), timeout=CONNECT_TIMEOUT_SECONDS)
    client.sendall(struct.pack('!BB', SOCKS_VERSION, len(methods)) + bytes(methods))
    answer = receive_exactly(client, 2)
    method = answer[1] if answer is not None else None
    if method in (None, METHOD_NONE_ACCEPTABLE):
        return client, method, None, None
    status = None
    if method == METHOD_USER_PASSWORD:
        name, password = login
        client.sendall(struct.pack('!BB', LOGIN_VERSION, len(name)) + name.encode() + struct.pack('!B', len(password))
                       + password.encode())
        status_bytes = receive_exactly(client, 2)
        status = status_bytes[1] if status_bytes is not None else None
        if status != LOGIN_SUCCEEDED:
            return client, method, status, None
    if address_type is None:
        try:
            ipaddress.IPv4Address(target_host)
            address = struct.pack('!B', ADDRESS_IPV4) + socket.inet_aton(target_host)
        except ValueError:
            address = struct.pack('!BB', ADDRESS_DOMAIN, len(target_host)) + target_host.encode()
    else:
        address = struct.pack('!B', address_type) + b'\x00' * 4
    client.sendall(struct.pack('!BBB', SOCKS_VERSION, command, 0) + address + struct.pack('!H', target_port))
    reply = receive_exactly(client, 10)
    return client, method, status, reply[1] if reply is not None else None


def self_test():
    """Run proxies and an echo target in threads and check the replies, return the exit code."""
    failures = []

    class Lines:
        """Collect the event lines of a proxy."""

        def __init__(self):
            self.lines = []

        def write(self, text):
            self.lines.extend(line for line in text.splitlines() if line)

        def flush(self):
            pass

    # an echo target and a port that nobody listens on
    target = socket.socket()
    target.bind(('127.0.0.1', 0))
    target.listen(4)
    target_port = target.getsockname()[1]
    closed = socket.socket()
    closed.bind(('127.0.0.1', 0))
    closed_port = closed.getsockname()[1]
    closed.close()

    def echo():
        while True:
            try:
                connection, _ = target.accept()
            except OSError:
                return
            with connection:
                data = connection.recv(1024)
                connection.sendall(b'echo ' + data)

    threading.Thread(target=echo, daemon=True).start()

    def check(name, condition):
        if not condition:
            failures.append(name)

    open_lines, login_lines = Lines(), Lines()
    open_proxy = Proxy('127.0.0.1', 0, None, None, open_lines)
    login_proxy = Proxy('127.0.0.1', 0, 'alice', 'secret', login_lines)
    for proxy in (open_proxy, login_proxy):
        check('bind of a proxy', proxy.open())
        threading.Thread(target=proxy.serve, args=(0,), daemon=True).start()

    # RFC 1928 without authentication: CONNECT to an IPv4 address and to a name, then a relayed round trip
    client, method, _, reply = connect_through(open_proxy.port, '127.0.0.1', target_port, [METHOD_NO_AUTHENTICATION])
    check('method 00 chosen', method == METHOD_NO_AUTHENTICATION)
    check('CONNECT reply 00', reply == REPLY_SUCCEEDED)
    client.sendall(b'ping')
    check('relayed round trip', receive_exactly(client, 9) == b'echo ping')
    client.close()
    client, _, _, reply = connect_through(open_proxy.port, 'localhost', target_port, [METHOD_NO_AUTHENTICATION])
    check('CONNECT to a name, reply 00', reply == REPLY_SUCCEEDED)
    client.close()
    client, _, _, reply = connect_through(open_proxy.port, '127.0.0.1', closed_port, [METHOD_NO_AUTHENTICATION])
    check('CONNECT to a closed port, reply 05', reply == REPLY_CONNECTION_REFUSED)
    client.close()
    client, _, _, reply = connect_through(open_proxy.port, '127.0.0.1', target_port, [METHOD_NO_AUTHENTICATION],
                                          command=0x02)
    check('BIND, reply 07', reply == REPLY_COMMAND_NOT_SUPPORTED)
    client.close()
    client, _, _, reply = connect_through(open_proxy.port, '127.0.0.1', target_port, [METHOD_NO_AUTHENTICATION],
                                          address_type=0x09)
    check('unknown address type, reply 08', reply == REPLY_ADDRESS_TYPE_NOT_SUPPORTED)
    client.close()

    # RFC 1929: no acceptable method without the login, a wrong password, the right one
    client, method, _, _ = connect_through(login_proxy.port, '127.0.0.1', target_port, [METHOD_NO_AUTHENTICATION])
    check('no acceptable method, FF', method == METHOD_NONE_ACCEPTABLE)
    client.close()
    client, method, status, _ = connect_through(login_proxy.port, '127.0.0.1', target_port,
                                                [METHOD_NO_AUTHENTICATION, METHOD_USER_PASSWORD], ('alice', 'wrong'))
    check('wrong password, status 01', method == METHOD_USER_PASSWORD and status == LOGIN_FAILED)
    client.close()
    client, _, status, reply = connect_through(login_proxy.port, '127.0.0.1', target_port,
                                               [METHOD_NO_AUTHENTICATION, METHOD_USER_PASSWORD], ('alice', 'secret'))
    check('right password, status 00 and reply 00', status == LOGIN_SUCCEEDED and reply == REPLY_SUCCEEDED)
    client.sendall(b'tick')
    check('relayed round trip after the login', receive_exactly(client, 9) == b'echo tick')
    client.close()

    # the event lines name the methods, the logins and the targets
    time.sleep(POLL_PERIOD_SECONDS * 2)
    for proxy in (open_proxy, login_proxy):
        proxy.stop()
    target.close()
    expected_open = ['greeting from', 'offers 00, chosen 00', 'CONNECT 127.0.0.1:%d' % target_port,
                     'CONNECT localhost:%d' % target_port, 'reply 05', 'command 02', 'reply 08', 'bytes up']
    for text in expected_open:
        check('line with "%s"' % text, any(text in line for line in open_lines.lines))
    for text in ('chosen FF', 'login of alice refused', 'login of alice accepted', 'offers 00 02, chosen 02'):
        check('line with "%s"' % text, any(text in line for line in login_lines.lines))

    # notify the user
    for failure in failures:
        print('self-test failed: %s' % failure)
    if failures:
        return EXIT_FAILED
    print('self-test passed')
    return EXIT_SUCCEEDED


def main():
    """Run the proxy or the self-test, return the exit code."""
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument('--address', default=DEFAULT_ADDRESS, metavar='ADDRESS',
                        help='address to listen on (default %s)' % DEFAULT_ADDRESS)
    parser.add_argument('--port', type=int, default=DEFAULT_PORT, metavar='PORT',
                        help='port to listen on, 0 for a port of the system (default %d)' % DEFAULT_PORT)
    parser.add_argument('--user', metavar='NAME', help='user name of RFC 1929, the method 02 only')
    parser.add_argument('--password', metavar='TEXT', help='password of the user')
    parser.add_argument('--seconds', type=float, default=0.0, metavar='N',
                        help='time to serve in seconds, 0 until Ctrl-C (default 0)')
    parser.add_argument('--self-test', action='store_true', help='run the built-in checks and exit')
    try:
        arguments = parser.parse_args()
    except SystemExit as error:
        return EXIT_USAGE if error.code else EXIT_SUCCEEDED
    if arguments.self_test:
        return self_test()
    if (arguments.user is None) != (arguments.password is None):
        print('--user and --password come together', file=sys.stderr)
        return EXIT_USAGE
    if not 0 <= arguments.port <= 65535:
        print('--port is 0 to 65535', file=sys.stderr)
        return EXIT_USAGE
    proxy = Proxy(arguments.address, arguments.port, arguments.user, arguments.password)
    if not proxy.open():
        return EXIT_FAILED
    signal.signal(signal.SIGTERM, lambda number, frame: proxy.stop())
    try:
        proxy.serve(arguments.seconds)
    except KeyboardInterrupt:
        pass
    return EXIT_SUCCEEDED


if __name__ == '__main__':
    sys.exit(main())
