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
| Impersonation of a client | ZAP: a handler checks the public key of every client against an allow list | A stolen secret key is an allowed client until the key is revoked |
| Unknown peer | ZAP: a domain, an address or a key that the policy does not list is denied | Without a running handler libzmq 4.3.5 lets every CURVE client that knows the server key in |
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
| GSSAPI | Kerberos | optional | not used by netcom |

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
