# Design of OmniModbus

For the engineer who reviews or changes the library. It says how the library meets its [requirements](requirements.md), whose IDs are used here, and why it is built this way. The [headers](../include/omnimodbus) hold the contract of each call, and the [guides](README.md#guides) show the use; this page does not repeat them.

Status: **approved** by the owner on 2026-12-25, and built for all features of 1.0. [Section 11](#11-open-points) has what is open. Owner of this page: the maintainers.

**The decision:** the Modbus logic is a set of state machines that do no input or output and get the time from outside. One small transport interface connects them to Linux, Zephyr or the user's own code. Every operation exists as a *step* that never waits, with the exceptions in [section 3](#3-execution-model). The easy blocking calls are a loop around that step, so there is only one implementation of the protocol.

Labels: *standard*, *documented but optional* or *project-specific workaround*. *Project-specific* alone means our own choice where the standard leaves the point open; it works around nothing. Numbers are marked *measured* or *estimated*. [Section 12](#12-sources) has the sources.

Words: a *PDU* (protocol data unit) is the part of a message that is the same on TCP and on a serial line. *RTU* (Remote Terminal Unit) is the binary form of Modbus on a serial line.

## 1. Layers

```mermaid
flowchart TD
    app["application"] --> api["client.h, server.h<br/>blocking calls and steps"]
    app -. "with its own connection" .-> frames
    api --> machines["connection state machines (private)<br/>time limits, order, silence; no I/O"]
    machines --> frames["pdu.h, tcp_frame.h, rtu_frame.h<br/>messages and frames"]
    machines --> transport["transport.h<br/>receive, send, wait, time"]
    transport --> tcp["tcp.h"]
    transport --> linux["serial_linux.h"]
    transport --> zephyr["serial_zephyr.h"]
    transport --> own["the user's own"]
```

| Part | Files in `src/` | Owns | Does not know |
|---|---|---|---|
| Messages and frames | `pdu.c`, `tcp_frame.c`, `rtu_frame.c`, `result.c`, `convert.c` | Nothing; the caller's buffers | Time, connections |
| Client and server, with one state machine for each connection | `client.c`, `server.c`; for a serial line also `client_line.c`, `server_line.c`; `tables.c` has the ready-made tables | Received bytes, reply, time limits, open request, the caller's settings | Sockets, ports, threads |
| Transport | `tcp.c`, `serial_linux.c`, `serial_linux_baud.c`, `serial_zephyr.c`, `transport.c` | Socket or port, the clock, waiting, RS-485 direction | Modbus messages |

Reasons:

- **Protocol without I/O** is *documented but optional* ([sans-I/O](https://sans-io.readthedocs.io/how-to-sans-io.html)). Tests feed bytes and a clock and need no network, no threads and no real time.
- **The state machines stay private.** A user who has another transport implements `transport.h` and keeps the easy calls (PLT-5). Two public ways to do the same would double what we must keep stable.
- **One socket source serves Linux and Zephyr** (*documented but optional*), because Zephyr offers a subset of the BSD socket calls with the prefix `zsock_`. The private header `sockets.h` maps the names, so the application does not need `CONFIG_POSIX_API`.

A build leaves out roles and transports by source file (ROL-3); [Leave parts out](build.md#leave-parts-out) has the options.

## 2. Shapes considered

| | A: steps, chosen | B: blocking calls over the user's read and write | C: a library thread for each instance |
|---|---|---|---|
| A call waits only when asked (QUA-1) | yes | no | yes |
| One thread for many connections, none started by the library (QUA-3) | yes | no: a message that stops halfway holds all the others | no |
| Time limits tested on a simulated clock (QUA-2) | yes | partly | no |
| RAM for a server with 8 clients, *estimated* | 5 KiB and one stack | 5 KiB and 8 stacks | 5 KiB and one stack of the library |
| Data functions run in | the caller's thread | the caller's thread | a thread that the caller did not start |
| Size of the library | largest | smallest | between |

B is the shape of nanoMODBUS, for example. It breaks QUA-1 and QUA-3. C is the shape of Zephyr's own stack, which works in a kernel work queue; it breaks QUA-3, and each user has to lock their data.

## 3. Execution model

One core offers two forms (*project-specific*): blocking calls for a program or thread that does only this, and steps for an event loop or several instances in one thread. This is the whole blocking form of the client, from [`src/client.c`](../src/client.c):

```c
static enum omb_result run(struct omb_client *client, const struct omb_request *request)
{
	enum omb_result result = omb_client_start(client, request);

	if (result != OMB_OK) {
		return result;
	}
	while ((result = omb_client_step(client)) == OMB_PENDING) {
		const struct omb_transport *transport = client->transport;

		transport->ops->wait(transport->context, omb_client_deadline(client));
	}
	return result;
}
```

**Recommendation for users:** the blocking form, with one thread for each serial line and one for each TCP server.

- `step` never waits, with two exceptions on Zephyr: [TCP without a free network buffer](#5-tcp) and a serial line with [drivers that call the handler in a loop](#zephyr). It takes what has arrived, sends what fits, checks the time limits and returns.
- A step does a limited amount of work, so that no peer can hold it. A server takes at most one new client, and one request for each connection. A client takes at most 16 messages, so it finds the reply behind at most 15 others. The next step of a server starts with the next connection. What is left makes the next wait return at once.
- The time is a 64-bit count of microseconds from a clock that never goes back. It does not wrap, so no comparison needs care.
- Apart from these, only the lookup of a host name waits. It happens once, in `omb_tcp_client_init()`. A reconnect uses the addresses that it found; otherwise a step could wait.

**Stopping a server.** There is no call for it (*project-specific*). `omb_server_run()` returns after `wait_ms`, so a flag of the program ends its loop. On Linux, a signal handler also ends the wait, because `poll()` is never restarted after one, also with `SA_RESTART` (*standard* on Linux, signal(7); POSIX leaves this open for `poll()`). Only the moment between the look at the flag and the wait stays open, and `wait_ms` limits it. Who must stop at once has an own event loop and adds a descriptor: the self-pipe of select(2) (*documented but optional*) on Linux, `zvfs_eventfd()` on Zephyr. [Stop a server](event-loop.md#stop-a-server) shows the use. Rejected:

| A call that wakes the server from outside | Why not |
|---|---|
| A descriptor in each server | Two more file descriptors with a pipe or one with `eventfd()`, and one more entry of `poll()`. On Zephyr it needs `CONFIG_ZVFS_EVENTFD`, a larger `ZVFS_EVENTFD_MAX` and `ZVFS_POLL_MAX`, also for programs that never stop. A serial line on Zephyr waits on a semaphore instead, so there would be two mechanisms |
| A new function `wake()` in `struct omb_transport_ops` | Every transport, also a user's own, has to supply it, and it would be the only function that another thread may call. This opens the rule "one object, one thread" (QUA-5) |
| Short waits inside `omb_server_run()` that look at a flag of the server | The thread wakes up without need, which the caller did not ask for. The same as a short `wait_ms`, which the caller can choose already |

**Names and the heap (QUA-4).** A numeric address is read with `inet_pton()` (*standard*), which needs neither the heap nor a lookup. For a name, Linux uses `getaddrinfo()`, which the requirement allows; the system sets its time limit. On Zephyr, `getaddrinfo()` takes its result from `calloc()`, so the library uses the resolver call below it, `dns_get_addr_info()` (*documented but optional*). It sends each question only once, so the library asks a second time if no answer comes; all questions together take about 5 s at most (*project-specific*). The resolver itself uses no heap: the tests run in an image that has none. With offloaded sockets that call does not exist, and only numeric addresses work.

## 4. Public API

The [API reference](api.md) lists all calls, settings, defaults and results. This section has the choices behind them.

**Names (*project-specific*).** A call that only prepares an object ends with `_init`; opening is always `omb_client_open()` or `omb_server_open()`. What builds, checks or answers a PDU without a connection begins with `omb_pdu_`, on both sides. A setting for a delay says between what: `byte_gap_ms` is the longest pause that the other side may make, and `piece_gap_ms` a delay that the adapter adds.

**Stability.** Until 1.0, every header may change with a release, and the [change log](../CHANGELOG.md) lists it. Only the numbers of `enum omb_result` stay, because applications may store them. After 1.0, the parts that are hard to change are `transport.h`, `struct omb_access` and these numbers. A reason to decide again before that: a second system without a clock or without a way to wait for several sources.

### Transport

A *channel* is one connection. A client and a serial line use channel 0; a TCP server has one for each client, and `OMB_LISTENER` for the listening socket.

- **No interest, no event.** Who wants nothing from a connection sets `want` to 0. Otherwise bytes that nobody takes would end every wait at once. A client without a request does the same, also while its connection is still opening: nobody would act on the end of that wait, so the program's loop would spin.
- **One transport serves one client or server** from its `open` to its `close`; another one gets `OMB_ERROR_ALREADY_OPEN` (*project-specific*). `in_use` says so, because the transport's own `open` cannot: while it connects, a further call goes on with the attempt, and after a lost connection it starts again. The member has no pointer to the client or server, because only the one that has the transport open ever closes it.
- **Work of the transport itself,** such as switching the direction of a line, has its time in `step_us`. The deadline of the client or server is then not later, so an own event loop needs nothing new (*project-specific*). After the calculated end of sending, the state machine also asks `sent()` every millisecond, also during a delay. Rejected: to rely on these questions alone. The first one comes only after that calculated end, which is too late to begin the frame.
- **The memory is the caller's** (QUA-4). `struct omb_tcp` and `struct omb_serial` start with their `struct omb_transport`. A TCP server needs memory for one entry of `poll()` for each connection, and one more for listening.
- **The name of a serial device is copied,** up to 255 bytes, because a name that the program built in a local array would be gone when the port opens again (*project-specific*).
- **A server takes its address only in numbers,** because a name could mean another interface than the caller thinks (SEC-5, *project-specific*).
- **Port 0** lets the system choose the port of a server (common practice, but [not verified](#not-verified)), and `omb_tcp_port()` tells it. The tests need this (*project-specific*).

**For an own event loop (API-4),** `omb_tcp_poll_entries()` and `omb_serial_poll_entries()` say what to wait for, and the deadline of the client or server until when. This is the same on Linux and Zephyr.

- The entries leave out a connection without a wanted event, because `poll()` reports its end all the same (*standard*, POSIX).
- `serial_linux.h` names `struct pollfd` itself, because C99 does not allow the type name `omb_pollfd` in two headers.
- `omb_poll_timeout()` turns a deadline into the time-out of `poll()`: -1 for no limit (*standard*, POSIX), and a part of a millisecond counts as a whole one, or the loop would spin. The library's own waits use it, too. It takes a time and not a client or server, so a program can first choose the earliest of several (*project-specific*). Rejected: one function each for client and server, as `curl_multi_timeout()` does for libcurl (*documented but optional*). With several of them, the program would still have to compare time-outs, and -1 is the smallest number but the longest time.

### Client (TCP client, RTU master)

- **`omb_client_open()` only starts to connect.** It returns the error of a port or connection that fails at once, and then the client is closed, because no later call could succeed. With "connect again" on, one can, so it returns `OMB_OK` there (*project-specific*). The first request waits for the connection and reports a later failure. The time to connect starts with this request, because nobody waited before.
- **One request structure,** `struct omb_request`, serves the step form, and the blocking calls fill it, too. Its arrays belong to the client until the result is there.
- **A `reply` with less than `OMB_PDU_MAX` bytes is an argument error,** because a reply that does not fit would show only after the request was carried out (*project-specific*).
- **`omb_client_is_connected()` tells what the client knows** and asks no system call (*project-specific*; a query of this kind is *documented but optional*, for example `MQTTClient_isConnected()` of Eclipse Paho). Rejected: a look at the socket. It would still not find a peer that has gone without a word, and a program that relies on it would skip the check of the result.

Defaults with a reason of their own; the others follow from API-3, API-5, API-6 and API-9:

| Setting | Default | Reason |
|---|---|---|
| `connect_ms` | 5 s | The TCP guide (4.2.2) warns of 75 s when this is left to the system |
| `reply_ms` | 1 s | Serial specification 2.4.1: from 1 s at 9600 baud. A TCP server has the same time to take the request |
| `whole_reply_ms` | 5 s | Ends a reply that trickles in |
| `broadcast_ms` | 100 ms | Serial specification 2.4.1: 100 to 200 ms |

### Server (TCP server, RTU slave)

- **A fault of one client never ends the server.** Only a failure of the listening socket or of the serial port does.
- **The unit of a slave has no default,** because every slave on a line needs its own.
- **Data functions get a structure,** `struct omb_access`, with the application's context, the unit and the address of the client (SRV-1). It can grow later without a change of every function (*project-specific*).
- **Data functions return `enum omb_result`** and not a byte, because a byte would cut 0x100, an error of the library, to 0, and a failed access would pass for a good one (*project-specific*). An exception code goes to the client; any other error gives exception 4.
- **A write function that refuses has stored nothing;** `pdu.h` has the one exception to this rule. The ready-made tables check the whole range before they write (SRV-3).
- **Other function codes** go to one optional function, `other_function` (FC-7). `begin` and `end` surround each request for a lock (SRV-4), and `accept` can refuse a new client by its address (SEC-4).

**Who is connected (API-11).** `closed` in the settings is called once for each client that had a place and lost its connection, also in `omb_server_close()`, so a program can release what it holds for a client in one place. `omb_server_peer()` gives the address of the client on a channel. A notice of a lost connection is *documented but optional*, for example `MQTTClient_connectionLost()` of Eclipse Paho; the form is *project-specific*:

- **The notice comes after the connection is closed.** When a new client takes the place of an idle one, the notice for the old one comes after `accept` for the new one.
- **No notice of a new client.** `accept` comes too early for it, because the client can still be refused for lack of a place. `omb_server_peer()` shows who is there. Rejected: a second function in the settings, which would say the same twice.
- **TCP only.** A serial line has no connection that a client could lose. When the port fails, `omb_server_step()` returns the error.

Defaults with a reason of their own:

| Setting | Default | Reason |
|---|---|---|
| `whole_message_ms` | 5 s | SEC-2. A limit for the gap alone would let a client send one byte at a time for minutes |
| `send_ms` | 5 s | SEC-2. On TCP, it ends a connection only when the system's buffers are full, see [section 9](#9-when-something-goes-wrong) |
| `idle_ms` | off | A quiet client is no fault. When another client needs the place, SEC-3 frees it after `replace_idle_ms`, 60 s |

### Trace

The trace (API-8) runs in the thread that calls `step`, once for each frame: when the transport has taken the last byte of a sent frame, and when a received frame is complete or dropped, with the reason. It must not call the same client or server. Without it, nothing is written anywhere.

### Results

One type for all calls, `enum omb_result`: 0 is success, 1 to 0xFF is the exception from the other side, and the library's own errors start at 0x100.

- **Every exception code but 0 is handed on,** by client and server, because devices also use codes that the specification does not define; its section 7 lists the codes and does not forbid others (*project-specific*). A callback can so pass on the exception of a device unchanged. Rejected: exception 4 in place of an unknown code, because the cause is lost.
- **"Not open" and "already open" have results of their own** (*project-specific*). A new user makes these mistakes easily, and with `OMB_ERROR_ARGUMENT` would look for a wrong address or quantity instead. A step without an open request stays `OMB_ERROR_ARGUMENT`: only a program with its own loop can meet it. Rejected: a result for each wrong argument, because all have the same remedy.
- **Not through `errno`,** because an exception from a device is not a system error. After `OMB_ERROR_SYSTEM`, `system_error` in the transport has the `errno` value.

## 5. TCP

**Client.** Each request goes through these phases:

```mermaid
stateDiagram-v2
    state "Idle" as idle
    state "Connecting" as connecting
    state "Clearing: drop what waits from earlier requests" as clearing
    state "Sending" as sending
    state "Draining: the frame leaves the port" as draining
    state "Receiving" as receiving
    [*] --> idle
    idle --> connecting: start, without a connection
    idle --> clearing: start, with a connection
    connecting --> clearing: connected
    clearing --> sending: nothing waits, a serial line is silent
    sending --> draining: the transport has the whole frame
    draining --> receiving: the frame has left, on TCP at once
    receiving --> idle: result
```

A failure in any phase ends the request, or begins it again if the rules below the table allow that. What happens to a TCP connection:

| Event | Connection | Details and reason | Label |
|---|---|---|---|
| Time-out before any byte of a reply | Stays open | The transaction identifier tells a late reply apart (TCP-4) | *standard* (TCP guide 4.4.1.3) |
| Late replies to earlier requests wait before the right one | Stays open, but is closed if the time is over and a part of a further message is there | One step takes up to 16 messages and only then looks at the time. A program that steps late thus still finds the right reply behind up to 15 of them, and does not repeat a write for nothing. When the time is over, the request ends in this step. Rejected: read on for some time, which needs a second time limit and more states | *project-specific* |
| Time-out while it sends | Closed | The server has a part of the request, and the next one would continue it | *project-specific* |
| A reply that began does not end in its time | Closed | Nobody knows when the rest comes | *project-specific* |
| Broken header | Closed | The start of the next message is unknown | *project-specific* |
| The peer closes, a system error, or a time-out while it connects | Closed | No connection is left to use | *project-specific* |
| Clearing on a connection that was idle | Stays open, but is closed if late replies still come when the time for the reply is over | One message for each step. The client drops late replies and notices a server that has closed in the meantime. A part of a late reply stays in the decoder, so that the rest completes it later. With "connect again" on, it connects before it sends, and this is no retry | *project-specific* |

With "connect again" on, a request opens the connection once, also when it is repeated. A request that was already sent is repeated only if the caller set retries. The repetition has a new transaction identifier.

If a host name has several addresses, one attempt to connect tries them in turn. An address that does not answer uses up the time of the attempt, so the next attempt starts with the next address (*project-specific*). The transport keeps up to four addresses.

**Server, for each connection:** receive one message, answer it, send the whole reply, and only then receive again. One step answers at most one request for each connection. Requests that arrive together wait in the system's buffer (TCP-3). A client that does not read its replies stops only itself.

To need no second buffer, the server asks the system for exactly the bytes that are missing in the current message. This costs two receive calls for each message in place of one (*project-specific*). `omb_tcp_decoder_missing()` tells how many bytes these are.

**New clients.** One for each step, in this order:

1. `accept` takes the client from the system. A client that gave up in the meantime is no error.
2. The application sees its address and may refuse it. A refused client is closed here and never costs a good client its place (SEC-4).
3. If a connection is free, the client gets it. If not, the server closes the connection that was idle longest, provided it was idle for the set time. Otherwise it closes the new client (SEC-3).

Closing the oldest unused connection is *standard* (TCP guide 4.2.1); the minimum time is *project-specific*. If the system has no descriptor or memory left for a new client, the server goes on with its connections and looks for new clients again after 100 ms, then after twice the time, up to 1 s. Without the pause, the waiting client would end every wait at once. The pause and its times are *project-specific*.

**Socket options:** no delay, keep-alive and address reuse, as the TCP guide recommends (4.3.2, *standard*). Zephyr has the last two only with their own options. A failure to set one of the three is not an error. On Linux, every send has `MSG_NOSIGNAL`; otherwise a closed connection would end the program.

**Zephyr's own network** differs from POSIX in these points (read in 4.5.0, [section 12](#12-sources)):

- **It can wait on a non-blocking socket.** Without a free buffer, it waits for one when it connects, sends, receives (to announce a new window) and closes. This is an exception to QUA-1 that the library cannot avoid. `NET_TCP_PKT_ALLOC_TIMEOUT` limits each wait: 100 ms by default, 10 ms at the shortest; the examples set 10 (*documented but optional*). The waits of all connections in one step add up. When a send gets no buffer, it fails with `ENOBUFS`, and the library tries again later.
- **A connection that has ended** gives `ENOTCONN`, which the library treats as closed.
- **There is no half-close.** When the client ends its side, Zephyr ends the other one too. A client that does so before it has the reply gets none; the server closes the connection at once.
- **Its limits are low.** By default, one poll call takes 3 entries (`ZVFS_POLL_MAX`), and the network has 6 contexts (`NET_MAX_CONTEXTS`) and 4 connections, or 8 with IPv4 and IPv6 (`NET_MAX_CONN`). A server with 4 clients needs more poll entries, and with one IP family more connections. The [Zephyr guide](zephyr.md#tcp) has the rule for each option.

**Unit:** a TCP server answers every unit, also 0, because the address of a directly connected device has no meaning on TCP (TCP guide 4.4.1.2). The data functions see the unit and can refuse it.

**IPv6:** a server listens on one address of one family. The library switches IPv4 off on an IPv6 socket, and a failure to do so is an error (*project-specific*). Otherwise IPv4 clients would show up with an IPv6 form of their address, and a filter by address could miss them. A device that needs both opens two servers.

## 6. Serial line

### The end of a frame

The specification ends a frame after 3.5 characters of silence. A program sees the silence only through the system, which can hide it or invent one:

| Effect | Cause | Result without a counter-measure |
|---|---|---|
| A frame arrives in pieces | A USB adapter holds bytes for up to 16 ms; a UART reports bytes only when its hardware buffer has filled to a level | The first piece looks like a complete, damaged frame |
| Frames arrive together | The same delay, while the master already polls the next unit | A slave sees another unit's exchange and its own request as one damaged frame |

The state machine therefore uses two times. `silence` is 3.5 characters, or 1.75 ms above 19200 baud (*standard*). `piece_gap` is the longest delay that this transport can add: equal to `silence` on Zephyr and 20 ms on Linux by default, both settable (*project-specific*).

**Receiving, slave.** The buffer has 264 bytes: the largest frame, 256, and the 8 bytes of a short request behind it. The slave never asks the transport for more bytes than are free.

```mermaid
stateDiagram-v2
    state "Out of step: drops everything" as out
    state "Receiving" as receiving
    state "Replying" as replying
    state "Draining: the reply leaves the port" as draining
    state "Echoing: waits for the rest of the echo" as echoing
    state "Port closed" as closed
    [*] --> out: open
    out --> receiving: pause of piece_gap
    receiving --> out: damaged bytes, or no possible frame
    receiving --> replying: request for its unit carried out
    replying --> receiving: too late to reply
    replying --> out: too late, and bytes came before the reply (local_echo)
    replying --> draining: the port has the whole reply
    draining --> echoing: the reply has left
    echoing --> receiving: echo complete, or none comes
    echoing --> out: wrong echo
    replying --> closed: limit has passed
    draining --> closed: limit has passed
```

A failure of the port closes it in any state. It starts out of step, because a slave that opens the port can be inside a frame.

After each `receive`, the slave takes complete frames from the front. The function code gives the possible lengths, for a request, a reply or an exception. The frame is the longest of them with a valid checksum, and it is complete only when no longer one is still possible. A longer one stops being possible when its checksum is wrong, or at a pause of `piece_gap`. "For this slave" means a request for its unit or a broadcast write:

| Bytes at the front | Before `silence` | After `silence` | After `piece_gap` |
|---|---|---|---|
| A complete frame that is not for this slave | Drop it, keep the bytes behind it | The same | The same |
| A complete request for this slave, nothing behind it | Hold it | Carry it out | Carry it out |
| The same, with bytes behind it | Drop it: its master has moved on | The same | The same |
| A longer frame is still possible | Wait | Wait | The longest valid frame counts, as in the rows above. Without one, drop all; the next byte starts a new frame |
| A function code that the library does not know, so the length is unknown | Wait | Wait | All bytes must be one valid frame. If not, drop all; the next byte starts a new frame |
| No possible length has a valid checksum, or more bytes than a frame can have | Drop all, out of step | The same | Drop all; the next byte starts a new frame |
| Bytes that the port reports as damaged | Drop all, out of step | – | – |

Out of step, the slave no longer knows where a frame starts, so it drops everything until a pause of `piece_gap`.

`omb_rtu_next_request()` in `rtu_frame.h` does this. The state machine measures the time and drops the bytes while it is out of step.

- This is a *project-specific workaround* for SER-3. The rejected alternative is to search for a valid frame at any place in the buffer. By chance, one in 65536 places passes the checksum, and the result could be a write that nobody sent.
- **Why the longest length:** the first bytes of a frame can pass as a shorter frame. This is no rare accident: unit 3, code 4, address 0x0083 always starts like a reply without data, so this request would never be answered. Behind a shorter frame, the data of a reply could also be read as a write. The price is a reply after `piece_gap` instead of `silence` when a request could be the start of a longer reply. For codes 1 to 4 these are the addresses from 0x0400.
- **Known limit, a write that nobody sent:** it needs data that look like a whole write with a valid checksum, and one of two faults. Either the line pauses for `piece_gap` inside the frame, and the bytes before or after this pause are whole frames, the write as the last one. Behind a write that comes after the pause, a `silence` is enough. These are the same bytes as real frames, so no receiver can tell them apart. Or the frame is damaged, and its bytes up to a `silence` divide into whole frames. `piece_gap` must therefore not be set shorter than the real delay.
- **Known limit, a lost broadcast:** a broadcast with another frame behind it in the buffer is dropped, and its master does not notice. This happens only if the slave does not look at the line during the master's wait after a broadcast, 100 ms or more. The rejected alternative is to carry it out at once: data inside a damaged frame would then need no silence behind them to be written.
- **Known limit, unknown length:** a frame with an unknown code that arrives together with a request for this unit makes both unreadable. The master repeats its request. "Unknown" means outside the public codes of the specification; the library knows the lengths of all public codes, also of those that it does not serve, except 43/13 and code 8 with sub-function 0, whose data have any length.
- Test for writes inside other frames: replies and echoes whose first 8 bytes pass as a frame and whose data hold valid writes, in random pieces with `silence` between them. Nothing is carried out.
- Test for the size: a reply of 255 bytes from another unit and a request of 8 bytes for this unit, in one block, in blocks of every size, and in single bytes.
- Test for the restart: one noise byte, or a request that is cut off, then a pause, then a good request, which is answered.
- Gaps of more than 1.5 characters are accepted (requirements, decision 5).

**Receiving, master.** The end of a reply:

| Function code in the reply | The reply is complete when |
|---|---|
| An exception | 5 bytes are there |
| 5 to 8, 11, 15, 16, 22 | The fixed length of this code is there |
| 1 to 4, 12, 17, 20, 21, 23, 24 | The length from its own byte count is there |
| 43/14 | The list of objects has ended: each object has its own length |
| Any other, 43/13, and code 8 with sub-function 0 | A pause of `piece_gap` has passed, and everything received is one frame with a valid checksum from this unit |

`omb_rtu_reply_missing()` in `rtu_frame.h` gives the length, and the master never asks the transport for more. The length comes from the reply alone, not from the request (*project-specific*): a reply with a wrong byte count is then reported at once, and a raw request needs no rule of its own. The check against the request follows, as on TCP. A reply that ends before its length, by a pause of `piece_gap`, is damaged. A frame of another unit is dropped and the wait goes on (*standard*); if no other reply follows, the result is `OMB_ERROR_UNIT_MISMATCH`.

### Sending

A slave replies at the earliest 3.5 characters after the request. A master keeps the same silence before each request and discards what it received before (*standard*). After a damaged reply it stays quiet until the time for the reply is over (SER-8). After a time-out, a very late reply to the same function and length can still pass for the next one: RTU has no identifier, so the time for a reply must be longer than the slowest device needs.

How the master keeps these rules (*project-specific*):

- It reports a damaged reply at once. The next request, or the repeated one, then waits for the rest of the time. After damaged or dropped bytes, also after a frame of another unit, it waits for a pause of `piece_gap`, because the rest of a frame can still be on its way. Closing the client forgets both waits.
- If the line is not silent within the time for a reply, at least twice `piece_gap`, the request ends with `OMB_ERROR_TIMEOUT`. Nothing is sent after this limit, and the port stays open.
- Bytes that come before the request has left are no reply and are dropped, unless `local_echo` is set. On Linux, `ignores_baud` switches the calculated time off for a line that is faster than its baud rate, such as a simulator or a device with a USB port of its own; then only the driver says when the request has left. Always keeping early bytes is rejected: an echo that nobody expects would pass for the reply to codes 5 and 6.
- Frames of other units are read past in the same way as late replies on TCP ([section 5](#5-tcp)): one step takes up to 16 frames, and then the time counts.
- If the request itself does not leave in time, the port is closed: a part of it is still in the driver, and the next request would continue it.
- After a broadcast, received bytes are dropped until the wait is over.

How the slave keeps them (*project-specific*):

- While its reply leaves, it takes nothing but its echo, and other received bytes wait in the system. On a line without real timing, they can already be the next request. Only with `local_echo`, it drops what comes before the first byte of the reply (see Echo).
- If the reply has not left at its limit, the port is closed and `omb_server_run()` returns `OMB_ERROR_TIMEOUT`, because a part of the reply can still be in the driver. The limit comes before any more sending: what the driver takes after it is behind a gap and no frame. A program that does not step until the limit gets the same result, although the reply may have left.

**Too late to reply.** A slave whose program was busy elsewhere finds an old request. A reply now would collide with other traffic. The slave therefore drops a request whose last byte came in more than 500 ms (settable) ago. If the data functions themselves took longer, or the driver does not take the reply in time, the request is carried out but gets no reply. The age counts until the port begins to send; an RS-485 delay before the first bit comes on top. This is *project-specific* and requirement SER-10.

- On Zephyr, the interrupt handler notes the time of each byte, so the age is exact.
- Linux does not tell when a byte came in. There the age counts from the last look at the line that found nothing, so it is never too short, but up to one look too long. The slave asks to be stepped at least every half of the time, 250 ms, also on a quiet line. So a request is in time if the program steps when asked and its data functions take less than about 200 ms. `omb_server_run()` steps by itself; an own event loop gets the time from the deadline. The price is four wake-ups each second.
- While a reply leaves, there is no look. The age of a request that waits when the slave looks again therefore counts from before the reply. A program that steps when asked finds an empty line first and loses nothing. But the longest reply takes about 580 ms at 4800 baud. There and below, a program that is busy as the reply ends can lose a request that is still in time; at 9600 baud, 290 of the 500 ms are used up. The rejected alternative counts from the end of the reply, because no master sends before that. A master that gave up early does, and a write would then be carried out long after its time.

**Echo.** Some RS-485 circuits return the sent bytes. The reply to code 6 equals its request, so a slave would write again and reply to itself for ever. With the setting `local_echo`, the state machine compares what comes in after sending with what it sent, byte by byte, and drops it when it is the same (SER-7).

- With `local_echo`, a slave drops what comes in between the request and the first byte of its reply (*project-specific*). If its reply starts late and the master repeats the request, these bytes can be equal to the echo, and the real echo would then be carried out as a request. The price: a request that comes in this time is lost, and the master must repeat it. If the reply is dropped because it is too late, the slave is out of step after such bytes: it takes nothing until a pause of `piece_gap`, because the rest of a frame can still come.
- Both take the echo already while the frame leaves, because a port may hold less than a whole frame, on Zephyr with a smaller buffer than the default. What comes behind the echo waits in the system until the frame has left.
- An echo that does not come after a broadcast is no error, because the broadcast was sent. A slave waits for its echo until a pause of `piece_gap`, and then receives again.
- At the first different byte, a master ends the request with `OMB_ERROR_LINE`, after the request has left, and stays quiet as after a damaged reply; a slave is out of step. This shows a collision or a broken line.
- If the setting is on but the line does not echo, a normal reply is taken for a wrong echo or, for codes 5 and 6, for the echo itself; then the time for the reply runs out. The master then reports an error for every request, so the wrong setting is found at the first try.
- On Zephyr, `local_echo` together with a GPIO for the receiver enable is an argument error: the receiver is off while the slave sends, so no echo can come.
- The setting is off by default: the library cannot tell an echo from a master that repeats the same write.

### Linux

| Topic | Choice | Label |
|---|---|---|
| Port | Raw mode, non-blocking, `poll()`. `VTIME` counts in steps of 0.1 s and is of no use here | *standard* |
| Other baud rates | The `termios2` interface of the kernel, in a source file of its own, because its header conflicts with `<termios.h>`. A rate that the driver misses by more than 2 percent is refused; this limit is *project-specific*. The baud rates with a name use `<termios.h>` | *documented but optional* |
| Settings that the driver does not take | The transport reads parity, stop bits and baud rate back, because `tcsetattr()` also succeeds when only a part was taken. Opening then fails with "not supported". Pseudo terminals of Linux have no parity, so tests on them use none | *standard* (POSIX) |
| Damaged characters | `INPCK` and `PARMRK`: the system replaces a damaged character by three bytes, 0xFF 0x00 and the character, and doubles a good 0xFF. The transport removes all three bytes and reports `damaged`, and makes one 0xFF of two, also when they are split between two reads. Without the marks, a damaged character reads as 0 and would pass if a 0 was sent | *standard* (POSIX) |
| Other programs | `TIOCEXCL` after opening: the system refuses the next program with `EBUSY`, except one with `CAP_SYS_ADMIN` (ioctl_tty(2)). `TIOCNXCL` before closing, because a pseudo terminal keeps the state for as long as its other end is open. But if `TIOCGEXCL` said after opening that another program had already reserved the port, closing leaves that reservation alone. A system without `TIOCGEXCL` cannot tell, and there closing always ends the state. The serial object remembers whose reservation it is in the unused member `revents` of its `poll()` entry (*project-specific workaround*), so the public header stays as it is. A driver without it works all the same. Rejected: `flock()`, which only programs notice that also use it | *documented but optional* |
| RS-485 | The kernel switches the direction (`TIOCSRS485`). The level of RTS and the delays that the caller does not set stay as the driver has them, for example from the devicetree. If the driver refuses the mode, or a level or delay that the caller set, opening fails with "not supported", and the port gets its earlier mode back. The names of `enum omb_serial_mode` say in which mode the UART is used, not which line it is: most RS-485 lines on a USB adapter need `OMB_SERIAL_NORMAL` (*project-specific*). The [guide](serial-line.md#the-serial-mode) helps to choose | *standard* |
| RTS by the library or by the caller's function (API-7) | For drivers without RS-485 support, see below. The delay of the system adds to the switching time, so the documentation recommends the kernel's way | *project-specific workaround* |

`tcdrain()` waits until everything is sent, so the library does not use it. It computes the end of sending from length and baud rate, and then asks the driver whether its buffers are empty (`TIOCOUTQ`). A driver that cannot tell counts as empty. `close` first discards what is not sent (`tcflush()`), because closing a terminal can otherwise wait for its output.

**RTS by the library.** No call waits for a delay (QUA-1). `send()` takes the whole frame and switches to sending; the caller keeps the bytes until `sent()` is true, as on Zephyr. `sent()` does the rest, each part at its time: it writes after the delay before, finds the end of the frame, and switches back after the delay after. An error goes to the next `receive()`.

- RTS is set with `TIOCMBIS` and `TIOCMBIC` (*documented but optional*). A driver without them is "not supported", as with RS-485. So is a driver whose own RS-485 mode is on, because Linux then does not pass RTS on to the port. The rejected alternative, to switch that mode off: it would stay off for other programs, and the driver's way is the better one.
- The frame has left when its calculated time is over, `TIOCOUTQ` is 0, and `TIOCSERGETLSR` reports an empty transmitter (*documented but optional*). `TIOCOUTQ` alone does not count what is in the transmitter. Not every driver has `TIOCSERGETLSR`; then only the first two count, and the delay after must cover the rest. Any other error of these two ends the frame, because it does not mean "empty".
- `HUPCL` makes RTS low when the port closes or the program ends. It is switched on if this releases the line, and off if RTS is low while sending, because the port would then hold the line (*standard* flag, *project-specific* use). A driver that does not switch it off is "not supported".
- **Known limit, a late release:** `poll()` counts in milliseconds, so the line is released up to about 2 ms after the last bit, plus the delay that the system adds. A device may answer after 3.5 characters, which is 1.75 ms above 19200 baud. The start of such a reply is lost. The rejected alternatives: a thread or a signal of the library breaks QUA-3, and a wait in the step breaks QUA-1.
- **Known limit, a program that does not step** holds the line until its next step. If it is killed while it sends, the line stays taken, unless RTS is high while sending and the system makes it low.
- The rejected alternative for the delay before: `send()` takes no byte until the delay is over. The slave could then drop its reply as too old after RTS was switched, and nobody would switch back.

### Zephyr

**Receiving** uses the interrupt-driven UART API (*documented but optional*; the asynchronous API can follow as an option). The interrupt handler stores each byte in a ring in the caller's `struct omb_serial`, notes the time, and restarts a kernel timer of 3.5 characters. It wakes the thread when the ring is half full. The size of the ring is a Kconfig option with 256 bytes by default, which holds the longest frame (*project-specific*). So a thread that is busy while one frame comes in only replies later. If more bytes follow at 115200 baud, it must come within 11 ms of the wake-up. The rejected alternatives: 112 bytes keep a line below 1 KiB, but then a busy thread loses long frames; and frames that the state machine reads directly in the ring need another `transport.h`.

- The handler asks `uart_err_check()` for parity, framing and overrun errors, before and after each single byte. The API does not say when to call it, and the drivers differ: some report only the errors of the last byte, others lose them when it is read (*project-specific*). A driver without this function leaves the errors to the checksum, and the header says so.
- Many drivers never clear what they report. So an error counts only when it was not there at the call before (*project-specific workaround*). A repeated error of the same kind can then go unnoticed, also with a driver that clears it, such as that of STM32 F1, F2 and F4. The checksum protects the frame. The rejected alternative counts every report; then one error would damage every later frame.
- Some drivers read the data register in `uart_err_check()`, and a byte that waits is lost. That of STM32 F1, F2 and F4 does so only on an error, when the frame is damaged anyway. Those of the Kinetis UART (`UART_MCUX`) and the Renesas RA SAU do so also without an error, and no order of the calls avoids this. `CONFIG_OMNIMODBUS_SERIAL_ERROR_CHECK` is therefore off by default when one of these two is in the program. Only the checksum then protects a frame, and one whose only fault is a parity bit is accepted (*project-specific workaround*). The rejected alternatives: to call the function only after the last byte still loses one that comes in between, and with the Kinetis UART it finds nothing, because reading a byte clears the flags.
- The call also clears the errors, and some drivers do that nowhere else: LPSCI (`UART_MCUX_LPSCI`), RV32M1 LPUART and Renesas RX SCI. After an overrun, these UARTs receive nothing more until the error is cleared (read in NXP's hal for the LPUART; for the RX not verified). So the option must stay on with them.
- `receive` gives the clean bytes first, and the damage with all later bytes. So noise behind a good reply does not spoil the reply (*project-specific*). A full ring counts as damage.
- Bytes that come while the port sends are kept, as on Linux (*project-specific*). Only with a pin for the receiver enable are they dropped, because the receiver is off.
- `silence` and `piece_gap` are rounded up to a kernel tick, and one tick is added, because a time read from the kernel can be a tick old (*standard*, kernel timing). A tick can be 10 ms on simulators and old drivers: replies then get slower, but no frame is cut. Real boards need at least 2000 ticks per second for 1.75 ms.
- A UART that interrupts only every 8 characters, for example, makes 3.5 characters of silence appear inside a frame. `piece_gap` must then be larger.

**Waking the thread.** The timer and the handler give a semaphore, on which `wait` waits. With `CONFIG_OMNIMODBUS_SERIAL_POLL`, they also submit a work item. It writes to a kernel event descriptor (`zvfs_eventfd`), which `zsock_poll()` accepts like a socket. So one call waits for sockets and serial lines together (API-4, QUA-3; *documented but optional*). The option is off by default, because it adds the work item, and Zephyr's event descriptors have to be on.

- The descriptor is non-blocking. `receive` clears it before it reads the ring, so a byte that arrives in between wakes the thread again.
- It is written from the system work queue, because it has a mutex, which an interrupt cannot take. The time of the last byte comes from the interrupt handler, so a slow work queue delays a reply but does not falsify the silence.
- The blocking calls use the semaphore also with the option, because `zsock_poll()` counts in whole milliseconds.

**Sending** has its own storage, the state machine's reply or request buffer. The interrupt handler reads from it directly, and nobody changes it until `sent()` is true. The timer is the one of the silence, because a line only sends or only receives.

```mermaid
sequenceDiagram
    participant T as Thread
    participant H as Interrupt handler
    participant K as Kernel timer
    participant L as UART and transceiver
    T->>L: receiver off, driver on
    T->>K: start, for the calculated end
    T->>L: enable the transmit interrupt
    loop until the UART has the whole frame
        L->>H: interrupt
        H->>L: fill the UART
    end
    H->>L: disable the transmit interrupt
    H->>K: start, for the end of the frame
    loop until the line is idle
        K->>K: start again, for one character
        K->>L: enable the transmit interrupt
        L->>H: interrupt
        H->>L: uart_irq_tx_complete()?
        opt not idle
            H->>L: disable the transmit interrupt
            H->>K: start again, for one character
        end
    end
    H->>L: disable the transmit interrupt
    H->>K: stop
    H->>L: driver off, receiver on
    H->>T: the frame is sent, wake up
```

- **A more urgent thread can run before the interrupt is on.** The timer then moves the calculated end on, so that the UART does not seem to fail, and the line stays taken for that time (*project-specific*). The rejected alternative, to lock the scheduler, would stop every thread of the core while a driver calls the handler in a loop (below).
- **The interrupt can come late.** So the handler calculates the end again at the first byte. If the frame did not fit at once, the end is at least the time of the last bytes and one more character ahead.
- **`uart_irq_tx_complete()` may only be called in the handler,** so the timer enables the interrupt to ask. If the driver does not offer this function, the timer releases the line two characters after the calculated end.
- **A broken UART cannot hold the line.** If the UART is not idle 10 characters after the calculated end, and at least 20 ms after it, the library releases the line in the same way and reports a system error (`EIO`). The 20 ms are for drivers that look at the UART only now and then, as in Zephyr's simulator.

This timed release is a *project-specific workaround*. The release depends neither on an interrupt "transmission complete", which not every UART has, nor on an interrupt that fires without a pause. It comes at most three kernel ticks late, or one character and two ticks if that is longer. The next frame may start only 3.5 characters after this one, or 1.75 ms above 19200 baud, so with the recommended 2000 ticks per second it is not cut. Without `uart_irq_tx_complete()`, up to three characters are added. A device that answers without delay can then be cut, by calculation, unless there are more ticks. The GPIOs must be usable in an interrupt; a pin on an I2C expander is not.

- The calculated end has one tick more than the time of the characters, because the time that the kernel gives is a whole tick and can be a tick old. Inside a late timer interrupt of the kernel it can be older. Then `uart_irq_tx_complete()` still prevents an early release; without it, only those two characters are in reserve. The kernel adds a tick to a relative time by itself, but not in an interrupt that comes inside its own timer interrupt (*standard*, `z_add_timeout()`), so the library does not rely on that.
- The release is only as good as `uart_irq_tx_complete()` of the driver. If that reports the end while the last character still leaves, the character is cut.

**Drivers that call the handler in a loop.** `uart_irq_tx_enable()` of the PL011 and Ambiq drivers calls the handler until it disables the interrupt. The step that sends would then wait until the UART has taken the last byte, against QUA-1. So when the handler is called a second time inside that call, it disables the interrupt after each part of the frame. The timer enables it again when half of the characters in the UART have left (*project-specific workaround*). How many fit is what the UART took first, when it was empty: interrupts can refill it before the second call, and the sum would be too large. There the handler fills the UART although `uart_irq_tx_ready()` says no, because these drivers say yes only when the FIFO is nearly empty.

- This needs a FIFO that lasts two kernel ticks. With a shorter one, the timer would come too late, and a gap would break the frame. The loop then goes on, and the step waits for the UART, an exception to QUA-1. The scheduler is not locked, so interrupts and more urgent threads run. The time limit for a broken UART also ends this wait. With `local_echo`, an echo longer than the ring is lost in part, because the thread cannot take it meanwhile; the default ring holds any echo. At 2000 ticks per second this concerns a FIFO of 16 characters above 176000 baud, and one that is switched off. More ticks avoid it; the header and the [Zephyr guide](zephyr.md#serial-line) say so.
- The rejected alternatives: to fill from the timer with every driver needs fast ticks also where the interrupt works; `uart_poll_out()` waits for each character.

**The settings of the line** go to `uart_configure()`. A driver without it keeps those of the devicetree. The transport then compares them with the settings of the caller, if the driver tells them, and refuses a difference. If the driver does not tell them, only RS-485 is refused (*project-specific*).

**The lock.** `uart_irq_tx_enable()` and `uart_irq_rx_enable()` are called without it (*project-specific workaround*). Some drivers call the handler inside them, and the lock would then be taken twice; others switch the power of the UART there. Calls that enable the transmit interrupt set a mark, and closing waits until it is gone, in case the timer does this on another core.

**Closing**, in this order: mark the object as closed under the spinlock; disable the receive and the transmit interrupt; stop the timer; release the driver; remove the handler; cancel the work item; close the event descriptor. The handler and the timer check the mark under the same lock. A handler that finds it disables the interrupts itself, because a level-triggered interrupt would otherwise come again without end. Cancelling can wait only for the library's own work item, which does not wait.

**RS-485 by the UART driver** is chosen with `UART_CFG_FLOW_CTRL_RS485` (*documented but optional*). The library calls only the kernel and the UART, GPIO, socket, network and resolver APIs of Zephyr, and nothing of a chip vendor (PLT-3).

## 7. Gateway

The gateway comes after 1.0 (SRV-5). It is a TCP server and an RTU master in one object, `struct omb_gateway`, with the calls open, step, run, deadline and close as for a server. Opening it takes both transports.

- Each TCP connection holds at most one request, in its own receive buffer, so the gateway needs no queue (*project-specific*). While it waits for the serial line, it sets `want` of the other connections to 0.
- It takes the connections in turn, which keeps one busy client from blocking the others.
- `omb_gateway_run()` waits for both sides with one poll call and works with the library's own transports; other transports use the step form.

The exceptions 0x0A and 0x0B for these cases are *standard* (application specification, 7; the exact cases are not verified). The other choices in the table are *project-specific*.

| Case | Reply to the TCP client |
|---|---|
| The unit is 0 or above the highest unit, or the serial port has failed | Exception 0x0A |
| No reply in time, or a damaged one | Exception 0x0B |
| The device answers with an exception | That exception |
| The client has gone before its request was sent | None; the request is dropped |

After exception 0x0B for a write, the device may still have carried it out. The gateway does not repeat it, and the documentation will say so. A unit of 0 is not forwarded, because nobody would answer and the client could not know whether the write arrived.

**The example [`gateway`](../examples/gateway/linux.c) is not this gateway.** It is a server whose data functions use a client. So it holds up all clients while one request waits, forwards only the codes that have a data function, and still forwards a request whose client has gone. These differences are *project-specific*. So is its choice of the exception, which answers 0x0B and not 0x0A when the port is lost:

```c
/* What the TCP client gets for the result of a request on the serial line. */
static enum omb_result answer(enum omb_result result)
{
	if (result <= UINT8_MAX) {
		return result; /* OMB_OK, or the exception of the device */
	}
	if (result == OMB_ERROR_ARGUMENT || result == OMB_ERROR_NOT_OPEN ||
	    result == OMB_ERROR_BUSY) {
		return OMB_GATEWAY_PATH_UNAVAILABLE; /* nothing was sent, as for unit 248 to 255 */
	}
	/* No reply or a bad one, so the device may have carried out a write all the same. */
	return OMB_GATEWAY_TARGET_FAILED;
}
```

## 8. Threads and memory

**Threads.** The library has no lock of its own for the application and no changeable global data (QUA-5). One object belongs to one thread at a time. To share a serial line between threads, the application puts its own lock around the blocking calls. Data functions run in the thread that calls `run` or `step`; `begin` and `end` are the place for the lock of the data. On Zephyr the interrupt handlers and the thread share the ring and the send state inside the transport, protected by a spinlock.

| Part, on a 32-bit CPU | Size | Source |
|---|---|---|
| TCP connection of a server: `struct omb_server_connection` | 0.6 KiB | *measured*, 32-bit Arm with GCC |
| Client on TCP: `struct omb_client` and `struct omb_tcp` | 0.8 KiB | *measured*, the same |
| Serial line on Linux, slave or master: `struct omb_server_connection` or `struct omb_client`, and `struct omb_serial` with 256 bytes for the name of the device | 1040 or 1072 bytes | *measured*, 32-bit Arm with Clang |
| Serial line on Zephyr, slave: `struct omb_server_connection` and `struct omb_serial` (456 bytes, or 480 with the event descriptor) | 1104 or 1128 bytes | *measured*, Cortex-M3 with GCC |
| Serial line on Zephyr, master: `struct omb_client` and `struct omb_serial` | 1136 or 1160 bytes | The client *measured* on Cortex-M3 with Clang, the rest as above |
| Stack of the library's own functions at its deepest: `omb_server_run()` on TCP with the ready-made tables | 1.0 KiB | *measured*, 32-bit Arm with GCC: the largest sum along the call graph |
| The same on a serial line of Zephyr, without the kernel and the drivers: slave, master, interrupt handler | 0.9, 0.6 and 0.1 KiB | *measured*, the same |
| Code: codec, client, server with tables, TCP, serial line on Zephyr | 5, 4, 4, 3 and 3 KiB | *measured*, the same |

All are inside QUA-6. The Zephyr build checks the memory limits at compile time. Nothing repeats the measurements of stack and code, so they can be out of date.

## 9. When something goes wrong

The promise: no input from outside makes a step wait or stops another connection, and an exception to a write means that the data is unchanged. These cases are outside the promise:

- On Zephyr, clients that use up the network buffers can make each step wait for a short time ([section 5](#5-tcp)).
- On Zephyr, with some UART drivers and too few kernel ticks, a step that sends on a serial line waits for the UART ([section 6](#zephyr)).
- With code 23, the application's read function can first allow a read and then refuse the same read after the write. The write then stays although the client gets an exception. The ready-made tables never do this.
- A data function that hands a write on to another device may not know whether it was carried out. It then answers 0x0B.

| Case | What happens |
|---|---|
| The peer accepts the connection and stays silent | The time for the reply ends the request; the connection stays |
| The peer closes in the middle of a reply | Result "connection closed"; the next request connects again only if that is on |
| A client sends one byte each second | Its connection is closed 5 s after the first byte |
| A client sends requests and never reads | The system takes replies until its buffers are full, often some megabytes. Then a reply cannot be sent, and the connection is closed after 5 s. On Linux, a client's full buffer can also stop its own requests first; then no reply is late, and the connection counts as idle. The others go on |
| The time ends in the middle of sending a request | The connection is closed; the next request needs a new one |
| A refused address connects again and again | Each one is closed after its address is read. One for each step, so the others go on |
| No descriptor is left for a new client | The server pauses accepting; its connections go on |
| The network is down at every reconnect | One try for each request, each with its time limit |
| The application stops for a while and then steps again | TCP: requests are answered late, which is harmless. Slave: old requests are dropped; after more than 5 s in the middle of a reply, the port is closed ([section 6](#sending)) |
| A damaged frame, then a good request, without a visible gap | Everything is dropped until a pause; the master times out and repeats |
| More bytes than the interrupt ring holds | The bytes are marked as damaged; the slave is out of step until a pause |
| A parity error in a character that was 0 | The frame is dropped, although its checksum fits; on Zephyr, not with every driver ([section 6](#zephyr)) |
| The UART stops in the middle of sending | The line is released; the request or the server ends with a system error |
| RTS or the caller's function fails | The port tries again to release the line, at once and when it closes. The request or the server ends with a system error. After a damaged echo or a complete reply, it is the next request |
| The program closes a serial line while it sends | The frame is cut, the line is released, and close does not wait |
| The device restarts | Nothing is stored, so nothing can be damaged |

## 10. Tests and examples

[Test OmniModbus](testing.md) says how to run the tests and what CI runs. These are the levels, and what limits each. Every change must keep PLT-1, PLT-3, PLT-4, PLT-6, QUA-1, QUA-2, QUA-4, QUA-5, QUA-7, SEC-1 and LIC-1 to LIC-3.

| Level | What | Limit or choice |
|---|---|---|
| Unit | Simulated transport and clock: short reads and writes, delays, closed connections, errors from every operation | Runs on the host |
| Serial line on Zephyr | A UART driver of the tests that has the time of a real line, reports errors and calls the handler in an interrupt; Zephyr's own emulated UART has no baud timing and calls the handler from a work queue. On the emulated Arm board also two UARTs with their real driver and interrupts, joined to a line | The joined UARTs need `CONFIG_QEMU_ICOUNT_SLEEP`; otherwise the time of the emulated board runs ahead of the connection between them. A real UART with its baud rate, parity and hardware buffer waits for the bench |
| Fuzzing | Message decoder, request and reply check, row of RTU frames, and whole connections with random times | libFuzzer gets only bug fixes today, so the targets keep to its plain entry function, which other fuzzers also accept |
| Interop | Against the libmodbus package and pymodbus, each in its own process | Our helper programs use only the public documentation of libmodbus and are not installed. The serial tests use pseudo terminals, which have no parity |
| Build checks | Heap calls and writable data, memory sizes, every combination of the parts, one image with Zephyr's own Modbus stack | [Section 11](#before-10) has the checks that are not automatic |
| Bench | RS-485 direction, silence, adapters | [Hardware](bench.md), before 1.0 |

**The layout of the examples** is *project-specific*. Each TCP example has all library calls in one file for each system, so that a reader sees the whole use at once; the price is that the two files repeat each other. The two for a serial line share the Modbus part between the systems, because their setup of the port is longer. The tests start each example and check its output, so an example cannot go stale.

**The serial examples on one PC:** the master drops bytes that come before its request can have left at the set baud rate ([section 6](#sending)). A pseudo terminal passes bytes on at once, so our slave answers earlier than that, and the examples (EXA-1) would fail with time-outs. `tests/pty_pair.c`, which joins the two pseudo terminals, therefore holds each frame for the time of a real line (*project-specific workaround*, in the tests only). Rejected:

- The slave waits for the line time of the request before it replies: every reply on a real line would come later, for the sake of a test.
- The transport recognises a pseudo terminal and is less strict: the examples would then not run the code that runs on a real line.
- The examples set `ignores_baud`: they would then not run the code that runs on a real line, either.
- `socat` as the pair: it has to be installed, and it has no such time either.

## 11. Open points

### Before 1.0

- **Bench runs** for SER-1, SER-6, API-7 and QUA-9. Pseudo terminals have neither a baud rate nor parity nor a direction signal. The runs need two USB RS-485 adapters for Linux, at least one with an FTDI chip, and one Zephyr board with a free UART and an RS-485 driver; the baud rates of SER-1 need two real adapters, or one adapter and one board. Each use of a board needs the owner's word. [Bench tests](bench.md) has the procedure; no test on that page has been run on hardware yet. Without these runs, 1.0 cannot be released; the 0.x releases do not need them.
- **Long fuzzing** (QUA-8), one hour for each target.
- **Checks that the requirements ask for and this repository does not automate:** the big-endian run (API-10), the build without an operating system (PLT-4), the include check (PLT-3), the stack report (QUA-6), the licence check (LIC-1) and the link of one program with libmodbus (PLT-6).
- **1.0.0 itself,** only on the owner's word.

### After 1.0

- The [gateway](#7-gateway) (SRV-5).
- Codes 43/14, 8, 7, 11 and 12 (FC-2 to FC-4), with the calls `omb_read_device_id()`, `omb_diagnostics()`, `omb_read_exception_status()`, `omb_read_event_counter()` and `omb_read_event_log()`. In `struct omb_request`, code 8 uses `address` for the sub-function, and `raw` when it carries free data. Code 43/14 uses `address` for the kind of access (1 to 4) and `quantity` for the first object. Both put the reply PDU into `reply`.
- Each with its own page: ASCII (SER-9), several open requests (TCP-5), codes 20, 21 and 24 (FC-5), TLS (SEC-7). TLS fits behind `transport.h`; Zephyr has TLS sockets. Whether they give access to the role in the client's certificate, which Modbus Security needs, is not verified.

### Not verified

- That every system chooses a free port for port 0: POSIX `bind` says nothing about it. The tests rely on it on Linux, macOS and Zephyr.
- Linux serial drivers: whether closing a terminal waits for its output with every driver; that `termios2` and the query for an empty transmit buffer work with every driver; how far a baud rate may be off before characters are read wrongly (the limit of 2 percent is ours).
- RS-485 and RTS with a real driver, which the tests only imitate, also how late the line is released, whether RTS is raised for a moment when a port opens, and which USB adapters report an empty transmitter.
- Zephyr UART drivers: that those of the boards in question support the interrupt-driven API; their behaviour on their hardware, which was only read in the source; whether a hardware buffer needs a larger `piece_gap`, which only a board shows; the Ambiq driver with `CONFIG_PM`, where `uart_irq_tx_disable()` between two refills allows the system to suspend while characters still leave.
- The examples on a real board. CI builds the four for the MIMXRT1060-EVKB, the serial ones with the overlay of the FRDM-K64F. For the FRDM-K64F itself, they were never built.

## 12. Sources

Besides the [sources of the requirements](requirements.md#9-sources), read on 2026-12-25:

- TCP guide V1.0b, 4.2 to 4.4; serial specification V1.02, 2.4 and 2.5
- POSIX: [terminal interface](https://pubs.opengroup.org/onlinepubs/9799919799/basedefs/V1_chap11.html), [tcdrain](https://pubs.opengroup.org/onlinepubs/9799919799/functions/tcdrain.html)
- Zephyr: [uart.h](https://github.com/zephyrproject-rtos/zephyr/blob/v4.5.0/include/zephyr/drivers/uart.h), [socket.h](https://github.com/zephyrproject-rtos/zephyr/blob/v4.5.0/include/zephyr/net/socket.h) and [socket options](https://github.com/zephyrproject-rtos/zephyr/blob/v4.5.0/subsys/net/lib/sockets/Kconfig) of 4.5.0, [poll options](https://github.com/zephyrproject-rtos/zephyr/blob/main/lib/os/zvfs/Kconfig) of the main branch, [clocks](https://docs.zephyrproject.org/latest/kernel/services/timing/clocks.html), [emulated UART](https://github.com/zephyrproject-rtos/zephyr/blob/v4.5.0/drivers/serial/Kconfig.emul)
- POSIX, serial port, read on 2026-12-26: [tcsetattr](https://pubs.opengroup.org/onlinepubs/9799919799/functions/tcsetattr.html)
- Linux, read on 2026-12-26: [RS-485](https://docs.kernel.org/driver-api/serial/serial-rs485.html), [termios2](https://man7.org/linux/man-pages/man2/TCSETS2.2const.html), [TIOCOUTQ and TIOCSERGETLSR](https://man7.org/linux/man-pages/man2/TIOCOUTQ.2const.html), [TIOCMBIS and TIOCMBIC](https://man7.org/linux/man-pages/man2/TIOCMSET.2const.html), [HUPCL](https://man7.org/linux/man-pages/man3/termios.3.html), RTS when a port [opens and closes](https://docs.kernel.org/driver-api/tty/tty_port.html), [what "transmitter empty" means for a driver](https://docs.kernel.org/driver-api/serial/driver.html)
- Waiting and connections, read on 2026-12-27: Linux [poll](https://man7.org/linux/man-pages/man2/poll.2.html), [signals](https://man7.org/linux/man-pages/man7/signal.7.html), [functions that a signal handler may call](https://man7.org/linux/man-pages/man7/signal-safety.7.html), [self-pipe](https://man7.org/linux/man-pages/man2/select.2.html); [curl_multi_timeout](https://curl.se/libcurl/c/curl_multi_timeout.html); [Eclipse Paho C client](https://eclipse.dev/paho/files/mqttdoc/MQTTClient/html/_m_q_t_t_client_8h.html). The public references of [libmodbus](https://libmodbus.org/reference/) and of [Zephyr's Modbus](https://docs.zephyrproject.org/latest/doxygen/html/group__modbus.html) list no call for any of these four; Zephyr has `modbus_disable()` for a whole interface
- [libFuzzer](https://llvm.org/docs/LibFuzzer.html)
- Linux, exclusive use of a port, read on 2026-12-27: [ioctl_tty(2)](https://man7.org/linux/man-pages/man2/ioctl_tty.2.html), which refers to [TIOCEXCL(2const)](https://man7.org/linux/man-pages/man2/TIOCEXCL.2const.html) for the mode, and [the source of the terminal layer](https://github.com/torvalds/linux/blob/v6.12/drivers/tty/tty_io.c) (only `TIOCNXCL` ends the mode while the port stays open)
- Zephyr 4.5.0, network, read on 2026-12-26: [TCP](https://github.com/zephyrproject-rtos/zephyr/blob/v4.5.0/subsys/net/ip/tcp.c) (`tcp_out_ext()`, `tcp_pkt_append()`, `net_tcp_queue()`, `net_tcp_put()`, `tcp_update_recv_wnd()`, and no half-close), [its option for the wait](https://github.com/zephyrproject-rtos/zephyr/blob/v4.5.0/subsys/net/ip/Kconfig.tcp), [sockets](https://github.com/zephyrproject-rtos/zephyr/blob/v4.5.0/subsys/net/lib/sockets/sockets_inet.c), [network limits](https://github.com/zephyrproject-rtos/zephyr/blob/v4.5.0/subsys/net/ip/Kconfig), [poll](https://github.com/zephyrproject-rtos/zephyr/blob/v4.5.0/lib/os/zvfs/zvfs_poll.c), [resolver](https://github.com/zephyrproject-rtos/zephyr/blob/v4.5.0/subsys/net/lib/dns/resolve.c) (every callback of a query runs under the lock of the resolver, and the last one comes before the query is released: `dispatcher_cb()`, `query_timeout()`, `dns_resolve_cancel_with_orig_hash()`, `dns_resolve_close_locked()`), [new names in 4.4](https://github.com/zephyrproject-rtos/zephyr/blob/v4.5.0/doc/releases/migration-guide-4.4.rst)
- Zephyr, waiting: [event descriptor](https://github.com/zephyrproject-rtos/zephyr/blob/v4.5.0/include/zephyr/zvfs/eventfd.h), [work queues](https://docs.zephyrproject.org/4.5.0/kernel/services/threads/workqueue.html), [timers](https://docs.zephyrproject.org/4.5.0/kernel/services/timing/timers.html), driver for the [serial ports of the computer](https://github.com/zephyrproject-rtos/zephyr/blob/v4.5.0/drivers/serial/uart_native_tty.c)
- Zephyr 4.5.0, UART drivers, read on 2026-12-26: [PL011](https://github.com/zephyrproject-rtos/zephyr/blob/v4.5.0/drivers/serial/uart_pl011.c) (calls the handler in a loop inside `uart_irq_tx_enable()`, and reports only the errors of the last byte), [Ambiq](https://github.com/zephyrproject-rtos/zephyr/blob/v4.5.0/drivers/serial/uart_ambiq.c) (the same loop, and never clears the errors), [STM32](https://github.com/zephyrproject-rtos/zephyr/blob/v4.5.0/drivers/serial/uart_stm32.c) (on F1, F2 and F4, clearing the errors reads the data register), [NS16550](https://github.com/zephyrproject-rtos/zephyr/blob/v4.5.0/drivers/serial/uart_ns16550.c) (a look at the state clears the errors), [Kinetis UART](https://github.com/zephyrproject-rtos/zephyr/blob/v4.5.0/drivers/serial/uart_mcux.c) with `UART_ClearStatusFlags()` of NXP's [hal](https://github.com/zephyrproject-rtos/hal_nxp) (it also empties the FIFO), and [Renesas RA SAU](https://github.com/zephyrproject-rtos/zephyr/blob/v4.5.0/drivers/serial/uart_renesas_ra_sau.c) (both read the data register in `uart_err_check()`), [APBUART](https://github.com/zephyrproject-rtos/zephyr/blob/v4.5.0/drivers/serial/uart_apbuart.c), [EM32](https://github.com/zephyrproject-rtos/zephyr/blob/v4.5.0/drivers/serial/uart_em32.c) and [SAM](https://github.com/zephyrproject-rtos/zephyr/blob/v4.5.0/drivers/serial/usart_sam.c) (never clear the errors), [LPSCI](https://github.com/zephyrproject-rtos/zephyr/blob/v4.5.0/drivers/serial/uart_mcux_lpsci.c), [RV32M1 LPUART](https://github.com/zephyrproject-rtos/zephyr/blob/v4.5.0/drivers/serial/uart_rv32m1_lpuart.c) and [Renesas RX SCI](https://github.com/zephyrproject-rtos/zephyr/blob/v4.5.0/drivers/serial/uart_renesas_rx_sci.c) (clear the errors only in `uart_err_check()`)
- Zephyr 4.5.0, kernel, read on 2026-12-26: [timeouts](https://github.com/zephyrproject-rtos/zephyr/blob/v4.5.0/kernel/timeout.c) (`z_add_timeout()`)
- POSIX: [accept](https://pubs.opengroup.org/onlinepubs/9799919799/functions/accept.html), [bind](https://pubs.opengroup.org/onlinepubs/9799919799/functions/bind.html), [connect](https://pubs.opengroup.org/onlinepubs/9799919799/functions/connect.html), [poll](https://pubs.opengroup.org/onlinepubs/9799919799/functions/poll.html), [send](https://pubs.opengroup.org/onlinepubs/9799919799/functions/send.html)
