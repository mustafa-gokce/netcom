# 14 STREAM HTTP

This example shows the STREAM socket, the one ZeroMQ socket that speaks plain TCP instead of ZMTP. A STREAM server answers an HTTP request with a reply that any web client understands. By default the program tests itself: a second STREAM socket in another thread plays the web client, asks for `/` and for `/missing` and checks the two replies. With the word `serve` the same server waits for a real web client, such as `curl`, until you press Ctrl-C.

## What you will learn

- How a STREAM socket delivers raw TCP bytes as a message of two frames: the routing id of the connection and the bytes.
- How a zero-length message tells that a peer connected or disconnected (the stream notify of ZeroMQ).
- How to reply to the same peer by sending its routing id first, and how a message with empty bytes closes the connection.
- Why a server collects the bytes of a request until it sees the empty line of HTTP: TCP may split a request into pieces.
- When a STREAM socket is the right tool (a peer that does not speak ZeroMQ) and why the main path of netcom never uses it.

## Before you start

1. Watch lecture L019 "STREAM sockets: raw TCP peers, an HTTP reply to a web client, stream notify" (section S005).
2. Install the build tools once: `sudo apt install build-essential cmake ninja-build python3 git`. The steps of README.md, section "Building the project", also cover Windows with MinGW.
3. Open a terminal and go to the source directory of netcom, the directory that holds `CMakeLists.txt`.
4. If you cloned the repository just now, fetch its submodules once: `git submodule update --init --recursive`
5. Configure the build: `cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Debug`
6. Build every program: `cmake --build build`
7. The program of this example is `build/netcom_example_14_stream_http`.

To build only this example, run `cmake --build build --target netcom_example_14_stream_http`.

The program writes its result lines to standard output and the log lines of the sockets to standard error. Add `2>/dev/null` to a command to see the result lines only.

## Step 1: Read the helpers of a STREAM message

Open `examples/14_stream_http.cpp` and find `sendStreamMessage` and `receiveStreamMessage`. A STREAM socket always works with two frames. The first is the *routing id* that the socket makes up for each TCP connection, the second holds the bytes of that connection. `receiveStreamMessage()` copies both frames. `sendStreamMessage()` puts the routing id in front of the bytes; the socket looks the connection up by it and writes the bytes to the TCP stream, with no ZMTP header at all.

## Step 2: Read the server loop

Find `serveRequests`. The loop polls the server socket and reads the waiting messages. There are three cases.

- Empty bytes: the first one of a connection says *a peer connected*, a second one says *a peer left*, because the peer closed first. The program keeps the bytes of every connected peer in a map by routing id, so the notification and the data of a peer meet in the same entry.
- Bytes without a complete request: `received += bytes` adds them. TCP is a stream and may deliver `GET / HTTP/1.1\r\nHost: x` and the rest in two pieces. A peer that sends more than `maximumRequestSize` (8192) bytes without the end of a request is closed, so that one peer cannot make the map grow without a limit.
- Bytes that contain `\r\n\r\n`: the request is complete. The server takes its first line, builds the reply, sends it and then sends an *empty message* to the same routing id. That empty message closes the connection from the server side. A close from the server side brings no notification, so the server erases the entry of the peer right away.

Find `getHttpResponse` and `getRequestTarget`. The reply has a status line, three headers and a body. `Content-Length` says how long the body is and `Connection: close` says that the server closes after the reply, which is why a client knows where the reply ends.

## Step 3: Read the client of the self-test

Find `runClient`. The client is a second STREAM socket in its own thread, a stand-in for `curl`: it connects, waits for its own connect notification (the routing id in it names the server), sends the request line with a `Host` header and collects the bytes until the empty message of the close. The client has a deadline of 5 seconds, so a broken server cannot hang it.

Find `// the self-test lets a second STREAM socket in another thread play the web client`. The main thread serves while the client thread asks for `/` and `/missing` one after the other. When the client thread is done it sets `stopRequested`, and only then does the server leave its loop. Find `// serve until the client is done`: the server must stay in its loop until each close went out. The close of a STREAM connection is a short exchange of commands between the socket and the I/O thread of libzmq, and the socket takes part in it only while the program calls it, in a poll, a send or a receive. A server that stops polling right after its last reply leaves the last client waiting for the close until the deadline of that client. At the end the program checks that two requests were served and compares the replies with `getHttpResponse()`.

## Step 4: Run the self-test

Run `build/netcom_example_14_stream_http 2>/dev/null`. You get these lines (the port varies):

```
Started the STREAM server on tcp://127.0.0.1:39405
server: a peer connected
server: GET / HTTP/1.1 -> 200 OK
server: a peer connected
server: GET /missing HTTP/1.1 -> 404 Not Found
client read 111 bytes for / and 101 bytes for /missing
the client got a 200 for / and a 404 for /missing
```

Run `echo $?`. It prints `0`.

## Step 5: Run the server for a real web client

Start the server: `build/netcom_example_14_stream_http serve 2>/dev/null &`. It listens on port 8080 of `127.0.0.1`. In the same terminal run `curl -i http://127.0.0.1:8080/`:

```
HTTP/1.1 200 OK
Content-Type: text/plain
Content-Length: 27
Connection: close

hello from a STREAM socket
```

Run `curl http://127.0.0.1:8080/other` and you get `not found`. Stop the server with `kill %1`, or press Ctrl-C when it runs in the foreground. It prints `Stopped the STREAM server after 2 requests` and ends with the exit code `0`. The options `--port <port>` and `--requests <count>` change the port and let the server end after that many requests, which the end-to-end scripts use.

## Step 6: Understand the output

- `a peer connected` appears once per connection. `a peer left` appears only when the client closes first; in the self-test the server closes every connection itself, so the line never appears there.
- `111 bytes for /` is the length of the whole reply: the status line, the headers and the 27 bytes of the body. The program compares the text byte by byte, not only the length.
- A wrong command line, such as `serve --port 0`, prints its reason, `option --port needs a number from 1 to 65535, got 0`, and the usage text and ends with the exit code `64`. The options `--port` and `--requests` belong to `serve`, so they are refused without it.

## Step 7: Ask for the usage

Run `build/netcom_example_14_stream_http --help`. It prints the usage on the standard output and ends with the exit code `0`:

```
usage: netcom_example_14_stream_http [options] [serve]
  --help            print this usage text and exit
  --port PORT       port of the web server with serve (1 to 65535, default 8080)
  --requests COUNT  requests after which serve ends, 0 for no limit (0 to 4294967295, default 0)
  Without arguments a STREAM socket plays the web client and the server answers it.
  serve waits for a real web client, such as curl, until Ctrl-C.
```

An unknown option or argument, such as `build/netcom_example_14_stream_http --unknown-option`, prints its reason and the same usage on the standard error and ends with the exit code `64`.

## Try it yourself

1. Add a path. In `getHttpResponse`, answer `/time` with the text `HostClock` time. The new case needs one more `if` and no change in the loop, because the loop does not know about HTTP.
2. Send the request in two pieces. In `runClient`, send `GET / HTTP/1.1\r\n` first and `Host: localhost\r\n\r\n` in a second `sendStreamMessage()` call. The server prints the reply once, after the second piece.
3. Forget the close. Remove the second `sendStreamMessage()` call after the reply, the one with the empty bytes. The server still answers, but each client waits for the close until its deadline of 5 seconds, so the self-test takes 10 seconds instead of a fraction of one.
4. Ask with a web browser. Start `serve` and open `http://127.0.0.1:8080/`. Most browsers also ask for `/favicon.ico`, so the server prints a second request and answers it with a 404.

## Where this is used

- `tests/test_ApiStream.cpp`: the same calls through the libzmq API, with a STREAM socket as the raw client.
- The `LegacyGateway` of the fleet study bridges a device that speaks a plain protocol into the ZeroMQ system with a STREAM socket.
- Lectures: L019 (this example) and L046 (the port table of the programs, where port 8080 of `serve` is listed).
