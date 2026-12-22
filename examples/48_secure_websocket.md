# 48 Secure WebSocket

This example carries ZeroMQ messages over `wss://`, the WebSocket transport of libzmq 4.3.5 inside TLS. libzmq builds
it only with `WITH_TLS` and GnuTLS 3.6.7 or later, and every option of it is a draft name, so the example is built only
in the TLS test build (`tools/run_websocket_test.sh --tls`), which has the draft API. Configuring that build runs
`tools/make_test_certs.sh`, which writes a throw-away authority, a certificate and a key for `localhost` and
`127.0.0.1`, and a second authority into `build-wss/test-certs`. The server sets its key and certificate with
`ZMQ_WSS_KEY_PEM` and `ZMQ_WSS_CERT_PEM`; each client makes its own trust choices with `ZMQ_WSS_TRUST_PEM`,
`ZMQ_WSS_TRUST_SYSTEM` and `ZMQ_WSS_HOSTNAME`. cppzmq has no wrapper for these names, so the example sets them through
the handle with `zmq_setsockopt()`. The program checks itself: every `PASS` line is a step that behaved as expected, a
`FAIL` line is one that did not, and the exit code is `1` when there is at least one `FAIL`. `tools/run_examples.sh`
runs it in the TLS build and skips it with a line in every other build.

## What you will learn

- Which libzmq build has `wss://`, and that `zmq_has("WSS")` names it in upper case.
- How the server gets its key and certificate, and how a client trusts an authority and checks a host name.
- What a client sees when it trusts another authority or names a host that the certificate lacks: a failed handshake
  without detail and a retry, again and again.
- Why a client without `ZMQ_WSS_HOSTNAME` checks no name at all.
- That the five WSS options are write-only, and that a server without a key ends the process.

## Before you start

1. Watch lecture L120 "wss: WebSocket over TLS with GnuTLS, certificates and the WSS options" (section S022) and L118
   for ws.
2. Install the build tools, the GnuTLS headers and openssl once: `sudo apt install build-essential cmake ninja-build
   python3 git libgnutls28-dev openssl`.
3. Open a terminal and go to the source directory of netcom, the directory that holds `CMakeLists.txt`.
4. If you cloned the repository just now, fetch its submodules once: `git submodule update --init --recursive`
5. Build libzmq with ws and wss and every test and example, and run them:
   `tools/run_websocket_test.sh --tls --build-dir build-wss`
6. The program of this example is `build-wss/netcom_example_48_secure_websocket`.

## Step 1: Read the certificates

Run `ls build-wss/test-certs`: `ca.pem`, `server.pem`, `server.key` and `other-ca.pem`. `server.pem` is signed by the
authority of `ca.pem` and names `DNS:localhost` and `IP:127.0.0.1` in its subject alternative names, which GnuTLS
compares with the host name of a client. `other-ca.pem` signed nothing that the server has. The script keeps files
that are valid for one more day, so every configure can call it. The keys are for the loopback interface only and never
go into the repository.

## Step 2: Run the example

Run `build-wss/netcom_example_48_secure_websocket`:

```
libzmq 4.3.5 curve=1 ipc=1 draft=1 tipc=1 pgm=0 norm=0 gssapi=0
transports tcp inproc ipc udp ws wss tipc
PASS zmq_has("WSS") is 1 in this build
PASS zmq_has("wss") is 0, the name is upper case
PASS the four PEM files of build-wss/test-certs were read
PASS the server took ZMQ_WSS_KEY_PEM and ZMQ_WSS_CERT_PEM
binding wss://127.0.0.1:5551/netcom
PASS last_endpoint of the REP is wss://127.0.0.1:5551/netcom
the server got a request, Peer-Address 127.0.0.1
round trip over wss://localhost:5551/netcom (4)
PASS the client that trusts ca.pem and names localhost got every reply
client monitor CONNECT_DELAYED value 0x00000073
client monitor CONNECTED value 0x00000010
client monitor HANDSHAKE_FAILED_NO_DETAIL value 0x00000016
client monitor DISCONNECTED value 0x00000010
client monitor CONNECT_RETRIED value 0x0000007A
PASS the client that trusts other-ca.pem saw HANDSHAKE_FAILED_NO_DETAIL
PASS then it connected again, CONNECT_RETRIED
the monitor of the client names its endpoint ws://localhost:5551/netcom
PASS the client that names example.org got no reply
the server got a request, Peer-Address 127.0.0.1
PASS the client without ZMQ_WSS_HOSTNAME got its reply over wss://127.0.0.1:5551/netcom: no name is checked
PASS the client that trusts the authorities of the system got no reply
PASS reading ZMQ_WSS_CERT_PEM back fails with EINVAL, the WSS options are write-only
every step behaved as expected
```

The directory in the third line is the absolute path of your build directory.

## Step 3: Read the trusted client

Find `// a client that trusts the authority and checks the name of the certificate`. `runClient()` sets
`ZMQ_WSS_TRUST_PEM` to the text of `ca.pem` and `ZMQ_WSS_HOSTNAME` to `localhost` before the connect; libzmq reads them
when it opens the connection. The endpoint is `wss://localhost:5551/netcom`, built by
`Endpoint::getSecureWebSocketEndpoint()`. The four requests come back, and the server sees `Peer-Address` as on `ws://`.

## Step 4: Fail the handshake

Find `// a client that trusts another authority fails the TLS handshake and tries again`. The client trusts
`other-ca.pem`, so GnuTLS refuses the certificate of the server. Its monitor reports `CONNECTED`, then
`HANDSHAKE_FAILED_NO_DETAIL` and `DISCONNECTED`, then `CONNECT_RETRIED`: libzmq does not tell a TLS failure from a
broken connection, the value of the failure is a stale errno that differs from run to run, and the client tries again
after every reconnect interval for as long as it lives. The server sees `HANDSHAKE_FAILED_NO_DETAIL` with
`ECONNRESET` for each try. The request stays queued, so the REQ never gets a reply. A client that names `example.org`
fails the same way, and so does one that trusts only the authorities of the system, which do not know the throw-away
one. The monitor of the client names its endpoint `ws://localhost:5551/netcom`, without the `s`: libzmq 4.3.5 prints
the address of the WebSocket part.

## Step 5: Leave out the host name

Find `// a wrong name, no name at all, and the trust of the system`. The client without `ZMQ_WSS_HOSTNAME` connects to
`wss://127.0.0.1:5551/netcom` and gets its reply. libzmq hands GnuTLS no name then, and GnuTLS checks only that a
trusted authority signed the certificate: any server with any certificate of that authority passes. Set the host name
on every client; the endpoint does not set it for you.

## Step 6: Abort without a key

Run `build-wss/netcom_example_48_secure_websocket --no-key`. The server binds without `ZMQ_WSS_KEY_PEM` and
`ZMQ_WSS_CERT_PEM`; `zmq_bind()` does not return, libzmq prints `Assertion failed: rc == GNUTLS_E_SUCCESS
(.../ws_listener.cpp:59)` and the process ends with the exit status `134`, SIGABRT. A broken PEM text ends the same
way: libzmq checks neither text when the option is set. Read the files and check them before the bind.

## Step 7: Ask for the usage

Run `build-wss/netcom_example_48_secure_websocket --help`. It prints the usage on the standard output and ends with the
exit code `0`:

```
usage: netcom_example_48_secure_websocket [options]
  --help          print this usage text and exit
  --cert-dir DIR  ca.pem, server.pem, server.key and other-ca.pem of tools/make_test_certs.sh (default build-wss/test-certs)
  --port PORT     port of wss://127.0.0.1:PORT/netcom (1024 to 65535, default 5551)
  --no-key        bind without ZMQ_WSS_KEY_PEM and ZMQ_WSS_CERT_PEM: libzmq asserts and the process aborts
```

The default of `--cert-dir` is the absolute path of `test-certs` in your build directory. An unknown option or
argument prints its reason and the same usage on the standard error and ends with the exit code `64`.

## Try it yourself

1. Run `tools/make_test_certs.sh --out-dir /tmp/certs --days 1` and point the example at it with `--cert-dir`; read
   the `kept` line of a second run.
2. Set `ZMQ_WSS_HOSTNAME` to `127.0.0.1` and connect by address: the certificate names `IP:127.0.0.1`, so it passes.
3. Compare wss with CURVE over `ws://`: which one can a browser speak, and which one needs a certificate authority?

## Where this is used

- `tests/test_DraftSecureWebSocket.cpp`: the round trip, the other authority with its retry, the wrong host name, the
  missing host name, the trust of the system and the write-only options.
- `tests/test_TransportWebSocket.cpp`: `wss://` in a build without TLS fails with `EPROTONOSUPPORT`.
- `netcom_fleet_web`: the browser dashboard of fleetscope (L119) gets TLS from wss or from a terminator in front of ws.
- Lecture: L120 (the build, the certificates, the options and the failures).
