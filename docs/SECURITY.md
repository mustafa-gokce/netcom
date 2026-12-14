# Security

This document describes what the security of netcom protects, how the keys are handled and how the ZAP handler decides
who may connect. It is the source of the lectures L052 to L054 and L092. The chapters of the case studies are added
with their lectures.

## 1. Threat model

ZeroMQ 4.3.5 secures a connection between two sockets. It does not secure a system. The table lists the threats of a
message system, the layer of netcom that stops each one and what stays open.

| Threat | Stopped by | What stays open |
|---|---|---|
| Eavesdropping on the network | CURVE: every message after the handshake is encrypted with ephemeral keys, so a later theft of a key does not decrypt old traffic (forward secrecy) | Endpoints, the number of messages and their sizes stay visible. NULL and PLAIN send everything in clear text |
| Tampering with a message | CURVE: every message carries an authentication tag and a nonce that counts up | Everything on a NULL connection |
| Replay of a recorded message | CURVE: a repeated or reordered nonce closes the connection, and a recorded connection can not be played again because its keys were ephemeral | CURVE does not stop a client that sends the same request again on a new connection. The envelope carries a request id and the sent time, so the application can refuse a request id that it saw and a sent time outside its window |
| Impersonation of the server | CURVE with server key pinning: the client knows the public key of its server in advance | A client that does not pin the key talks to whoever answers |
| Impersonation of a client | ZAP: the `ZapHandler` checks the public key of every client against an allow list | A stolen secret key is an allowed client until the key is revoked |
| Unknown peer | ZAP: a domain, an address or a key that the policy does not list is denied | Without a running handler libzmq 4.3.5 lets every CURVE client that knows the server key in, see section 5 |
| Denial of service | `maxmsgsize` (the maximum message size of the build), the maximum frame count, the handshake timeout, the heartbeat timeouts, the high water marks, the maximum socket count, the MessagePack limits of the decoder, the per-peer `RateLimiter` of the `RouterServer` | A client that is allowed may still send as many valid messages as its rate allows. A REP socket that receives a request above the maximum frame count answers it with an error, so that it does not stall |
| Key theft | Key files outside the repository, the permissions of the deploy scripts, no secret in a log, a constant or a test | Anybody who reads the secret key file is that client or that server |
| Metadata exposure | Nothing in ZeroMQ: addresses, ports, timing and sizes are visible to the network | A VPN hides the inner addresses and ports; timing and sizes stay visible. TLS is not part of stable ZeroMQ 4.3.5 |
| A subscription is not an authorisation | Nothing in ZeroMQ. ZAP decides who connects, never what a connected peer subscribes to. A proxy that must restrict the topics reads the subscription messages itself and checks the prefixes against the User-Id of the peer | A PUB socket sends to every peer whose subscription matches. Any allowed peer may subscribe to the empty prefix and receive everything |
| Remote code execution through input | Decoders with limits and no evaluation of received text. `eval()` of remote input is remote code execution | An application that runs a received command string |

### Mechanisms

| Mechanism | Credentials | Confidentiality | Use |
|---|---|---|---|
| NULL | none | none | an inproc link, a loopback link in a test, a link behind a VPN |
| PLAIN | user name and password in clear text | none | only on a link that another layer secures; the same ZAP handler serves it |
| CURVE | Curve25519 key pairs | yes, with forward secrecy | every link that leaves one computer |
| GSSAPI | Kerberos | optional | not used by netcom; the `ZapHandler` answers 500 to its requests |

CURVE does not authorise. A key that completes the handshake is a key that was able to start the handshake, and nothing
more until the ZAP handler has decided.

## 2. CURVE key handling

- A key pair is two keys of 32 bytes. libzmq writes them as texts of 40 characters in the Z85 encoding.
  `CurveKeys::generate()` creates a pair, `CurveKeys::getPublicKey()` derives the public key from a secret key, and
  `CurveKeys::getZ85Text()` and `getZ85Bytes()` convert. Every call of the C API is checked for `-1` and for a null
  pointer, because cppzmq has no key helpers.
- The server holds its own pair. The client holds its own pair and the public key of the server, which pins the server.
  A client that pins a wrong key or a swapped key, its own public key in the place of the key of the server, fails its
  handshake, and the server reports `HANDSHAKE_FAILED_PROTOCOL` on its monitor. A key with a trailing newline has 41
  characters and does not get that far: `CurveKeys::getKeyStatusType()` says `WRONG_SIZE` and the socket does not open,
  it reports `OPTION_FAILED`. `KeyStore` drops the line end when it reads its own files.
- A key file has two lines at most: `<name>.key` holds the public key and `<name>.key_secret` holds both keys.
  `KeyStore` takes its directory at run time. A name may hold only letters, digits, minus and underscore, and no name of
  a Windows device, so no file outside the directory is touched. `loadKeyPair()` checks that the secret key gives the
  public key.
- A secret key is never printed, never logged and never a constant of a program or of a test. The tests generate their
  keys at run time. A program that must show a key shows the public key only.
- The library holds no platform code (rule R-259): no file under `security/` uses a platform macro or a call of one
  operating system. So `KeyStore` creates its files with the default permissions, on Linux those the umask gives, and
  it replaces a file of the same name. The permissions of a secret file are set by the deploy scripts of lecture L108, for example
  `chmod 600` on Linux and an access list for the user on Windows. A key directory must be readable by the service user
  only. A secret file must never be in a repository, in an image of a container or in a backup that other people read.
- Options beyond a file are an environment variable, a secret that the platform mounts and the key store of the
  operating system. An environment variable is often visible to other processes of the same user, to its children and
  to crash dumps. A mounted secret is a file and has the same permission question. The key store of the operating system
  is the best place and needs platform code, which belongs to the program and not to the library.

## 3. Hardening limits

Each limit stops one attack. The values come from `core/include/Settings.h` and from the build values of the
`CMakeLists.txt`.

| Limit | Attack |
|---|---|
| `ZMQ_MAXMSGSIZE`, the maximum message size of the build | a peer that announces a huge frame |
| The maximum frame count of the build | a peer that sends a message of thousands of empty frames |
| The handshake timeout | a peer that opens a connection and never finishes the handshake |
| The heartbeat period and timeout | a peer that vanishes and holds its resources |
| The high water marks | a slow or malicious peer that makes the sender queue without bound |
| The maximum socket count | a program that opens sockets without bound |
| The per-peer `RateLimiter` of the `RouterServer` | an allowed peer that sends valid requests as fast as it can |
| The MessagePack limits of the decoder | a small message that claims a huge array, map or string, or a deep nesting |
| Authentication before decoding | an unknown peer that makes the program decode its bytes |

## 4. The ZAP handler

`ZapHandler` is a worker with a thread of its own. It opens a REP socket in that thread and binds it to
`inproc://zeromq.zap.01` in the shared context. libzmq sends one request for every handshake of a socket that has a
security mechanism, and the handler answers it. The frames of a request, as RFC 27 gives them, are the version `1.0`, a
request id, the domain, the address of the peer, the identity, the mechanism and the credentials. The reply holds the
version, the request id, a status code, a status text, the user id and the metadata.

| Status | Meaning |
|---|---|
| 200 | the peer may connect, the user id becomes the `User-Id` property of every message of that connection |
| 400 | the peer is denied, the monitor reports `HANDSHAKE_FAILED_AUTH` with the code as its value |
| 500 | the handler could not decide, for example for a malformed request or a mechanism that it does not serve |

## 5. The ZAP policy

- The ZapHandler must start before any secured bind. Without a handler on the ZAP endpoint libzmq 4.3.5 does not fail:
  it lets every CURVE client that knows the server key in. `ZapHandler::start()` returns when its socket is bound, and
  only then may a secured socket bind. `tests/test_Pitfalls.cpp` shows a stranger that gets in before the handler runs
  and is refused after it started.
- One handler serves the whole context. A second handler fails to bind and `start()` reports it.
- `AccessPolicy` is a pure decision table, tested without a socket. It works per ZAP domain. A domain that it does not
  know is denied, and a domain without a rule is denied. The policy checks the domain itself because the option
  `ZMQ_ZAP_ENFORCE_DOMAIN` is a draft option in libzmq 4.3.5. A CURVE server that has no domain set asks the handler with
  an empty domain, which the policy denies like every domain it was not given.
- A denied address list wins over every allow rule. An allowed address list, when a domain has one, restricts the peers
  to those addresses. This replaces the deprecated `tcp_accept_filter`.
- A CURVE rule allows a public key under a name. The name is the user id and reaches the receiver as the `User-Id`
  message property. Where a ZAP handler runs, a receiver that needs to know the sender checks that it is not empty.
- A PLAIN rule holds the hash of the password of a user, never the password. `AccessPolicy` checks a password with
  `Crypto::getPasswordValid()`, which is `crypto_pwhash_str_verify()` of libsodium: it hashes the password again with
  the salt and the cost of the stored hash and compares in constant time. `Crypto::getEqual()` is the constant-time
  comparison of bytes. The hash costs time on purpose, and it runs in the thread of the handler, so a burst of PLAIN
  handshakes waits in line there. Passwords are never constants of a program or of a test; the examples and the tests
  generate them at run time.
- Every denial is logged once by the handler thread with the mechanism, the domain, the address, the status and, for
  CURVE, the public key of the client or, for PLAIN, the user name. The password is never logged. A counter of the denials
  and a counter of the allowed requests are atomic, so any thread may read them.
- The handler never holds its lock across a socket call. It decides under the lock, leaves the lock and then sends the
  reply.
- A REP socket must always answer, or its next receive stalls. A malformed request, a wrong version, a wrong number of
  frames, a key that is not 32 bytes or a mechanism that the handler does not serve gets the answer 500 with the request
  id that the handler read, and the handler counts it as malformed. A request of more frames than the maximum frame
  count of the build is dropped by the socket and answered with 500, without a request id, if the reply of six frames
  fits. A request of NULL has six frames, of CURVE seven and of PLAIN eight. The small-limit build of the tests has a
  frame count of 4, so it can not send this reply either, and the handler warns about it when it starts.
- A subscription is not an authorisation. ZAP knows the peer at the handshake and is never asked about the topics. The
  XPUB of libzmq 4.3.5 passes a subscription up with the User-Id of its peer, but by default it applies it first and
  passes up no repeated one, so a publisher that decides by the User-Id needs `ZMQ_XPUB_MANUAL`. One XPUB port per
  consumer class with its own ZAP domain is the alternative.

## 6. Checklist

1. Generate a key pair for every server and every client. Keep the secret files outside the repository.
2. Set the permissions of every secret file in the deploy script.
3. Give every client the public key of its server.
4. Start the `ZapHandler` before the first secured bind and check that `start()` succeeded.
5. Give every secured socket a ZAP domain, and give every domain its rules.
6. Restrict the topics in the application, never through a subscription.
7. Read the denial log after every deployment.
