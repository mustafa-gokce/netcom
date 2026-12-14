# 34 CURVE

This example generates CURVE key pairs, writes them to key files in the working directory, reads them back and uses them for a real handshake. A client that pins the public key of its server delivers a message through the encrypted connection. A client that pins another key fails its handshake and delivers nothing. The program prints the handshake events of the server, so you see both outcomes.

The server of this example runs without a ZAP handler, so CURVE encrypts and pins the server, but it does not choose the clients: every client that knows the public key of the server gets in. Example 35 adds the handler that decides who may connect.

## What you will learn

- What a CURVE key pair is: two keys of 32 bytes that libzmq writes as text of 40 characters in the Z85 encoding, and how the public key follows from the secret key.
- How `CurveKeys` wraps the libzmq C API, because cppzmq has no key helpers, with every `-1` and every null pointer checked.
- How `KeyStore` keeps a pair in two files, `<name>.key` with the public key and `<name>.key_secret` with the pair, and why a name such as `../example34-server` is refused.
- What server key pinning is: the client knows the public key of its server in advance, so a man in the middle has no key to show.
- What the handshake looks like in the monitor events of the server: `HANDSHAKE_SUCCEEDED` for the right key, `HANDSHAKE_FAILED_PROTOCOL` for the wrong one.

## Before you start

1. Watch lecture L053 "CURVE in practice: key pairs, Z85, key files and server key pinning" (section S013).
2. Install the build tools once: `sudo apt install build-essential cmake ninja-build python3 git`. The steps of README.md, section "Building the project", also cover Windows with MinGW.
3. Open a terminal and go to the source directory of netcom, the directory that holds `CMakeLists.txt`.
4. If you cloned the repository just now, fetch its submodules once: `git submodule update --init --recursive`
5. Configure the build: `cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Debug`
6. Build every program: `cmake --build build`
7. The program of this example is `build/netcom_example_34_curve`.

To build only this example, run `cmake --build build --target netcom_example_34_curve`.

The program writes its result lines to standard output and the log lines of the sockets to standard error. Add `2>/dev/null` to a command to see the result lines only. The program writes four key files into the directory where you run it, `example34-server.key`, `example34-server.key_secret`, `example34-client.key` and `example34-client.key_secret`, and removes them at the end. The names are its own, so no key file of yours is replaced. Run it with `--keep` to keep them.

## Step 1: Read the key pairs

Open `examples/34_curve.cpp`. Find `// generate the key pairs`. `CurveKeys::generate()` calls `zmq_curve_keypair()` and fills a `CurveKeyPair` with two texts of 40 characters. It returns a status, `VALID` or, with a libzmq that was built without CURVE, `NOT_AVAILABLE`.

`printKeys()` prints the public key and only the length of the secret key. A secret key is never printed and never logged. It derives the public key from the secret key with `CurveKeys::getPublicKey()` and compares it with the public key of the pair, and it shows the Z85 test vector of its specification: the eight bytes `86 4F D2 6F B5 59 F7 5B` are the ten characters `HelloWorld`. A key of 32 bytes is the same thing with 32 bytes: Z85 turns every four bytes into five characters.

## Step 2: Read the key files

Find `// keep the pairs in key files of the working directory`. `KeyStore` takes its directory at run time, here `.`, never as a constant of the library. `saveKeyPair()` with the name `example34-server` writes `example34-server.key` with the public key and `example34-server.key_secret` with both keys, and it replaces a file of the same name. `loadKeyPair()` reads the secret file and checks that the secret key gives the public key, so a file that was edited by hand or damaged is refused. `loadPublicKey()` reads the public file only, which is what a client needs for the key of its server.

The key files get the permissions of the umask of the process, because the library holds no platform code. Whoever deploys the program sets the permissions of the secret file, for example `chmod 600 example34-server.key_secret`. A name may hold only letters, digits, minus and underscore, so `../example34-server` is refused with `WRONG_NAME` and no file outside the directory is touched.

## Step 3: Read the handshake

Find `// the server holds the pair that it read from its file`. The server socket is a PULL with `curveServer` set and its own pair. The client socket is a PUSH with its own pair and the public key of the server in `curveServerKey`. That is the pinning: the client sends its HELLO command to the key that it knows, and only the owner of the matching secret key can answer it.

The program opens a `Monitor` on the server socket, which reports the events of the connections. `waitForEvents()` polls the monitor socket until the handler of the example has counted the event. The message of the client goes through the encrypted connection, and the server prints `server received: hello over CURVE`.

## Step 4: Read the wrong key

Find `// a client that pins another key than the key of the server`. The second client pins its own public key instead of the key of the server, which is the mistake of swapped keys. The server can not open the HELLO box of this client, the handshake fails with a protocol error before any authentication, and the message of the client never arrives. The example checks that `receive()` finds nothing.

Without the monitor you would see nothing at all: the client says CONNECTED, its send says SENT and then silence. The events are the way to see the failure.

## Step 5: Run the program

Run `build/netcom_example_34_curve 2>/dev/null`. You get, with other keys because they are random:

```
== key pairs
public key:  7pn3Jtd*#?908PJllQx3^znCEeI<vbk/JxaObF)P
secret key:  40 characters, never printed
public key derived from the secret key: equal
8 bytes as Z85 text: HelloWorld
Z85 text back to the bytes: equal
== key files
written: ./example34-server.key and ./example34-server.key_secret
key pair read back: equal
public key read back: equal
name ../example34-server: WRONG_NAME
== handshake with the pinned key
server received: hello over CURVE
event HANDSHAKE_SUCCEEDED
== handshake with a wrong key
event HANDSHAKE_FAILED_PROTOCOL
message of the wrong client arrived: no
== key text
key with a trailing newline: WRONG_SIZE
key files removed, run with --keep to keep them
```

Then run `echo $?`. It prints `0`. With `--keep` the files stay, and `cat example34-server.key` shows the public key as one line of 40 characters.

## Step 6: Understand the output

- The 40 characters of the public key are the Z85 text of 32 bytes. Z85 uses 85 printable characters, among them quotes and brackets, so quote the key in a shell.
- The order `HANDSHAKE_SUCCEEDED` before the received line is not fixed: the monitor reports the event a moment after the message arrives. The program waits for both.
- `HANDSHAKE_FAILED_PROTOCOL` means that the peer broke the rules of the handshake. A client with the wrong server key does exactly that. A client that the server knows but does not allow gives `HANDSHAKE_FAILED_AUTH` instead; example 35 shows it.
- The last check is the pitfall of the key file: a text file ends with a newline, and a key of 41 characters is no key. `getKeyStatusType()` says `WRONG_SIZE`, and `KeyStore` cuts the line ending of its own files, so a file that you edit by hand with an editor still loads.
- A wrong command line, such as `--keeep`, prints its reason, `unknown option --keeep`, and the usage text and ends with the exit code `64`.

## Step 7: Ask for the usage

Run `build/netcom_example_34_curve --help`. It prints the usage on the standard output and ends with the exit code `0`:

```
usage: netcom_example_34_curve [options]
  --help  print this usage text and exit
  --keep  keep the key files of the run
```

An unknown option or argument, such as `build/netcom_example_34_curve --unknown-option`, prints its reason and the same usage on the standard error and ends with the exit code `64`.

## Try it yourself

1. Run with `--keep` and open `example34-server.key_secret` with a text editor. It holds the public and the secret key, which is why the permissions of this file matter and the public file is safe to hand out. Delete the files afterwards.
2. Add a line to `main` that loads a pair that has no file, `keyStore.loadKeyPair("nobody", loadedServerKeys)`. It returns `NOT_FOUND`. The status tells a missing file from a damaged one: a file with a key of the wrong length gives `WRONG_SIZE`, and a secret key that does not give the public key is refused too.
3. In `main`, give the client `loadedServerPublicKey + "\n"` instead of `loadedServerPublicKey`. The socket refuses to open with `OPTION_FAILED`, because libzmq takes a key only as 40 characters of text or as 32 bytes, and the program ends with the exit code `1` before any handshake.

## Where this is used

- `tests/test_CurveKeys.cpp` and `tests/test_KeyStore.cpp`: key generation, derivation, the Z85 alphabet, key files and every refused name.
- `tests/test_ApiCurve.cpp`: the CURVE API of libzmq, with pinned keys, wrong keys and the monitor events.
- `tests/test_Pitfalls.cpp`: the swapped keys and the key text with a newline as pitfalls of lecture L056.
- `docs/SECURITY.md`: the key handling chapter, with the permissions of the key files.
- Lectures: L053 (this example) and L054 (ZAP, which decides who may connect, example 35).
