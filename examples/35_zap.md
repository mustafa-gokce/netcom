# 35 ZAP

This example puts a `ZapHandler` in front of a CURVE server. The handler decides every handshake with an `AccessPolicy` that allows the key of alice and the PLAIN user bob. Alice gets in and her messages carry her name in the `User-Id` property. Mallory, whose key the policy does not know, is refused at the handshake. After the policy is reloaded without the key of alice, her next connection is refused too, while the handler goes on running.

## What you will learn

- What ZAP is: the protocol that libzmq uses to ask a handler on `inproc://zeromq.zap.01` whether a peer may connect, with the answer 200, 400 or 500.
- Why the handler must start before any secured socket binds: without a handler libzmq 4.3.5 lets every CURVE client that knows the server key in.
- How `AccessPolicy` decides: per ZAP domain, the allowed CURVE keys with their names, the PLAIN users with their password hashes and the address lists, and a domain that it does not know is denied.
- How the name of an allowed key becomes the `User-Id` property of every message of that connection, which is how a server knows who sent a message.
- How a policy is replaced while the handler runs, which is the revocation of a key.
- Why a ZeroMQ subscription is no authorisation: ZAP decides who connects, not what a connected peer subscribes to.

## Before you start

1. Watch lecture L054 "ZAP in C++: access policies, allow-lists, IP filters, user ids and hardening" (section S013).
2. Install the build tools once: `sudo apt install build-essential cmake ninja-build python3 git`. The steps of README.md, section "Building the project", also cover Windows with MinGW.
3. Open a terminal and go to the source directory of netcom, the directory that holds `CMakeLists.txt`.
4. If you cloned the repository just now, fetch its submodules once: `git submodule update --init --recursive`
5. Configure the build: `cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Debug`
6. Build every program: `cmake --build build`
7. The program of this example is `build/netcom_example_35_zap`.

To build only this example, run `cmake --build build --target netcom_example_35_zap`.

The program writes its result lines to standard output and the log lines of the sockets and of the handler to standard error. Add `2>/dev/null` to a command to see the result lines only. Leave the log lines on once: every denial is logged with the public key of the client, and never with a password.

## Step 1: Read the policy

Open `examples/35_zap.cpp`. Find `// the policy knows one domain`. `addDomain()` creates the domain `example` without a rule, so that a request of this domain is denied until a rule allows it. `allowCurveKey()` allows a public key under a name, `allowPlainUser()` allows a user with the hash of a password. The password of bob is random bytes in hex, it is not a constant of the program, and the policy keeps only its hash from `Crypto::hashPassword()`.

`AccessPolicy` is a plain value that you can copy and test without a socket. It checks the domain itself, because the option `ZMQ_ZAP_ENFORCE_DOMAIN` is a draft option in libzmq 4.3.5.

## Step 2: Read the order of the start

Find `// the ZAP handler starts before any secured bind`. `ZapHandler` is a worker with a thread of its own: it opens a REP socket in that thread and binds it to the ZAP endpoint of the context. `start()` returns when the socket is bound. Only then does the secured server bind.

The order matters. A CURVE socket asks the handler at every handshake, and when no handler is bound libzmq does not fail: it lets the peer in. Test `testZp29NoHandler` in `tests/test_Pitfalls.cpp` shows a stranger that gets in before the handler runs and is refused after it started.

## Step 3: Read the allowed client

Find `// alice is on the allow list`. The server has the option `zapDomain` set to `example`, and it is a PULL with `curveServer`. Alice connects with her key pair and the public key of the server. The handler receives a request with the domain, the address of the client, the mechanism and, for CURVE, the 32 bytes of the key of the client. `readZapRequest()` turns the key into 40 characters of Z85 text, the policy finds it, and the handler answers 200 with the name `alice` as the user id.

libzmq attaches the user id to every message of the connection. The example reads it with `Socket::getMessageProperty()` and the property name `User-Id`, and the server prints `(User-Id alice)`.

## Step 4: Read the refused clients

Find `// mallory knows the key of the server`. The handler answers 400 and libzmq closes the connection. The monitor of the server reports `HANDSHAKE_FAILED_AUTH` with the status code of the reply as its value, 400. The program waits for this event first and only then looks for the message of mallory, without waiting: it never arrives, because a refused handshake delivers nothing.

Find `// the allow list changes while the handler runs`. `reloadAccessPolicy()` replaces the table under a lock; the next request is decided by the new one. Alice connects again with the same key and is refused. The connections that were open before the reload stay open, because ZAP decides at the handshake. A program that must also end the old connections closes them itself.

## Step 5: Read PLAIN

Find `// PLAIN is served by the same handler`. PLAIN sends the user name and the password in clear text, so it is only for a link that is secured in another way. The handler gets a request with the mechanism PLAIN and two credentials. The policy checks the password against the hash with a comparison whose time does not depend on the password, and the user name becomes the user id.

## Step 6: Run the program

Run `build/netcom_example_35_zap 2>/dev/null`. You get:

```
== the ZAP handler starts first
ZAP handler listens on inproc://zeromq.zap.01
== an allowed key
server received: hello from alice (User-Id alice)
== a key that the policy does not know
event HANDSHAKE_FAILED_AUTH status 400
message of mallory arrived: no
== a revoked key
event HANDSHAKE_FAILED_AUTH status 400
message of the revoked alice arrived: no
== PLAIN with the same handler
server received: hello from bob (User-Id bob)
== counters of the handler
allowed 2, denied 2
```

Then run `echo $?`. It prints `0`. Run the program without `2>/dev/null` once: the lines `ZAP handler denied a CURVE peer of the domain "example" ... client key ...` come from the handler thread and name the key of the refused client.

## Step 7: Understand the output

- The refused clients cost no waiting time. The program waits for the monitor event of the refusal, which comes within milliseconds, and then checks without waiting that no message arrived.
- `status 400` is the code of the reply: 200 allows, 400 denies, 500 says that the handler could not decide, for example for a request that is not ZAP 1.0.
- `allowed 2, denied 2` counts decisions: alice and bob were allowed, mallory and the revoked alice were denied. The counters are atomic, so any thread may read them while the handler runs.
- The `User-Id` is empty for a peer that was not decided by a handler, such as a client of a socket without security. A server that needs to know the sender must check that the property is not empty.
- A subscription is no authorisation. If this server were a PUB socket, alice could subscribe to any topic: ZAP knew her key at the handshake, and it is not asked again for the topics. Lecture L092 shows how a proxy checks the prefixes against the user id.

## Step 8: Ask for the usage

Run `build/netcom_example_35_zap --help`. It prints the usage on the standard output and ends with the exit code `0`:

```
usage: netcom_example_35_zap [options]
  --help  print this usage text and exit
```

An unknown option or argument, such as `build/netcom_example_35_zap --unknown-option`, prints its reason and the same usage on the standard error and ends with the exit code `64`.

## Try it yourself

1. Delete the `if` block with the call `zapHandler.start()` and keep the construction. No handler binds the ZAP endpoint, libzmq decides nothing and lets every CURVE client that knows the server key in. Alice arrives without a `User-Id`, mallory and the revoked alice get in as well, the program waits ten seconds for each refusal that never comes and ends with the exit code `1`.
2. Change the domain of the CURVE server to `elsewhere`, in its call of `getServerOptions()`. Alice is refused too: the policy denies a domain that it does not know.
3. Add `accessPolicy.denyAddress(domain, "127.0.0.1");` before the handler is constructed. Every client of this computer is refused, because the deny list wins over every allow rule.

## Where this is used

- `tests/test_ZapHandler.cpp`: allow, deny, an unknown domain, PLAIN, the user id, the reload and the malformed requests.
- `tests/test_AccessPolicy.cpp`: the decision table on its own, with no socket.
- `tests/test_ApiZap.cpp`: the ZAP protocol of libzmq with a handler written by hand.
- `docs/SECURITY.md`: the threat model, the key handling and the ZAP policy chapter.
- Lectures: L054 (this example) and L092 (the fleet, where a key reload revokes a device).
