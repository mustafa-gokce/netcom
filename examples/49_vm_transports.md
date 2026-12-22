# 49 VM Transports

This example carries requests and replies over two transports that are not IP: `vmci://`, the transport of VMware's
Virtual Machine Communication Interface, which libzmq 4.3.5 opens as an `AF_VSOCK` socket on Linux, and `tipc://`, the
Transparent Inter-Process Communication of telecom clusters, which addresses a service by its name instead of a host
and a port. vmci needs `WITH_VMCI` and VMware's header `vmci_sockets.h`, so the example is built only in the VMCI test
build (`tools/run_vmci_test.sh`). tipc is in every Linux build whose build host has `linux/tipc.h`, but the running
host needs the `tipc` kernel module for `AF_TIPC`; without it the tipc steps print a skip line. libzmq 4.3.5 has no
`vsock://` scheme: on Linux `vmci://` already is vsock. The program checks itself: every `PASS` line is a step that
behaved as expected, a `FAIL` line is one that did not, and the exit code is `1` when there is at least one `FAIL`.
`tools/run_examples.sh` runs it in the VMCI build and skips it with a line in every other build.

## What you will learn

- How a `vmci://` endpoint names a context id and a port, and that the context id 1 is the local host.
- Which types the four VMCI options take, and that none of them can be read back.
- How a `tipc://` endpoint names a service range to bind and a service instance to connect.
- Why a TIPC client of libzmq 4.3.5 needs the domain `@0.0.0` on a node without a TIPC address.
- Where vsock and TIPC are used: agents in VMware, QEMU/KVM, Firecracker and Kata guests, and clusters on TIPC.

## Before you start

1. Watch lecture L121 "TIPC, VMCI and vsock: transports for clusters and virtual machines" (section S022).
2. Install the build tools once: `sudo apt install build-essential cmake ninja-build python3 git curl`.
3. Open a terminal and go to the source directory of netcom, the directory that holds `CMakeLists.txt`.
4. If you cloned the repository just now, fetch its submodules once: `git submodule update --init --recursive`
5. Load the kernel modules once as root: `sudo modprobe -a vsock_loopback tipc`. A plain user can bind both afterwards;
   the vmci steps also need a datagram vsock transport, Step 2 tells why.
6. Build libzmq with VMCI and every test and example, and run them: `tools/run_vmci_test.sh --build-dir build-vmci`.
   The script fetches VMware's header into the build directory by a pinned commit and its hash first.
7. The program of this example is `build-vmci/netcom_example_49_vm_transports`.

## Step 1: Run the example

Run `build-vmci/netcom_example_49_vm_transports`:

```
libzmq 4.3.5 curve=1 ipc=1 draft=0 tipc=1 pgm=0 norm=0 gssapi=0
transports tcp inproc ipc tipc vmci
PASS zmq_has("vmci") is 1 in this build
PASS bind vmci://*:5552, last_endpoint vmci://*:5552
PASS ZMQ_VMCI_BUFFER_SIZE takes a uint64_t and refuses an int with EINVAL
PASS ZMQ_VMCI_BUFFER_MIN_SIZE, _MAX_SIZE and ZMQ_VMCI_CONNECT_TIMEOUT were set
PASS reading ZMQ_VMCI_BUFFER_SIZE back fails with EINVAL, the VMCI options are write-only
round trip over vmci://1:5552 (4)
PASS every request over vmci got its reply
PASS bind tipc://{5552,0,0}, last_endpoint names the port id: tipc://<0.0.0:1669979066>
PASS the client of tipc://{5552,0} found no server in the domain 1.0.0 and retried
round trip over tipc://{5552,0}@0.0.0 (4)
PASS every request over tipc got its reply
every step behaved as expected
```

The number in the port id of TIPC differs from run to run.

## Step 2: Read the vmci endpoint

Open `examples/49_vm_transports.cpp` and find `// the REP binds every context, the REQ connects context id 1`.
`Endpoint::getVmciEndpoint()` writes `vmci://*:5552` for `Definitions::VMCI_ANY_CONTEXT_ID` and `vmci://1:5552` for
`Definitions::VMCI_LOCAL_CONTEXT_ID`. A guest reaches its host at context id 2, the host reaches a guest at the id
that the hypervisor gave it; context id 1 stays on the machine, which the module `vsock_loopback` carries. The port is
a number of 32 bits: a bind of `vmci://*:*` gets a port such as `2647526474`. A message over vmci carries no
`Peer-Address` property, `zmq_msg_gets()` returns `NULL` for it.

The VMware header finds the address family by opening a datagram `AF_VSOCK` socket. `vsock_loopback` has no
datagrams; the datagram socket needs a transport such as `vmw_vsock_vmci_transport`, which a VMware host or guest loads.
Without one the header returns -1, the bind fails with `errno 97 Address family not supported by protocol` and the
example prints `skip vmci: ...` and passes. The runner of the VMCI job in CI measured exactly that.

## Step 3: Set the VMCI options

Find `// the four options are set before the connect`. `ZMQ_VMCI_BUFFER_SIZE`, `ZMQ_VMCI_BUFFER_MIN_SIZE` and
`ZMQ_VMCI_BUFFER_MAX_SIZE` take a `uint64_t`; an `int` is refused with `EINVAL`. `ZMQ_VMCI_CONNECT_TIMEOUT` takes an
`int` of milliseconds. libzmq stores all four and offers no way to read them back: `zmq_getsockopt()` fails with
`EINVAL`. cppzmq 4.11.0 wraps them, `zmq::sockopt::vmci_buffer_size` and the others; the example sets them through the
handle. libzmq 4.3.5 applies them to each connection with two surprises: it sets the minimum and the maximum as the
buffer size too, so the last one that is not 0 wins, and a connect timeout of 1000 ms or more aborts the process after
the connect.

## Step 4: Read the tipc endpoints

Find `// the server binds a service range`. `Endpoint::getTipcEndpoint(5552, 0, 0)` writes `tipc://{5552,0,0}`, the
service type 5552 with the instances 0 to 0; types below 64 belong to the system, and libzmq refuses them:
`zmq_bind()` returns `-1` and leaves a stale `errno`, measured `EAGAIN`.
`last_endpoint` does not repeat the range: it names the port id of the socket, `tipc://<0.0.0:REF>`. A client connects
a service instance, `tipc://{type,instance}`, and the kernel picks a socket that bound a range around it, on any node of
the cluster: no IP plan inside the cluster.

## Step 5: Name the domain

Find `// a client without a domain looks in 1.0.0 and retries`. libzmq 4.3.5 fills in the lookup domain `1.0.0` when a
TIPC endpoint has none, a zone of the old TIPC addresses. A node without a TIPC address, which is every Linux host that
has the module and no bearer, finds nothing there: the client reports `CLOSED` and `CONNECT_RETRIED` again and again.
`Endpoint::getTipcEndpoint(5552, 0)` therefore writes `tipc://{5552,0}@0.0.0`, the domain of every node, and the
requests come back. Run `build-vmci/netcom_example_49_vm_transports --tipc` on a host without the module: the bind
fails with `errno 97 Address family not supported by protocol` and the example prints a skip line and passes.

## Step 6: Ask for the usage

Run `build-vmci/netcom_example_49_vm_transports --help`. It prints the usage on the standard output and ends with the
exit code `0`:

```
usage: netcom_example_49_vm_transports [options]
  --help       print this usage text and exit
  --vmci       run the vmci steps only
  --tipc       run the tipc steps only, a skip line without the tipc module
  --port PORT  vmci port and TIPC service type (65 to 65535, default 5552)
```

An unknown option or argument prints its reason and the same usage on the standard error and ends with the exit code
`64`.

## Try it yourself

1. Run the vmci steps inside a QEMU guest with a `vhost-vsock-pci` device and connect the host from the guest at
   context id 2. The guest needs a datagram vsock transport too (Step 2), without one the example prints its skip line.
2. Bind `tipc://{5552,0,9}` and connect `tipc://{5552,3}@0.0.0` and `tipc://{5552,12}@0.0.0`: which one finds the
   server?
3. Unload the module with `sudo modprobe -r tipc` (with no socket open) and run `--tipc` again.

## Where this is used

- `tests/test_TransportVm.cpp`: the vmci round trip to context id 1, the wildcard port and the missing `Peer-Address`,
  the four options, the tipc round trip with the domain of every node or the `EAFNOSUPPORT` of a host without the
  module, and the retry of a client without the domain.
- The scheduled `transports` job of CI: its vmci entry loads the modules and runs this example and those tests.
- Lecture: L121 (TIPC, VMCI and vsock).
