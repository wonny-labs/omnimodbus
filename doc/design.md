# Design of OmniModbus

For the engineer who reviews or builds the library. It says how the library meets its [requirements](requirements.md), whose IDs are used here, and in which steps it is built.

Status: **approved** by the owner on 2026-12-25. Owner of this page: the maintainers. The last step needs hardware.

**The decision:** the Modbus logic is a set of state machines that do no input or output and get the time from outside. One small transport interface connects them to Linux, Zephyr or the user's own code. Every operation exists as a *step* that never waits. The easy blocking calls are a loop around that step, so there is only one implementation of the protocol.

Labels: *standard*, *documented but optional* or *project-specific workaround*. *Project-specific* alone means our own choice where the standard leaves the point open; it works around nothing. Numbers are marked *measured* or *estimated*.

## 1. Layers

```
 application
   |            client.h   server.h   gateway.h (later)  easy calls and steps
   |                 |          |
   |            connection state machines (private)      time limits, order, silence; no I/O
   |                 |          |
   |      pdu.h  tcp_frame.h  rtu_frame.h                messages and frames
   |                 |
   +--------->  transport.h                              receive, send, wait, time
                     |
        +------------+---------------+----------------+
      tcp.h     serial_linux.h   serial_zephyr.h   user's own
```

| Part | Owns | Does not know |
|---|---|---|
| Messages and frames | Nothing; the caller's buffers | Time, connections |
| State machine, one for each connection | Received bytes, reply, time limits, open request | Sockets, ports, threads |
| Client, server, gateway | The state machines and the caller's settings | How bytes travel |
| Transport | Socket or port, the clock, waiting, RS-485 direction | Modbus messages |

Reasons:

- **Protocol without I/O** is *documented but optional* ([sans-I/O](https://sans-io.readthedocs.io/how-to-sans-io.html)). Tests feed bytes and a clock and need no network, no threads and no real time.
- **The state machines stay private.** A user who has another transport implements `transport.h` and keeps the easy calls (PLT-5). Two public ways to do the same would double what we must keep stable.
- **One socket source serves Linux and Zephyr** (*documented but optional*), because Zephyr offers a subset of the BSD socket calls with the prefix `zsock_`. A private header maps the names, so the application does not need `CONFIG_POSIX_API`.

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

Offer both forms from one core (*project-specific*):

| Form | Call | Use |
|---|---|---|
| Blocking | `omb_read_holding_registers()` and the like; `omb_server_run(server, wait_ms)` | A program or thread that does only this |
| Step | `omb_client_start()`, `omb_client_step()`, `omb_server_step()` | An event loop, or several instances in one thread |

A blocking call is: start, then step and wait in turn until the result is there. **Recommendation for users:** the blocking form, with one thread for each serial line and one for each TCP server.

- `step` never waits, with two exceptions on Zephyr: TCP (section 5, "Zephyr's own network") and a serial line with some UART drivers (section 6, "Drivers that call the handler in a loop"). It takes what has arrived, sends what fits, checks the time limits and returns.
- A step does a limited amount of work, so that no peer can hold it: at most one new client, and one request for each connection; for a client, at most 16 messages, so it finds the reply behind at most 15 others. The next step starts with the next connection. What is left makes the next wait return at once.
- The time is a 64-bit count of microseconds from a clock that never goes back. It does not wrap, so no comparison needs care.
- Apart from these, only the lookup of a host name waits. It happens once, in `omb_tcp_client_init()`. A reconnect uses the addresses that it found; otherwise a step could wait.

**Stopping a server.** There is no call for it (*project-specific*). `omb_server_run()` returns after `wait_ms`, so a flag of the program ends its loop. On Linux, a signal handler also ends the wait, because `poll()` is never restarted after one, also with `SA_RESTART` (*standard* on Linux, signal(7); POSIX leaves this open for `poll()`). Only the moment between the look at the flag and the wait stays open, and `wait_ms` limits it. Who must stop at once has an own event loop and adds a descriptor: the self-pipe of select(2) (*documented but optional*) on Linux, `zvfs_eventfd()` on Zephyr. Rejected:

| A call that wakes the server from outside | Why not |
|---|---|
| A descriptor in each server | Two more file descriptors with a pipe or one with `eventfd()`, and one more entry of `poll()`. On Zephyr it needs `CONFIG_ZVFS_EVENTFD`, a larger `ZVFS_EVENTFD_MAX` and `ZVFS_POLL_MAX`, also for programs that never stop. A serial line on Zephyr waits on a semaphore instead, so there would be two mechanisms |
| A new function `wake()` in `struct omb_transport_ops` | Every transport, also a user's own, has to supply it, and it would be the only function that another thread may call. This opens the rule "one object, one thread" (QUA-5) |
| Short waits inside `omb_server_run()` that look at a flag of the server | The thread wakes up without need, which the caller did not ask for. The same as a short `wait_ms`, which the caller can choose already |

**Names and the heap (QUA-4).** A numeric address is read with `inet_pton()` (*standard*), which needs neither the heap nor a lookup. For a name, Linux uses `getaddrinfo()`, which the requirement allows; the system sets its time limit. On Zephyr, `getaddrinfo()` takes its result from `calloc()`, so the library uses the resolver call below it, `dns_get_addr_info()` (*documented but optional*). It sends each question only once, so the library asks a second time if no answer comes; all questions together take about 5 s at most (*project-specific*). The resolver itself uses no heap: the tests run in an image that has none. With offloaded sockets that call does not exist, and only numeric addresses work.

## 4. Public API

**Names (*project-specific*).** A call that only prepares an object ends with `_init`; opening is always `omb_client_open()` or `omb_server_open()`. What works on a PDU without a connection begins with `omb_pdu_`, on both sides. A setting for a delay says between what: `byte_gap_ms` is the longest pause that the other side may make, and `piece_gap_ms` a delay that the adapter adds.

Sketches leave out the include guards and the `extern "C"` block that every header has. Until 1.0, every header may change with a release, and the release notes list it. Only the numbers of `enum omb_result` stay, because applications may store them.

### Transport

```c
struct omb_peer_address {
	uint8_t family;      /* 4 or 6 */
	uint8_t bytes[16];   /* network byte order; 4 are used for IPv4 */
	uint16_t port;
	uint32_t scope;      /* interface of an IPv6 link-local address, else 0 */
};

struct omb_received {
	size_t count;           /* may be 0 */
	/* When the last of these bytes came in. If more bytes wait because size was too small, the
	 * transport may give the time of the newest byte that it holds. */
	uint64_t last_byte_us;
	bool damaged;           /* serial: parity, framing or overrun error in these bytes */
};

struct omb_transport_ops {
	uint64_t (*now_us)(void *context);
	/* Starts or continues to open; OMB_PENDING while it goes on. */
	enum omb_result (*open)(void *context);

	/* TCP server. accept() takes one new client from the system and tells its address. Then
	 * exactly one of the other two follows. OMB_PENDING: there is none. OMB_ERROR_BUSY: no
	 * descriptor or memory now. */
	enum omb_result (*accept)(void *context, struct omb_peer_address *peer);
	void (*assign)(void *context, size_t channel);
	void (*reject)(void *context);

	/* OMB_ERROR_CLOSED: the peer closed. OMB_ERROR_SYSTEM: the port or socket is gone.
	 * Damaged bytes are neither. */
	enum omb_result (*receive)(void *context, size_t channel, uint8_t *data, size_t size,
				   struct omb_received *received);
	/* Takes *count bytes. The caller keeps them unchanged until sent() is true. */
	enum omb_result (*send)(void *context, size_t channel, const uint8_t *data, size_t length,
				size_t *count);
	/* TCP: always true. Serial line: the last stop bit has left and the line is released. A
	 * transport may do its own work here, at step_us. */
	bool (*sent)(void *context, size_t channel);

	/* What wait() waits for on this channel: OMB_WANT_RECEIVE, OMB_WANT_SEND, both or 0. While
	 * open() is pending, any value but 0 means what the transport needs to open. */
	void (*want)(void *context, size_t channel, unsigned int events);
	void (*wait)(void *context, uint64_t until_us);
	/* Bytes that are not sent yet are lost. */
	void (*close)(void *context, size_t channel);
};

struct omb_transport {
	const struct omb_transport_ops *ops;
	void *context;
	enum omb_framing framing;   /* OMB_FRAMING_TCP or OMB_FRAMING_RTU */
	size_t channel_count;       /* TCP server: how many clients at the same time */
	bool knows_arrival;         /* last_byte_us is exact, not the time of the call */
	uint32_t character_us;      /* RTU: one character; says when to ask sent() first */
	uint32_t silence_us;        /* RTU: 3.5 characters */
	uint32_t piece_gap_us;      /* RTU: the longest delay inside a frame, see section 6 */
	bool local_echo;            /* RTU: the line returns the sent bytes, see section 6 */
	bool in_use;                /* a client or server has it open and has not closed it yet */
	int system_error;           /* errno value behind the last OMB_ERROR_SYSTEM */
	uint64_t step_us;           /* when the transport itself needs a step; 0: never */
};
```

A *channel* is one connection. A client and a serial line use channel 0. A TCP server uses the channels from 0 to `channel_count - 1`, and `OMB_LISTENER` for `want` and `close` of the listening socket. A server without interest in a connection, for example while a gateway waits for the serial line, sets `want` to 0. Otherwise bytes that nobody takes would end every wait at once. A client without a request does the same, also while its connection is still opening: nobody would act on the end of that wait, so the program's loop would spin.

A transport serves one client or server from its `open` to its `close`; another one gets `OMB_ERROR_ALREADY_OPEN` (*project-specific*). `in_use` says so, because the transport's own `open` cannot: while it connects, a further call goes on with the attempt, and after a lost connection it starts again. The member has no pointer to the client or server, because only the one that has the transport open ever closes it.

A transport that has work at a time of its own, such as switching the direction of a line, sets `step_us`. The deadline of the client or server is then not later, so an own event loop needs nothing new (*project-specific*). After the calculated end of sending, the state machine still asks `sent()` every millisecond, also during a delay. The rejected alternative, to rely on these questions alone: the first one comes only after that calculated end, which is too late to begin the frame.

The library's transports live in the caller's memory:

```c
/* tcp.h, Linux and Zephyr */
enum omb_result omb_tcp_client_init(struct omb_tcp *tcp, const char *host, uint16_t port);
enum omb_result omb_tcp_server_init(struct omb_tcp *tcp, const char *address, uint16_t port,
				    omb_pollfd *entries, size_t entry_count);
uint16_t omb_tcp_port(const struct omb_tcp *tcp); /* on which a server listens now */

/* serial_linux.h; settings: baud, parity, stop bits, the serial mode (normal, RS-485 of the driver,
 * or RTS or a function of the caller, by the library), the level and the delays of RTS, silence_us,
 * piece_gap_ms, local_echo, ignores_baud */
enum omb_result omb_serial_linux_init(struct omb_serial *serial, const char *device,
				      const struct omb_serial_settings *settings);

/* serial_zephyr.h; settings: the same without RTS, the function and ignores_baud, and the GPIOs for
 * driver and receiver enable. The poll call takes a struct zsock_pollfd. */
enum omb_result omb_serial_zephyr_init(struct omb_serial *serial, const struct device *uart,
				       const struct omb_serial_settings *settings);

/* Entries for the caller's own poll(). omb_pollfd is struct pollfd or struct zsock_pollfd. */
size_t omb_tcp_poll_entries(const struct omb_tcp *tcp, omb_pollfd *entries, size_t size);
size_t omb_serial_poll_entries(const struct omb_serial *serial, struct pollfd *entries, size_t size);

/* transport.h: a deadline as the time-out of poll(). */
int omb_poll_timeout(const struct omb_transport *transport, uint64_t until_us);
```

`serial_linux.h` names `struct pollfd` itself, because C99 does not allow the type name `omb_pollfd` in two headers.

`struct omb_tcp` and `struct omb_serial` start with a `struct omb_transport`. `omb_serial_linux_init()` copies the name of the device, up to 255 bytes, because a name that the program built in a local array would be gone when the port opens again (*project-specific*). `omb_tcp_server_init()` needs memory for one entry of `poll()` for each connection, and one more for listening. It takes its address only in numbers, because a name could mean another interface than the caller thinks (SEC-5, *project-specific*). With port 0 the system chooses the port (common practice, but *not verified*: the POSIX pages in section 12 do not define it), and `omb_tcp_port()` tells it; the tests need this (*project-specific*).

### Client (TCP client, RTU master)

```c
struct omb_tcp tcp;
struct omb_client client = {0}; /* so that close is allowed at any time */
uint16_t values[2];

result = omb_tcp_client_init(&tcp, "192.0.2.10", OMB_TCP_PORT);
/* RTU: result = omb_serial_linux_init(&serial, "/dev/ttyUSB0", &settings); */
if (result == OMB_OK) {
	result = omb_client_open(&client, &tcp.transport, NULL); /* NULL: default settings */
}
if (result == OMB_OK) {
	result = omb_read_holding_registers(&client, OMB_UNIT_TCP, 100, 2, values);
}
if (result != OMB_OK) {
	fprintf(stderr, "%s\n", omb_result_text(result));
}
omb_client_close(&client);
```

The blocking calls take `enum omb_result (struct omb_client *, uint8_t unit, ...)`. `omb_client_open()` only starts to connect and never waits. It returns the error of a port or connection that fails at once, and then the client is closed, because no later call could succeed. With "connect again" on, one can, so it returns `OMB_OK` there (*project-specific*). The first request waits for the connection and reports a later failure. The time to connect starts with this request, because nobody waited before.

| Codes | Blocking calls, each with client, unit, address, quantity and data |
|---|---|
| 1 to 4 | `omb_read_coils`, `omb_read_discrete_inputs`, `omb_read_holding_registers`, `omb_read_input_registers` |
| 5, 6, 15, 16 | `omb_write_coil`, `omb_write_register`, `omb_write_coils`, `omb_write_registers` |
| 17, 22, 23 | `omb_report_server_id`, `omb_mask_write_register`, `omb_write_read_registers` |
| 43/14, 8, 7, 11, 12 (after 1.0) | `omb_read_device_id`, `omb_diagnostics`, `omb_read_exception_status`, `omb_read_event_counter`, `omb_read_event_log` |
| Any other | `omb_raw_request`: a request PDU in, the reply PDU out. |

The step form uses one request structure, which the blocking calls also fill:

```c
struct omb_request {
	uint8_t unit;
	uint8_t function;
	uint16_t address;
	uint16_t quantity;
	uint16_t write_address;             /* code 23 */
	uint16_t write_quantity;            /* code 23 */
	uint16_t and_mask;                  /* code 22 */
	uint16_t or_mask;                   /* code 22 */
	const uint16_t *write_registers;    /* codes 6, 16, 23 */
	const uint8_t *write_bits;          /* codes 5, 15 */
	uint16_t *registers;                /* result of codes 3, 4, 23 */
	uint8_t *bits;                      /* result of codes 1, 2 */
	const uint8_t *raw;                 /* a whole request PDU; of the fields above, only unit is used */
	size_t raw_length;
	uint8_t *reply;                     /* result of a raw request and of all other codes; OMB_PDU_MAX bytes */
	size_t reply_size;
	size_t *reply_length;
};

enum omb_result omb_client_start(struct omb_client *client, const struct omb_request *request);
enum omb_result omb_client_step(struct omb_client *client);   /* OMB_PENDING, or the result */
uint64_t omb_client_deadline(const struct omb_client *client); /* when to step at the latest */
```

After 1.0, code 8 uses `address` for the sub-function, and `raw` when it carries free data. Code 43/14 uses `address` for the kind of access (1 to 4) and `quantity` for the first object. Both put the reply PDU into `reply`. Code 17 puts only its data there. A `reply` with less than `OMB_PDU_MAX` bytes is an argument error, because a reply that does not fit would show only after the request was carried out (*project-specific*).

The arrays in the request belong to the client until the result is there. A second `start` before that returns `OMB_ERROR_BUSY`.

For an own event loop, `omb_tcp_poll_entries()` and `omb_serial_poll_entries()` say what to wait for. They leave out a connection without a wanted event, because `poll()` reports its end all the same (*standard*, POSIX). `omb_client_deadline()` or `omb_server_deadline()` says until when. This is the same on Linux and Zephyr (API-4).

`omb_poll_timeout()` turns that time into the time-out of `poll()`: -1 for no limit (*standard*, POSIX), and a part of a millisecond counts as a whole one, or the loop would spin. The library's own waits use it, too. It takes a time and not a client or server, so a program can first choose the earliest of several (*project-specific*). Rejected: one function each for client and server, as `curl_multi_timeout()` does for libcurl (*documented but optional*). With several of them, the program would still have to compare time-outs, and -1 is the smallest number but the longest time.

`omb_client_is_connected()` tells what the client knows and asks no system call (*project-specific*; a query of this kind is *documented but optional*, for example `MQTTClient_isConnected()` of Eclipse Paho). Rejected: a look at the socket. It would still not find a peer that has gone without a word, and a program that relies on it would skip the check of the result.

In the settings, 0 means the default.

| Setting | Default | Reason |
|---|---|---|
| Time to connect | 5 s | The TCP guide (4.2.2) warns of 75 s when this is left to the system |
| Time for a reply, from the end of the request to the first byte. A TCP server has the same time to take the request | 1 s | Serial specification 2.4.1: from 1 s at 9600 baud |
| Gap inside a TCP reply | off | API-3. On a serial line the transport's `piece_gap` is this limit |
| Whole TCP reply, first to last byte | 5 s | Ends a reply that trickles in |
| Wait after a broadcast | 100 ms | The same section: 100 to 200 ms |
| Retries | 0 | API-6 |
| Connect again | off | API-5 |
| Highest unit on a serial line | 247 | API-9: 255 switches the reserved units on |

### Server (TCP server, RTU slave)

```c
static uint16_t holding[100];
static struct omb_tables tables = {.holding_registers = {holding, 0, 100}};
static struct omb_server_connection connections[4];
static omb_pollfd entries[5];

struct omb_tcp tcp;
struct omb_server server = {0};
const struct omb_server_settings settings = {
	.callbacks = &omb_table_callbacks,
	.context = &tables,
	.connections = connections,
	.connection_count = 4,
};

result = omb_tcp_server_init(&tcp, "0.0.0.0", OMB_TCP_PORT, entries, 5);
if (result == OMB_OK) {
	result = omb_server_open(&server, &tcp.transport, &settings);
}
while (result == OMB_OK) {
	result = omb_server_run(&server, 1000);
}
omb_server_close(&server);
```

A slave uses one connection, `omb_serial_linux_init()` or `omb_serial_zephyr_init()`, and sets `.unit`, which has no default. `.unit_max` allows a reserved unit, as for the client. `.request_age_ms` changes the limit of SER-10 (section 6). Both have no effect on TCP. A failure of one client never ends `omb_server_run()`; only a failure of the listening socket or of the serial port does.

**Data functions.** The callbacks need the application's context and the unit (SRV-1), so their first argument is a structure. It can grow later without a change of every function (*project-specific*):

```c
struct omb_access {
	void *context;
	uint8_t unit;
	const struct omb_peer_address *peer;   /* NULL on a serial line */
};

enum omb_result (*read_registers)(const struct omb_access *access,
				  enum omb_table table, uint16_t address,
				  uint16_t quantity, uint16_t *registers);

size_t omb_pdu_answer(const struct omb_server_callbacks *callbacks,
		      const struct omb_access *access, const uint8_t *request,
		      size_t request_length, uint8_t *reply, size_t reply_size);
```

They return `OMB_OK` or an exception code; any other result gives exception 4. The type is the enum and not a byte, because a byte would cut 0x100, an error of the library, to 0, and a failed access would pass for a good one (*project-specific*).

One optional function of the callbacks is `other_function` for any other code (FC-7). It gets the request PDU and returns the length of the reply PDU, or 0 for exception 1. The server settings have `begin(context)` and `end(context)` around each request for a lock (SRV-4), and `accept(context, peer)`, which returns false to refuse a new client (SEC-4). The header has the rules, above all: a write function that refuses has stored nothing.

**Who is connected (API-11).** `closed(context, peer, reason)` in the settings is called once for each client that had a place and lost its connection, also in `omb_server_close()`, so a program can release what it holds for a client in one place. The reason is an `enum omb_result`. `omb_server_peer(server, channel)` gives the address of the client on a channel, or `NULL`. A notice of a lost connection is *documented but optional*, for example `MQTTClient_connectionLost()` of Eclipse Paho; the form is *project-specific*:

- **The notice comes after the connection is closed.** When a new client takes the place of an idle one, the notice for the old one comes after `accept` for the new one.
- **No notice of a new client.** `accept` comes too early for it, because the client can still be refused for lack of a place. `omb_server_peer()` shows who is there. The rejected alternative, a second function in the settings, would say the same twice.
- **TCP only.** A serial line has no connection that a client could lose. When the port fails, `omb_server_step()` returns the error.

The ready-made tables check the whole range before they write (SRV-3). Coils are packed eight to a byte, as in the message, and `omb_get_bit()` and `omb_set_bit()` read and write one.

| Setting | Default | Reason |
|---|---|---|
| Gap inside a TCP message | off | API-3 |
| Time for one TCP message, first to last byte | 5 s | SEC-2. A limit for the gap alone would let a client send one byte at a time for minutes |
| Time to take a reply | 5 s | SEC-2. It ends a connection only when the system's buffers are full, see section 9 |
| Close a connection without requests | off | A quiet client is no fault. When another client needs the place, SEC-3 frees it after the idle time in the next row |
| Idle time before a new client may take the place | 60 s | SEC-3 |

### Trace

Client and server settings take a function for API-8:

```c
struct omb_trace_event {
	uint64_t time_us;
	size_t channel;
	bool sent;                 /* else received */
	enum omb_result result;    /* OMB_OK, or why received bytes were dropped; OMB_ERROR_TIMEOUT for
	                            * a whole TCP frame that belongs to no open request, and for bytes
	                            * that a serial line held before a request */
	const uint8_t *data;       /* the whole frame, valid only during the call */
	size_t length;
};

void (*trace)(void *context, const struct omb_trace_event *event);
```

It runs in the thread that calls `step`, once for each frame: when the transport has taken the last byte of a sent frame, and when a received frame is complete or dropped. It must not call the same client or server. Without it, nothing is written anywhere.

### Results

One type for all calls, `enum omb_result`. 0 is success, 1 to 0xFF is the exception from the other side, and the library's own errors start at 0x100. Client and server hand on every exception code but 0, because devices also use codes that the specification does not define; its section 7 lists the codes and does not forbid others (*project-specific*). A callback can so pass on the exception of a device unchanged. Rejected: exception 4 in place of an unknown code, because the cause is lost.

| Value | Name | Meaning |
|---|---|---|
| 5, 6, 8, 0x0A, 0x0B | `OMB_ACKNOWLEDGE`, `OMB_SERVER_DEVICE_BUSY`, `OMB_MEMORY_PARITY_ERROR`, `OMB_GATEWAY_PATH_UNAVAILABLE`, `OMB_GATEWAY_TARGET_FAILED` | Names for the other exceptions of the specification |
| 0x100 to 0x106 | `OMB_ERROR_MALFORMED` to `OMB_ERROR_UNIT_MISMATCH` | Damaged or unexpected message |
| 0x107 | `OMB_ERROR_TIMEOUT` | A time limit has passed |
| 0x108 | `OMB_ERROR_CLOSED` | The peer closed the connection, or there is none any more |
| 0x109 | `OMB_ERROR_SYSTEM` | A system call failed; `system_error` in the transport holds the `errno` value |
| 0x10A | `OMB_ERROR_ARGUMENT` | The call itself is wrong; nothing was sent |
| 0x10B | `OMB_ERROR_BUSY` | A request is still open |
| 0x10C | `OMB_ERROR_NOT_SUPPORTED` | The driver cannot do this, for example RS-485 |
| 0x10D | `OMB_ERROR_HOST` | The host name was not found |
| 0x10E | `OMB_ERROR_LINE` | Serial line: parity, framing, overrun or a wrong echo |
| 0x10F | `OMB_ERROR_NOT_OPEN` | The client or server is not open; nothing was sent. A lost connection is `OMB_ERROR_CLOSED` |
| 0x110 | `OMB_ERROR_ALREADY_OPEN` | The client, server or transport is open already, or a client or server was not initialised with zeros |
| 0x200 | `OMB_PENDING` | Not finished; not an error |

The library has two results of its own for "not open" and "already open" (*project-specific*). A new user makes these mistakes easily, and with `OMB_ERROR_ARGUMENT` would look for a wrong address or quantity instead. A step without an open request stays `OMB_ERROR_ARGUMENT`: only a program with its own loop can meet it. Rejected: a result for each wrong argument, because all have the same remedy.

The library does not report errors through `errno`, because an exception from a device is not a system error.

## 5. TCP

**Client states:** closed, connecting, ready, sending, waiting for the reply.

| Event | What the client does | Label |
|---|---|---|
| Time-out while it waits for the reply | The connection stays open. The transaction identifier tells a late reply apart (TCP-4). A part of a reply stays in the decoder, so that the rest completes it later | *standard* (TCP guide 4.4.1.3) |
| Late replies to earlier requests wait before the right one | One step takes up to 16 messages and only then looks at the time. A program that steps late thus still finds the right reply behind up to 15 of them, and does not repeat a write for nothing. When the time is over, the request ends in this step, also if a part of a further message is there. Rejected: read on for some time, which needs a second time limit and more states | *project-specific* |
| Time-out while it sends | Closes the connection. The server has a part of the request, and the next one would continue it | *project-specific* |
| A reply that began does not end in its time | Closes the connection | *project-specific* |
| Broken header | Closes the connection, because the start of the next message is unknown | *project-specific* |
| Before it sends on a connection that was idle | Receives first. It drops late replies and notices a server that has closed in the meantime. With "connect again" on, it connects before it sends, and this is no retry | *project-specific* |

With "connect again" on, a request opens the connection once, also when it is repeated. A request that was already sent is repeated only if the caller set retries. The repetition has a new transaction identifier.

If a host name has several addresses, one attempt to connect tries them in turn. An address that does not answer uses up the time of the attempt, so the next attempt starts with the next address (*project-specific*).

**Server, for each connection:** receive one message, answer it, send the whole reply, and only then receive again. One step answers at most one request for each connection. Requests that arrive together wait in the system's buffer (TCP-3). A client that does not read its replies stops only itself.

To need no second buffer, the server asks the system for exactly the bytes that are missing in the current message. This costs two receive calls for each message in place of one (*project-specific*). `omb_tcp_decoder_missing()` tells how many bytes these are.

**New clients.** One for each step, in this order:

1. `accept` takes the client from the system. A client that gave up in the meantime is no error.
2. The application sees its address and may refuse it. A refused client is closed here and never costs a good client its place (SEC-4).
3. If a connection is free, the client gets it. If not, the server closes the connection that was idle longest, provided it was idle for the set time. Otherwise it closes the new client (SEC-3).

Closing the oldest unused connection is *standard* (TCP guide 4.2.1); the minimum time is *project-specific*. If the system has no descriptor or memory left for a new client, the server goes on with its connections and looks for new clients again after 100 ms, then after twice the time, up to 1 s. Without the pause, the waiting client would end every wait at once. The pause and its times are *project-specific*.

**Socket options:** no delay, keep-alive and address reuse, as the TCP guide recommends (4.3.2, *standard*). Zephyr has the last two only with their own options. A failure to set one of the three is not an error.

**Zephyr's own network** differs from POSIX in three points (read in 4.5.0, section 12):

- **It can wait on a non-blocking socket.** Without a free buffer, it waits for one when it connects, sends, receives (to announce a new window) and closes. This is an exception to QUA-1 that the library cannot avoid. `NET_TCP_PKT_ALLOC_TIMEOUT` limits each wait: 100 ms by default, 10 ms at the shortest; the examples set 10 (*documented but optional*). The waits of all connections in one step add up. When a send gets no buffer, it fails with `ENOBUFS`, and the library tries again later.
- **A connection that has ended** gives `ENOTCONN`, which the library treats as closed.
- **There is no half-close.** When the client ends its side, Zephyr ends the other one too. A client that does so before it has the reply gets none; the server closes the connection at once.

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

1. After each `receive`, it takes complete frames from the front. The function code gives the possible lengths, for a request, a reply or an exception. The frame is the longest of them with a valid checksum, and it is complete only when no longer one is still possible. A longer one stops being possible when its checksum is wrong, or at a pause of `piece_gap`. The bytes behind the frame move to the front and stay.
2. A frame of another unit is dropped.
3. A request for this unit and a broadcast write are held until `silence` has passed without another byte, and then carried out. If a longer frame is still possible, they are held until `piece_gap`. If another byte comes first, the request is dropped: its master has moved on.
4. If the bytes at the front have no possible length with a valid checksum, are reported as damaged, or fill the buffer, they are dropped. The slave is then *out of step*: it drops everything until a pause of `piece_gap`, because it no longer knows where a frame starts. If a pause of `piece_gap` passes while the bytes at the front are not a complete frame, they are dropped, and the next byte starts a new frame. The state machine starts out of step, because a slave that opens the port can be inside a frame.
5. For a function code that the library does not know, the length is unknown. The frame ends at a pause of `piece_gap`, and everything received must be one frame with a valid checksum.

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
- Frames of other units are read past in the same way as late replies on TCP (section 5): one step takes up to 16 frames, and then the time counts.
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
- `silence` and `piece_gap` are rounded up to a kernel tick, and one tick is added, because a time read from the kernel can be a tick old (*standard*, kernel timing).

**Waking the thread.** The timer and the handler give a semaphore, on which `wait` waits. With `CONFIG_OMNIMODBUS_SERIAL_POLL`, they also submit a work item. It writes to a kernel event descriptor (`zvfs_eventfd`), which `zsock_poll()` accepts like a socket. So one call waits for sockets and serial lines together (API-4, QUA-3; *documented but optional*). The option is off by default, because it adds the work item, and Zephyr's event descriptors have to be on.

- The descriptor is non-blocking. `receive` clears it before it reads the ring, so a byte that arrives in between wakes the thread again.
- It is written from the system work queue, because it has a mutex, which an interrupt cannot take. The time of the last byte comes from the interrupt handler, so a slow work queue delays a reply but does not falsify the silence.
- The blocking calls use the semaphore also with the option, because `zsock_poll()` counts in whole milliseconds.

**Sending** has its own storage, the state machine's reply or request buffer. The interrupt handler reads from it directly, and nobody changes it until `sent()` is true. The timer is the one of the silence, because a line only sends or only receives.

1. The thread switches the receiver off and the driver on, starts the timer for the calculated end of the frame, and enables the transmit interrupt. A more urgent thread can run before the interrupt is on. The timer then moves the calculated end on, so that the UART does not seem to fail, and the line stays taken for that time (*project-specific*). The rejected alternative, to lock the scheduler, would stop every thread of the core while a driver calls the handler in a loop (below).
2. The interrupt handler fills the UART. At the first byte it calculates the end again, because the interrupt can come late. After the last byte it disables the transmit interrupt and starts the timer for the end of the frame. If the frame did not fit at once, the end is at least the time of the last bytes and one more character ahead.
3. When the timer ends, it enables the transmit interrupt and starts again for one character. The handler then asks `uart_irq_tx_complete()`, which may only be called there. If the line is not idle, the handler disables the transmit interrupt before it starts the timer anew.
4. When the line is idle, the handler stops the timer, releases the driver, enables the receiver, marks the frame as sent and wakes the thread. If the driver does not offer `uart_irq_tx_complete()`, the timer does this two characters after the calculated end.
5. If the UART is not idle 10 characters after the calculated end, and at least 20 ms after it, the library releases the line in the same way and reports a system error (`EIO`). So a broken UART cannot hold the line. The 20 ms are for drivers that look at the UART only now and then, as in Zephyr's simulator.

This timed release is a *project-specific workaround*. The release depends neither on an interrupt "transmission complete", which not every UART has, nor on an interrupt that fires without a pause. It comes at most three kernel ticks late, or one character and two ticks if that is longer. The next frame may start only 3.5 characters after this one, or 1.75 ms above 19200 baud, so with the recommended 2000 ticks per second it is not cut. Without `uart_irq_tx_complete()`, up to three characters are added. A device that answers without delay can then be cut, by calculation, unless there are more ticks. The GPIOs must be usable in an interrupt; a pin on an I2C expander is not.

- The calculated end has one tick more than the time of the characters, because the time that the kernel gives is a whole tick and can be a tick old. Inside a late timer interrupt of the kernel it can be older. Then `uart_irq_tx_complete()` still prevents an early release; without it, only the two characters of step 4 are in reserve. The kernel adds a tick to a relative time by itself, but not in an interrupt that comes inside its own timer interrupt (*standard*, `z_add_timeout()`), so the library does not rely on that.
- The release is only as good as `uart_irq_tx_complete()` of the driver. If that reports the end while the last character still leaves, the character is cut.

**Drivers that call the handler in a loop.** `uart_irq_tx_enable()` of the PL011 and Ambiq drivers calls the handler until it disables the interrupt. The step that sends would then wait until the UART has taken the last byte, against QUA-1. So when the handler is called a second time inside that call, it disables the interrupt after each part of the frame. The timer enables it again when half of the characters in the UART have left (*project-specific workaround*). How many fit is what the UART took first, when it was empty: interrupts can refill it before the second call, and the sum would be too large. There the handler fills the UART although `uart_irq_tx_ready()` says no, because these drivers say yes only when the FIFO is nearly empty.

- This needs a FIFO that lasts two kernel ticks. With a shorter one, the timer would come too late, and a gap would break the frame. The loop then goes on, and the step waits for the UART (QUA-1, exception 3). The scheduler is not locked, so interrupts and more urgent threads run. The time limit of step 5 also ends this wait. With `local_echo`, an echo longer than the ring is lost in part, because the thread cannot take it meanwhile; the default ring holds any echo. At 2000 ticks per second this concerns a FIFO of 16 characters above 176000 baud, and one that is switched off. More ticks avoid it; the header and the [Zephyr guide](zephyr.md#serial-line) say so.
- The rejected alternatives: to fill from the timer with every driver needs fast ticks also where the interrupt works; `uart_poll_out()` waits for each character.

**The settings of the line** go to `uart_configure()`. A driver without it keeps those of the devicetree. The transport then compares them with the settings of the caller, if the driver tells them, and refuses a difference. If the driver does not tell them, only RS-485 is refused (*project-specific*).

**The lock.** `uart_irq_tx_enable()` and `uart_irq_rx_enable()` are called without it (*project-specific workaround*). Some drivers call the handler inside them, and the lock would then be taken twice; others switch the power of the UART there. Calls that enable the transmit interrupt set a mark, and closing waits until it is gone, in case the timer does this on another core.

**Closing**, in this order: mark the object as closed under the spinlock; disable the receive and the transmit interrupt; stop the timer; release the driver; remove the handler; cancel the work item; close the event descriptor. The handler and the timer check the mark under the same lock. A handler that finds it disables the interrupts itself, because a level-triggered interrupt would otherwise come again without end. Cancelling can wait only for the library's own work item, which does not wait.

**RS-485 by the UART driver** is chosen with `UART_CFG_FLOW_CTRL_RS485` (*documented but optional*). All calls are `uart_*`, `gpio_*`, `zsock_*`, `zvfs_*`, `dns_*` and `k_*` (PLT-3).

## 7. Gateway

The gateway comes after 1.0 (SRV-5).

```c
enum omb_result omb_gateway_open(struct omb_gateway *gateway, struct omb_transport *tcp,
				 struct omb_transport *serial,
				 const struct omb_gateway_settings *settings);
enum omb_result omb_gateway_step(struct omb_gateway *gateway);
enum omb_result omb_gateway_run(struct omb_gateway *gateway, uint32_t wait_ms);
uint64_t omb_gateway_deadline(const struct omb_gateway *gateway);
void omb_gateway_close(struct omb_gateway *gateway);
```

A gateway is a TCP server and an RTU master in one object. Each TCP connection holds at most one request, in its own receive buffer, so the gateway needs no queue (*project-specific*). It takes the connections in turn, which keeps one busy client from blocking the others. `omb_gateway_run()` waits for both sides with one poll call and works with the library's own transports; other transports use the step form.

The exceptions 0x0A and 0x0B for these cases are *standard* (application specification, 7; the exact cases are not verified). The other choices in the table are *project-specific*.

| Case | Reply to the TCP client |
|---|---|
| The unit is 0 or above the highest unit, or the serial port has failed | Exception 0x0A |
| No reply in time, or a damaged one | Exception 0x0B |
| The device answers with an exception | That exception |
| The client has gone before its request was sent | None; the request is dropped |

After exception 0x0B for a write, the device may still have carried it out. The gateway does not repeat it, and the documentation says so. A unit of 0 is not forwarded, because nobody would answer and the client could not know whether the write arrived.

## 8. Threads and memory

**Threads.** The library has no lock and no changeable global data (QUA-5). One object belongs to one thread at a time. To share a serial line between threads, the application puts its own lock around the blocking calls. Data functions run in the thread that calls `run` or `step`; `begin` and `end` are the place for the lock of the data. On Zephyr the interrupt handlers and the thread share the ring and the send state inside the transport, protected by a spinlock.

| Part, on a 32-bit CPU | Size | Source |
|---|---|---|
| TCP connection of a server: `struct omb_server_connection` | 0.6 KiB | *measured*, 32-bit Arm with GCC |
| Serial line on Linux: `struct omb_server_connection` or `struct omb_client`, and `struct omb_serial` with 256 bytes for the name of the device | 1040 or 1064 bytes | *measured*, 32-bit Arm with Clang |
| Serial line on Zephyr, slave: `struct omb_server_connection` and `struct omb_serial` (456 bytes, or 480 with the event descriptor) | 1104 or 1128 bytes | *measured*, Cortex-M3 with GCC |
| Serial line on Zephyr, master: `struct omb_client` and `struct omb_serial` | 1128 or 1152 bytes | The client *measured* on Cortex-M3 with Clang, the rest as above |
| Client on TCP: `struct omb_client` and `struct omb_tcp` | 0.8 KiB | *measured*, 32-bit Arm with GCC |
| Stack of the library's own functions at its deepest: `omb_server_run()` on TCP with the ready-made tables | 1.0 KiB | *measured*, the same: the largest sum along the call graph of GCC |
| The same on a serial line of Zephyr, without the kernel and the drivers: slave, master, interrupt handler | 0.9, 0.6 and 0.1 KiB | *measured*, the same |
| Code: codec, client, server with tables, TCP, serial line on Zephyr | 5, 4, 4, 3 and 3 KiB | *measured*, the same |

All are inside QUA-6. The tests check the limit at compile time on the 32-bit build, and also lengths and offsets. `omb_tcp_client_init()` stores up to four addresses of a host name in 24 bytes each and frees the system's list at once.

The build leaves out roles and transports by source file: `OMNIMODBUS_CLIENT`, `_SERVER`, `_TCP`, `_SERIAL` in CMake and `CONFIG_OMNIMODBUS_...` in Kconfig (ROL-3).

## 9. When something goes wrong

The promise: no input from outside makes a step wait or stops another connection, and an exception to a write means that the data is unchanged. Three cases are outside the promise. On Zephyr, clients that use up the network buffers can make each step wait for a short time (section 5). Also on Zephyr, with some UART drivers and too few kernel ticks, a step that sends on a serial line waits for the UART (section 6). And with code 23, the application's read function can first allow a read and then refuse the same read after the write. The write then stays although the client gets an exception. The ready-made tables never do this. The client and the server have code and tests on the simulated transport, and on TCP and a serial line, both on Linux and on Zephyr.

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
| The application stops for a while and then steps again | TCP: requests are answered late, which is harmless. Slave: old requests are dropped; after more than 5 s in the middle of a reply, the port is closed (section 6) |
| A damaged frame, then a good request, without a visible gap | Everything is dropped until a pause; the master times out and repeats |
| More bytes than the interrupt ring holds | The bytes are marked as damaged; the slave is out of step until a pause |
| A parity error in a character that was 0 | The frame is dropped, although its checksum fits; on Zephyr, not with every driver (section 6) |
| The UART stops in the middle of sending | The line is released; the request or the server ends with a system error |
| RTS or the caller's function fails | The port tries again to release the line, at once and when it closes. The request or the server ends with a system error. After a damaged echo or a complete reply, it is the next request |
| The program closes a serial line while it sends | The frame is cut, the line is released, and close does not wait |
| The device restarts | Nothing is stored, so nothing can be damaged |

### Traps for the implementation

- **Zephyr, number of sockets:** one poll call takes 3 entries by default (`ZVFS_POLL_MAX`). An entry that waits for sending and receiving counts twice. A server with 4 clients needs 5. `omb_server_open()` returns `OMB_ERROR_SYSTEM` when the entries exceed the limit. The network stack has limits of its own: `NET_MAX_CONTEXTS` (6) and `NET_MAX_CONN` (4, or 8 with IPv4 and IPv6). A server with 4 clients needs 6 contexts: the listening one, the clients, and one for a new client that will be refused. Each serial line with an event descriptor needs one entry in the poll call and one in `ZVFS_EVENTFD_MAX`, which is 1 by default. The documentation and the example configuration name all four.
- **Zephyr, clock:** a kernel tick can be 10 ms on simulators and old drivers. The silence is rounded up to a tick and one is added, so replies get slower but no frame is cut. Real boards need at least 2000 ticks per second for 1.75 ms.
- **Zephyr, hardware buffer:** if a UART interrupts only every 8 characters, 3.5 characters of silence appear inside a frame. `piece_gap` must then be larger. Only a board shows this.
- **Zephyr, joined UARTs in QEMU:** the time of the emulated board runs ahead of the connection between the two. The test needs `CONFIG_QEMU_ICOUNT_SLEEP`.
- **Linux:** send with `MSG_NOSIGNAL`; otherwise a closed connection ends the program.

## 10. Tests and steps

| Level | What | Where |
|---|---|---|
| Unit | Simulated transport and clock: short reads and writes, delays, closed connections, errors from every operation | Host; each step |
| Serial line on Zephyr | A UART driver of the tests that has the time of a real line, reports errors and calls the handler in an interrupt. Zephyr's own emulated UART has no baud timing and calls the handler from a work queue. On the emulated Arm board also two UARTs with their real driver and interrupts, joined to a line. A real UART with its baud rate, parity and hardware buffer waits for the bench | Zephyr 4.5 |
| Fuzzing | Message decoder, request and reply check, row of RTU frames, and whole connections with random times. libFuzzer gets only bug fixes today, so the targets keep to its plain entry function, which other fuzzers also accept | Linux with Clang |
| Interop | Against the libmodbus package and pymodbus, each in its own process. Our helper programs use only the public documentation of libmodbus and are not installed. The serial tests use a pair of pseudo terminals, which have no parity. The program that joins them adds the time of a real line | Linux |
| Build checks | Names, heap calls, writable data, vendor headers, sizes, stack, licence lines | Linux and Zephyr |
| Bench | RS-485 direction, silence, adapters | Hardware, before 1.0 |

### Examples

Eight programs in [`examples/`](../examples/README.md): `tcp_server`, `tcp_client`, `rtu_master` and `rtu_slave`, each for Linux and for Zephyr (EXA-1, EXA-2). The two for TCP have all library calls in one file for each system, so that a reader sees the whole use at once; the price is that the two files repeat each other. The two for a serial line share the Modbus part between the systems, because their setup of the port is longer. This layout is *project-specific*. Five more, for Linux only, show what these leave out: `requests` has one request of each kind, `monitor` handles errors and lost connections, `own_data_server` has its own data functions and event loop, `event_loop` has a client in the event loop of a program, and `gateway` forwards TCP requests to a serial line with a server and a client. It is not the gateway of [section 7](#7-gateway): it holds up all clients while one request waits, it answers 0x0B and not 0x0A when its port is lost, because a write may have left, and it still forwards a request whose client has gone. These differences are *project-specific*.

- **Linux:** address, port, device, baud rate and unit come from the command line. [Getting started](getting-started.md) shows how to run a pair on one PC: TCP over `127.0.0.1`, and serial over two pseudo terminals, which the program `tests/pty_pair.c` joins to a line.
- **Zephyr:** the same values come from Kconfig and the devicetree. Each example runs in Zephyr's simulator against the Linux example of the other role, with numeric addresses, or on the pseudo terminals of `tests/pty_pair.c` through Zephyr's driver for the serial ports of the computer (*documented but optional*). An overlay shows the wiring of a real RS-485 board; it is not tried.
- The test run starts each pair and compares the values, so an example cannot go stale.

### Steps

Each step ends with its tests, its example and its part of the user documentation, and is usable alone. Sizes are lines of code and tests, *estimated*. A requirement stands at the step that completes it.

These hold for all code and are checked in every step: PLT-1, PLT-3, PLT-4, PLT-6, QUA-1, QUA-2, QUA-4, QUA-5, QUA-7, SEC-1, LIC-1, LIC-2, LIC-3.

| Step | Content | Needs | Completes | Lines |
|---|---|---|---|---|
| 1 | Rename today's code to OmniModbus and `omb_`; own test values; licence lines; trademark note. No change in behaviour | – | – | mechanical |
| 2 | Codec: client side of 17, 22 and 23; `struct omb_access`; `other_function`; number conversion; names and texts for results; `omb_tcp_decoder_missing()`; lengths of RTU frames and slave side of RTU framing; highest unit as an argument of `omb_rtu_frame_finish()` | 1 | API-10: tests also run on a big-endian CPU in the emulator QEMU | 800 + 1000 |
| 3 | `transport.h`, simulated transport, TCP client on Linux; example; first interop test and fuzz targets | 2 | TCP-4, API-1, API-5, API-6 | 1000 + 1200 |
| 4 | TCP server and ready-made tables on Linux; example; how to report a vulnerability | 3 | TCP-2, TCP-3, API-3, SRV-1, SRV-2, SRV-3, SRV-4, QUA-3, SEC-2, SEC-3, SEC-4, SEC-5, SEC-6, SEC-8 | 800 + 1200 |
| 5 | TCP client and server on Zephyr; examples | 4 | TCP-1 | 300 + 400 |
| 6 | RTU master on Linux with kernel RS-485; example | 3 | SER-8 | 700 + 900 |
| 7 | RTU slave on Linux; example | 4, 6 | ROL-2, SER-3, SER-5, SER-7, SER-10, FC-1, FC-7, API-2, API-8 | 400 + 900 |
| 8 | RTU master and slave on Zephyr; examples; build options for roles | 5, 7 | ROL-1, ROL-3, SER-2, SER-4, API-4, PLT-2, QUA-6, EXA-1, EXA-2 | 600 + 600 |
| 9 | Units 248 to 255; RTS by the library or the caller | 7 | API-9, PLT-5 | 250 + 300 |
| 10 | Gateway (after 1.0) | 5, 7 | SRV-5 | 350 + 500 |
| 11 | Device identification (43/14) (after 1.0) | 4 | FC-2 | 300 + 400 |
| 12 | Codes 8, 7, 11 and 12 with the counters of the line (after 1.0) | 7 | FC-3, FC-4 | 400 + 500 |
| 13 | Bench runs, long fuzzing, second interop partner. Then 1.0, on the owner's word | 1 to 9 | SER-1, SER-6, API-7, QUA-8, QUA-9 | small |

**The serial examples on one PC:** the master drops bytes that come before its request can have left at the set baud rate (section 6). A pseudo terminal passes bytes on at once, so our slave answers earlier than that, and the examples (EXA-1) would fail with time-outs. The program that joins the two pseudo terminals therefore holds each frame for the time of a real line (*project-specific workaround*, in the tests only). Rejected:

- The slave waits for the line time of the request before it replies: every reply on a real line would come later, for the sake of a test.
- The transport recognises a pseudo terminal and is less strict: the examples would then not run the code that runs on a real line.
- The examples set `ignores_baud`: they would then not run the code that runs on a real line, either.
- `socat` as the pair: it has to be installed, and it has no such time either.

SER-1, SER-6 and API-7 wait for the bench, because pseudo terminals have neither a baud rate nor parity nor a direction signal. The baud rates of SER-1 need two real adapters, or one adapter and one board.

**State:** steps 1 to 9 are done, on Linux and Zephyr. That was the first target, set for 2026-12-31. Step 13 is next; steps 10 to 12 come after 1.0.

**Versions** (requirements, decision 12): 0.1.0-alpha had steps 1 to 8. A beta, the first being 0.2.0-beta, has steps 1 to 9, and a release candidate follows the bench runs of step 13.

After 1.0, each with its own page: ASCII (SER-9), several open requests (TCP-5), codes 20, 21 and 24 (FC-5), TLS (SEC-7). TLS fits behind `transport.h`; Zephyr has TLS sockets. Whether they give access to the role in the client's certificate, which Modbus Security needs, is not verified.

**Cost to undo.** Before 1.0, `transport.h`, client and server can change with a 0.x release. After 1.0 the hard parts are `transport.h`, `struct omb_access` and the values of `enum omb_result`. A reason to decide again: a second system without a clock or without a way to wait for several sources.

## 11. Hardware

Step 13 needs hardware and the owner's word before each use of a board: two USB RS-485 adapters for Linux, at least one with an FTDI chip, and one Zephyr board with a free UART and an RS-485 driver. Without them SER-1, SER-6, API-7 and QUA-9 stay open, and 1.0 cannot be released. The 0.x releases do not need them. [Bench tests](bench.md) has the procedure.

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
- Not verified: that every system chooses a free port for port 0, because POSIX `bind` says nothing about it (the tests rely on it on Linux, macOS and Zephyr); whether closing a Linux terminal waits for its output with every driver; that `termios2` and the query for an empty transmit buffer work with every Linux serial driver; how far a baud rate may be off before characters are read wrongly (the limit of 2 percent is ours); RS-485 and RTS with a real driver, which the tests only imitate, also how late the line is released, whether RTS is raised for a moment when a port opens, and which USB adapters report an empty transmitter; that all UART drivers of the boards in question support the interrupt-driven API; the behaviour of these drivers on their hardware, which was only read in the source; the Ambiq driver with `CONFIG_PM`, where `uart_irq_tx_disable()` between two refills allows the system to suspend while characters still leave; the examples on the FRDM-K64F, for which they were never built
