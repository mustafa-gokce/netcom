# 13 Threaded Server

This example builds the multithreaded server of the ZeroMQ guide in one process. Four client threads send requests on REQ sockets to a ROUTER socket on TCP. A proxy thread passes every message unchanged from the ROUTER to an inproc DEALER with `zmq_proxy`, and three worker threads answer on REP sockets that connect to that DEALER. Each client sends five requests and checks that every reply is its request in upper case, with the name of the worker that answered.

## What you will learn

- How a ROUTER front end and a DEALER back end together make a server that spreads requests over worker threads.
- Why the frames of a message, the routing id and the empty delimiter included, are handed on without being looked at, and how the reply finds its way back to the right client.
- What a proxy is, and why the example calls `zmq_proxy` of the C API instead of `zmq::proxy` of cppzmq.
- Why every client, every worker and the proxy is a thread with sockets of its own, and why the sockets never cross a thread.
- How one call, `context.shutdown()`, ends the proxy and every worker in order.

## Before you start

1. Watch lecture L018 "Pipelines and threads: PUSH, PULL, PAIR, kill signals and the ThreadPipe" (section S005).
2. Install the build tools once: `sudo apt install build-essential cmake ninja-build python3 git`. The steps of README.md, section "Building the project", also cover Windows with MinGW.
3. Open a terminal and go to the source directory of netcom, the directory that holds `CMakeLists.txt`.
4. If you cloned the repository just now, fetch its submodules once: `git submodule update --init --recursive`
5. Configure the build: `cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Debug`
6. Build every program: `cmake --build build`
7. The program of this example is `build/netcom_example_13_threaded_server`.

To build only this example, run `cmake --build build --target netcom_example_13_threaded_server`.

The program writes its result lines to standard output and the log lines of the sockets to standard error. Add `2>/dev/null` to a command to see the result lines only.

## Step 1: Read the proxy thread

Open `examples/13_threaded_server.cpp` and find `runProxy`. The proxy thread opens both ends of the server: a ROUTER socket, bound to the wildcard port of `127.0.0.1`, and a DEALER socket, bound to `inproc://threaded.back`. Clients connect to the front end, workers connect to the back end. Both ends bind, because they are the stable part of the server; the clients and the workers come and go.

The thread opens the sockets itself, because a socket belongs to the thread that opened it (rule R-257), and `zmq_proxy` uses both sockets in that thread. The main thread needs the port that the system picked, so the proxy thread hands `getLastEndpoint()` over in a `std::promise`. Find `// the front endpoint is known once the proxy thread has bound it`: main waits for the future with `wait_for`, at most `startTimeout`, and an empty endpoint says that the proxy thread could not open its sockets.

## Step 2: Read the proxy call

Find `zmq_proxy(frontSocket.getHandle(), backSocket.getHandle(), nullptr)`. The call moves every message with all of its frames from the front end to the back end and back again, in a loop inside libzmq, until the context shuts down. For a request that is three frames: the routing id that the ROUTER added to name the client, the empty delimiter that the REQ socket added, and the body. The reply comes back with the same envelope, and the ROUTER reads its first frame, finds the client with that routing id and sends the rest to it.

`zmq_proxy` never returns with success. It returns `-1` when the context shuts down, with the error `ETERM`, and that is the ordered stop of this example; any other error is worth a warning. cppzmq wraps the call as `zmq::proxy`, and that function throws `zmq::error_t` whenever `zmq_proxy` returns, so it always ends with an exception. netcom never throws, so the example calls the C function and reads `zmq_errno()`.

The DEALER sends each request to the next connected worker in turn, so the work spreads over the three threads. Nobody has to know how many workers there are.

## Step 3: Read a worker

Find `runWorker`. The thread opens a REP socket, connects it to the back end and adds one to `readyCounter`. REP is the lock-step server socket: it receives one request and must answer it before it receives the next. The answer is the request in upper case followed by the name of the worker, for example `HELLO 1.3 (worker 2)`, and each worker counts its answers in its own element of `answerCounts`.

The worker polls for a request for at most one poll period (100 ms) at a time. Find `// a shut down context ends the worker`: when main shuts the context down, the poll returns `TERMINATED` and the loop ends. The workers do not know the clients. A REP socket takes the envelope of a request away when it receives it and puts it back on the reply, so the same code works behind a DEALER and a ROUTER.

## Step 4: Read the clients

Find `runClient`. A client opens a REQ socket in its own thread and connects it to the front end. REQ is lock-step too: it sends a request, waits for the reply and only then sends the next. `sendTextsWithin()` repeats a send that returns `WOULD_BLOCK` until the connection exists, which a REQ socket needs before it takes its first message, and `receiveTextsWithin()` waits for the reply. Both stop at the deadline of the request, `REQUEST_TIMEOUT_MSEC` of Settings. Each reply must start with the request in upper case, and the client counts the correct ones.

## Step 5: Read the start and the end

Find `// let every worker connect before the first request arrives`. A DEALER sends only to connected peers, so a request that comes before the first worker would wait in the proxy. The main thread waits until `readyCounter` reaches 3, at most `startTimeout`, and then starts the clients. Find `// shut the context down`: the clients finish their five requests and end by themselves; then `context.shutdown()` ends `zmq_proxy` and the poll of every worker, every thread closes its own sockets, and `join()` waits for all eight threads.

## Step 6: Run the program

Run `build/netcom_example_13_threaded_server 2>/dev/null`. You get these lines (the port and the shares of the workers vary):

```
Started the front end on tcp://127.0.0.1:36159 and the back end on inproc://threaded.back
3 workers are connected to the back end
4 clients sent 5 requests each
worker 0 answered 7 requests
worker 1 answered 7 requests
worker 2 answered 6 requests
clients received 20 correct replies
every request got its reply from a worker thread
```

Run `echo $?`. It prints `0`.

## Step 7: Understand the output

- The three `answered` lines add up to 20: 4 clients times 5 requests. The program counts the answers on the worker side and the correct replies on the client side, and the exit code is `1` when either number is not 20.
- The DEALER deals the 20 requests in turn, so the workers answer 7, 7 and 6; which worker gets 6 depends on the order in which the workers connected.
- Nothing in the server code names a client. The routing id frame is the only address, and the ROUTER makes it up for every connection.

## Step 8: Ask for the usage

Run `build/netcom_example_13_threaded_server --help`. It prints the usage on the standard output and ends with the exit code `0`:

```
usage: netcom_example_13_threaded_server [options]
  --help  print this usage text and exit
```

An unknown option or argument, such as `build/netcom_example_13_threaded_server --unknown-option`, prints its reason and the same usage on the standard error and ends with the exit code `64`.

## Try it yourself

1. See who answered. The reply ends with `(worker N)`. In `runClient`, print `texts.at(0)` for the first client only, and run the program a few times to see how the requests of one client move between workers.
2. Change `workerCount = 3` to `1` in `main`. All 20 requests are answered by one thread. Then change it to `8`: nothing breaks, the work spreads thinner.
3. Make the workers slow. Add `std::this_thread::sleep_for(std::chrono::milliseconds(50));` before the answer in `runWorker`. The clients wait longer, but the order of every client stays correct, because REQ and REP are lock-step.
4. Watch the traffic. Open a third socket in `runProxy`, a PUB bound to `inproc://threaded.capture`, and pass its handle as the third argument of `zmq_proxy`. libzmq sends a copy of every frame that passes to that socket, and a SUB in another thread can print them.

## Where this is used

- `tests/test_ApiDealerRouter.cpp`: the envelope of ROUTER and DEALER through the libzmq API.
- `tests/test_ApiProxy.cpp` and `tests/test_Proxy.cpp`: `zmq_proxy`, `zmq_proxy_steerable` and the `Proxy` class of netcom.
- `RouterServer` and `WorkerPool` (example 31) are this server as a library, with peer limits and workers that ask for work.
- Lectures: L018 (this example) and L044 (the router server).
