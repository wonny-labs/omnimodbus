# Requirements of OmniModbus

For the engineers who design, build and test the library. It says what the library must do and how each point is checked. How it does it is in the [design](design.md).

Status: **approved** by the owner on 2026-12-25, with the [decisions](#8-decisions) as recommended. The examples (EXA-1, EXA-2) were added on the owner's request on the same day. On 2026-12-26 the owner decided that section 3 is the library's own feature list ([decision 11](#8-decisions)); no requirement was dropped.

**In short:** OmniModbus is a C library for all four Modbus roles, TCP client and server and RTU master and slave, on Linux and Zephyr. Version 1.0 has 11 function codes and a way to add more, and the other features of section 3. A gateway from TCP to a serial line and the function codes 43/14, 8, 7, 11 and 12 come after 1.0. It uses no heap and no vendor driver, and a call never waits unless the caller asks for it, apart from the exceptions in QUA-1.

## 1. Purpose and users

| User | Need |
|---|---|
| Developer of a Linux program or gateway | Talk to devices, or act as one, with a few calls, and choose the licence of their own program freely |
| Developer of Zephyr firmware | The same calls on a microcontroller, with memory use known at build time |
| Developer with another transport or system | Use the protocol with their own way to send and receive bytes |

Zephyr's own Modbus stack covers the serial line and leaves the TCP connection to the application. nanoMODBUS (MIT licence) is close in scope, but its README asks the user to supply blocking read and write functions.

**Words.** *Client* and *master* send requests; *server* and *slave* answer them. *Unit* is the address of a device, also called slave ID. *1.0* is the first release that meets every requirement marked 1.0. Smaller releases before it are 0.x; [decision 12](#8-decisions) says how they are marked. *Later* means after 1.0, without a date.

**How a requirement is checked.** *Unit test*: on the host, with a simulated transport and a simulated clock. *Interop*: against another implementation, in a separate process. *Build*: a check in the build or on its output. *Bench*: on real hardware. *Review*: by reading.

## 2. Roles and transports

| ID | Requirement | Release | Accepted when |
|---|---|---|---|
| ROL-1 | TCP client, TCP server, RTU master and RTU slave, each on Linux and on Zephyr | 1.0 | Interop: each role exchanges every function code of section 4 that both sides support |
| ROL-2 | The client calls are the same on TCP and on a serial line; so are the server's data functions | 1.0 | Build: one test source runs on both and differs only in how it opens the connection |
| ROL-3 | A build can leave out client, server, TCP or serial | 1.0 | Build: the symbols of the part are absent |
| TCP-1 | IPv4, IPv6 and host names; any port, 502 by default | 1.0 | Interop over `127.0.0.1`, `::1` and `localhost` |
| TCP-2 | A server serves several clients at the same time, up to a number that the caller sets | 1.0 | Unit test: 8 clients, one of them stalled; the other 7 get their replies without delay |
| TCP-3 | A server answers requests that arrive together, one after the other and in order | 1.0 | Unit test: 3 requests in one block, and one request in single bytes |
| TCP-4 | A client never takes the reply to an earlier request for the reply to the current one | 1.0 | Unit test: a late reply with the old transaction identifier is dropped |
| TCP-5 | A client can have several open requests on one connection | Later | Interop with 1 to 16 open requests, the range in the TCP guide |
| SER-1 | RTU with 8 data bits; even, odd or no parity; 1 or 2 stop bits; any baud rate that the driver accepts; 19200, even parity and 1 stop bit by default | 1.0 | Interop at 9600, 19200 and 115200 with each parity |
| SER-2 | A frame ends after a silence of 3.5 characters, or of 1.75 ms above 19200 baud. The caller can set a longer time | 1.0 | Unit test at the limit, below and above it |
| SER-3 | A slave on Linux also answers when the system delivers a frame in pieces up to 16 ms apart, or together with earlier traffic of other units | 1.0 | Unit test of both cases with a request to this unit at the end |
| SER-4 | A slave ignores frames with a wrong checksum, a parity error or another unit, and sends nothing for them. Exception: with the Zephyr drivers of the Kinetis UART and the Renesas RA SAU, only the checksum catches a parity error, so a frame whose only fault is the parity bit is accepted | 1.0 | Unit test for each case |
| SER-5 | Broadcast (unit 0): a slave carries out writes and does not reply; a master waits for a settable time, not for a reply | 1.0 | Unit test of codes 5, 6, 15 and 16; interop |
| SER-6 | RS-485: the library switches the direction of the transceiver through the operating system. It releases the line only after the last stop bit | 1.0 | Bench: the direction signal and the line on a logic analyser, at 9600 and 115200 |
| SER-7 | With the setting for a line that echoes, neither role takes its own bytes for a message | 1.0 | Unit test: the echo of a code 6 reply, which equals its request, causes no second write |
| SER-8 | After a damaged reply, a master sends nothing until the response time of the failed request is over | 1.0 | Unit test |
| SER-10 | A slave does not answer a request whose last byte came in longer ago than a settable time, 500 ms by default | 1.0 | Unit test below and above the limit |
| SER-9 | ASCII mode for master and slave | Later | Interop with pymodbus |

Reasons for the limits:

- SER-1 and SER-2 are *standard* (serial line specification, 2.5.1 and 5).
- SER-3 is a *project-specific workaround*. A common USB adapter chip holds received bytes for up to 16 ms by default, so a Linux program cannot see the real gaps.
- SER-10 is *project-specific*: a late reply disturbs the traffic of all units on the line. The owner added it on 2026-12-25.
- SER-9 comes later because the specification makes ASCII optional.

## 3. Features

What a user of the library can do, and where it is required. The README [says what the current version can do](../README.md#what-works-today).

| Feature | Release | Requirement or reason |
|---|---|---|
| RTU, and TCP over IPv4 and IPv6, with host names. The port is a number, because Modbus has one well-known port | 1.0 | ROL-1, TCP-1 |
| Connect, close, and discard received bytes | 1.0 | API-1 |
| Set the unit of each request; 0xFF for a directly connected TCP device; broadcast | 1.0 | API-1, SER-5 |
| Client calls for codes 1 to 6, 15, 16, 17, 22 and 23 | 1.0 | FC-1 |
| Raw request and raw reply | 1.0 | FC-7 |
| Raw request with a transaction identifier that the caller chooses | Not planned | [Decision 14](#8-decisions) |
| Server: listen, accept, receive, reply, reply with an exception | 1.0 | SRV-1 |
| Data tables in memory with a start address for each | 1.0 | SRV-2 |
| Allocation of these tables by the library | Not planned | The caller supplies the memory (QUA-4) |
| Gateway: forward requests from TCP to a serial line | Later | SRV-5 |
| Time limits for connecting, for a reply, for a gap inside a message and for an idle connection | 1.0 | API-3 |
| Connect again after a lost connection; repeat a request without a reply | 1.0 | API-5, API-6 |
| RS-232, and RS-485 switched by the Linux kernel | 1.0 | SER-6 |
| RTS set by the library, with polarity and delay, or by the caller's function | 1.0 | API-7 |
| Baud rates that are not in the usual list | 1.0 | SER-1 |
| 5, 6 or 7 data bits | Later | RTU needs 8. ASCII uses 7 and brings this setting with it |
| Own event loop: read what to wait for, and supply an own connection | 1.0 | API-4, PLT-5 |
| Ask who is connected, and get a notice of a lost client | 1.0 | API-11 |
| A call that stops a waiting server from another thread or a signal handler | Not planned | The program ends its own loop: the wait of the server has a limit that the caller sets. The [design](design.md#3-execution-model) has the alternatives. Proposed on 2026-12-27; the owner has not decided yet |
| Length of the frame header for the caller | Not planned | The caller never handles a frame header |
| Texts for errors | 1.0 | API-2 |
| Trace of the sent and received bytes | 1.0 | API-8 |
| Units 248 to 255 on a serial line | 1.0 | API-9, off by default |
| Reply to a broadcast | Not planned | Several slaves that reply at once destroy each other's frames, and the specification forbids it |
| Float in the byte orders ABCD, BADC, CDAB and DCBA; 32-bit and 64-bit integers; bits and bytes | 1.0 | API-10 |
| FreeBSD, QNX, Windows, macOS, Embox | Not planned | The owner chose Linux and Zephyr. PLT-5 leaves the way open |

## 4. Function codes

*Standard*: the application specification defines all of these codes.

| ID | Priority | Codes | Client | Server | Release |
|---|---|---|---|---|---|
| FC-1 | 1 | 1, 2, 3, 4, 5, 6, 15, 16, 17, 22, 23 | yes | yes | 1.0 |
| FC-2 | 2 | 43/14 (read device identification): basic, regular, extended and one object | yes | yes | Later |
| FC-3 | 3 | 8 (diagnostics): echo of data, and the counters of the serial line | yes | serial only | Later |
| FC-4 | 4 | 7 (exception status), 11 (event counter), 12 (event log) | yes | serial only | Later |
| FC-5 | 5 | 20, 21 (file records), 24 (FIFO queue) | yes | yes | Later |
| FC-6 | – | 43/13 (CANopen) | no | no | Not planned |
| FC-7 | 2 | Any other code, with the caller's own function on the server and a raw request on the client | yes | yes | 1.0 |

- Of these codes for later, FC-2 comes first: it works on TCP and serial, and it is the standard way to ask a device what it is.
- FC-3 and FC-4 are "serial line only" in the specification, so a TCP server answers them with exception 1 by default. Code 17 has the same mark, but works on both (*project-specific*), because the application decides: a server answers it only if the application supplies the data.
- FC-2 to FC-5 can wait, because FC-7 already lets an application use these codes.
- FC-6 needs the CANopen specification of another organisation.

**Accepted when**, for each code: unit tests cover the smallest and largest quantity, one above it, the end of the address range, each wrong length and each exception; and an interop test passes where another implementation offers the code.

## 5. Behaviour of the API

| ID | Requirement | Release | Accepted when |
|---|---|---|---|
| API-1 | A blocking client needs three steps: open, one call for each request, close. Data goes in and out as arrays of registers or bits, not as bytes of a message | 1.0 | Review: the client example has no Modbus byte in it and at most 30 lines |
| API-2 | Every failure has its own result: each exception code, time-out, connection closed, damaged message, wrong argument, system error. Each has a text | 1.0 | Unit test: each result occurs once and has a text |
| API-3 | The caller can set the time limits for connecting, for a reply, for a gap inside a message and for a server connection without requests | 1.0 | Unit test: each limit ends the wait at its time on the simulated clock |
| API-4 | The library fits into the caller's own event loop: it says what to wait for and until when, also as the time-out of `poll()` | 1.0 | Unit test: a program with one `poll()` call runs a client and a server |
| API-5 | A client connects again at its next request, if the caller switched that on. It tries once for each request and never in an endless loop | 1.0 | Unit test: the server closes, comes back, and stays away |
| API-6 | The library repeats no request unless the caller sets a number of retries. The default is 0, because a server may have carried out a request whose reply was lost | 1.0 | Unit test: the number of sent requests |
| API-7 | On Linux, the caller can choose RTS control by the library (polarity, delay before and after) or by an own function | 1.0 | Unit test of the order of calls; bench |
| API-8 | The caller can receive every sent and received frame for a trace. Without this, the library writes no output | 1.0 | Unit test |
| API-9 | Departures from the specification are off by default, and each has its own setting | 1.0 | Unit test with the setting off and on |
| API-10 | Functions convert float, 32-bit and 64-bit values in the four orders, and single bits | 1.0 | Unit test on a little-endian and a big-endian target |
| API-11 | A client tells whether it is connected. A TCP server tells who is connected, and tells the application of each client that it has lost, with the reason | 1.0 | Unit test of each reason, of a client that loses its place, and of a refused one |
| SRV-1 | The application supplies functions that read and write its data. A function can refuse with any exception code, and sees the unit of the request | 1.0 | Unit test |
| SRV-2 | For the simple case, the application supplies four arrays with start addresses and no function | 1.0 | Interop: a server example with at most 30 lines |
| SRV-3 | When a write is refused, the ready-made tables of SRV-2 are unchanged | 1.0 | Unit test for codes 5, 6, 15, 16, 22 and 23 |
| SRV-4 | The application can take a lock for the whole of one request | 1.0 | Unit test: a second thread never sees half of a write |
| SRV-5 | A gateway forwards TCP requests to a serial line. It answers exception 0x0A when it cannot forward, and 0x0B when the device does not answer | Later | Interop: two TCP clients and two slaves |

## 6. Platforms and quality

| ID | Requirement | Release | Accepted when |
|---|---|---|---|
| PLT-1 | Linux on 32-bit and 64-bit CPUs, with glibc and musl | 1.0 | Build and unit tests on x86-64 and 32-bit Arm, with both C libraries |
| PLT-2 | Zephyr 4.5 | 1.0 | Build and tests with Zephyr's test runner |
| PLT-3 | Only the APIs of the operating system: sockets and terminal devices on Linux; sockets, UART, GPIO and kernel services on Zephyr. No header, type or driver of a chip vendor | 1.0 | Build: an include check; the same source builds for boards of two chip vendors and for Zephyr's simulator |
| PLT-4 | The protocol part builds alone with any C99 compiler | 1.0 | Build without an operating system |
| PLT-5 | A user can supply an own transport without a change in the library, and all calls of section 5 work on it | 1.0 | Unit test: the simulated transport uses public headers only |
| PLT-6 | The library can be in one program with libmodbus and in one image with Zephyr's own Modbus stack | 1.0 | Build: both link without a name clash |
| QUA-1 | Every operation has a form that returns at once. There are three exceptions. (1) The lookup of a host name; a numeric address needs none. (2) For TCP on Zephyr, a wait for a free network buffer when a connection is opened or closed, sends or receives. The configuration limits these two waits. (3) For a serial line on Zephyr, if the UART driver calls the interrupt handler in a loop inside `uart_irq_tx_enable()` (PL011, Ambiq) and its FIFO lasts less than two kernel ticks: the step that starts to send waits until the UART has taken the frame. If the UART does not take it, the wait ends 10 characters or 20 ms, whichever is longer, after the calculated end of the frame, and the request or the server ends with an error. Interrupts and more urgent threads still run during this wait. A higher tick rate avoids it | 1.0 | Unit test: with a silent peer, no call waits |
| QUA-2 | Every operation that waits has a time limit and keeps it, also when bytes arrive one by one | 1.0 | Unit test on the simulated clock |
| QUA-3 | The number of clients and servers has no limit in the library. One thread can run all of them. The library starts no thread | 1.0 | Unit test: 4 clients and 4 servers in one thread; review |
| QUA-4 | No heap use by the library; all memory comes from the caller. On Linux, the host name lookup of the C library may use the heap | 1.0 | Build: no reference to `malloc`, `calloc`, `realloc`, `free` or `k_malloc` |
| QUA-5 | No variable that changes and is shared between instances. Different instances can run in different threads without a lock; one instance belongs to one thread at a time | 1.0 | Build: no writable data in the library; ThreadSanitizer test with 8 threads |
| QUA-6 | At most 1 KiB of memory for each TCP connection, at most 2 KiB for each serial line, and at most 1.5 KiB of stack in the library's own functions. Proposed limits; the [design](design.md#8-threads-and-memory) has the measured values | 1.0 | Build: a size check on a 32-bit target; a stack report |
| QUA-7 | C99 without warnings; headers usable from C++ | 1.0 | Build with GCC and Clang, warnings as errors, also with `-std=c99`, and one C++ file that includes every header |
| QUA-8 | Every function that reads received bytes is fuzzed | 1.0 | One hour for each fuzz target before a release, with AddressSanitizer and UndefinedBehaviorSanitizer, without a finding |
| QUA-9 | Interoperability with libmodbus in all four roles, and with a second implementation (pymodbus, BSD licence) for what libmodbus does not offer | 1.0 | Interop tests run before each release; a bench run with one real RS-485 line on Linux and on one Zephyr board |

**Examples:**

| ID | Requirement | Release | Accepted when |
|---|---|---|---|
| EXA-1 | A program that runs for each role, TCP server, TCP client, RTU master and RTU slave, on Linux and on Zephyr | 1.0 | Linux: each client or master example reads from and writes to the matching server or slave example on one PC, serial over a pair of pseudo terminals. Zephyr: the same in Zephyr's simulator against the Linux examples |
| EXA-2 | A user can run them without changing the source. Linux takes address, port, device, baud rate and unit on the command line; Zephyr takes them from its configuration | 1.0 | The commands in the user documentation run as written, in the automatic tests |

The limit of 30 lines in API-1 and SRV-2 counts the Modbus part, without the command line.

## 7. Security, licence and limits of scope

| ID | Requirement | Release | Accepted when |
|---|---|---|---|
| SEC-1 | No received byte sequence causes a wrong memory access, an endless loop or a wait without a limit | 1.0 | QUA-2 and QUA-8 |
| SEC-2 | A client that stops inside a message, or whose replies the system can no longer take, loses its connection after a time limit | 1.0 | Unit test of both cases |
| SEC-3 | When all connections are in use, a new client gets the place of the one that was idle longest, if that one was idle for a settable time. Otherwise the server refuses the new client | 1.0 | Unit test: with an idle connection and without one |
| SEC-4 | The application can refuse a client by its address before the server reads any data | 1.0 | Unit test |
| SEC-5 | A server listens only on the address that the caller names; "all addresses" must be written out | 1.0 | Unit test: no address gives an error |
| SEC-6 | The documentation says that Modbus has no login and no encryption, and that a server belongs on a protected network | 1.0 | Review |
| SEC-7 | Modbus Security: TLS 1.2 or newer, certificates on both sides, port 802 | Later | Its own requirements page |
| SEC-8 | The repository says how to report a vulnerability in private | 1.0 | Review |
| LIC-1 | Apache-2.0, with a licence line in each file. The library links no LGPL or GPL code | 1.0 | Build: licence check |
| LIC-2 | Clean room: nobody who works on the library reads or copies the source code of libmodbus. Only its public documentation and its running behaviour are used | 1.0 | Review of each change |
| LIC-3 | No company, product or customer name and no code from another project | 1.0 | Review before the first public commit |

SEC-3 and SEC-4 follow the TCP guide (4.2.1 and 4.2.3), which recommends closing the oldest unused connection. The minimum idle time is our addition: without it, a new client could push out a working one.

**Out of scope:** Modbus over UDP, Modbus Plus, a configuration tool, a simulator, bindings for other languages, storage of the data, and a check of whether a value makes sense for the machine.

## 8. Decisions

Approved by the owner on 2026-12-25.

| No. | Decision | Reason |
|---|---|---|
| 1 | Own function names, with the prefix `omb_`, and `OMB_` for macros and constants (owner, 2026-12-27; before, the prefix was the full name, `omnimodbus_`) | The full name made the calls long and hard to tell apart. Other Modbus software uses the prefix `modbus_`, such as Zephyr's own stack, so equal names break PLT-6 |
| 2 | The library is called **OmniModbus** in text and `omnimodbus` in names and paths. Headers are in `<omnimodbus/...>`, `<omnimodbus.h>` includes them all, the CMake options start with `OMNIMODBUS_`, and the Zephyr option is `CONFIG_OMNIMODBUS`. Only names in C have the short prefix of decision 1 | The name says what the library is for. Modbus is a registered trademark of Schneider Electric USA, Inc., so the README names the owner of the mark and says that the project is independent |
| 3 | Apache-2.0, "Copyright 2026 The omnimodbus authors" | Zephyr uses the same licence, and it includes a patent grant |
| 4 | The tests use our own values and name the section of the specification that they check. The example messages of the specification leave the tests before the first commit | The specifications state no terms for reuse, and the website reserves all rights. Interop (QUA-9) gives the independent check |
| 5 | A receiver does not drop a frame because of a gap of more than 1.5 characters inside it, and the documentation says so. This departs from the serial specification (2.5.1.1) | Neither system reports the time of each character reliably, and the checksum finds damaged frames. Zephyr's own stack does not check it either |
| 6 | ASCII mode comes after 1.0 | It is optional in the specification |
| 7 | Modbus Security (TLS) comes after 1.0 | It needs a TLS library on Linux, certificates and roles. PLT-5 keeps the way open |
| 8 | The function codes and their priority are those of section 4 | – |
| 9 | Zephyr 4.5, and not the older long-term support release 3.7 (owner, 2026-12-26) | 4.5 is the newest release |
| 10 | 0.x releases are published before 1.0 | Each step is usable by itself, and users find interface faults before the names are fixed |
| 11 | The requirements and the documentation describe the library by its own features, without a comparison with libmodbus or a table of its calls (owner, 2026-12-26). The interop tests stay (QUA-9) | libmodbus was only the reference and the goal at the start |
| 12 | Versions follow [Semantic Versioning](https://semver.org). The first one is 0.1.0-alpha. A version is a beta when all features for 1.0 are in it, and a release candidate (rc) after the bench runs. Only the owner decides on 1.0.0 (owner, 2026-12-26) | *Standard*. The mark tells a user how far the library is |
| 13 | The gateway, function code 43/14 and codes 7, 8, 11 and 12 come after 1.0 (owner, 2026-12-26) | 1.0 is ready sooner, and FC-7 already lets an application use these codes |
| 14 | The client numbers its requests itself. A caller cannot choose the transaction identifier (owner, 2026-12-26) | A chosen identifier could equal one that the client uses later, so the client had to close the connection after a time-out. Who needs it, builds the frame with `tcp_frame.h` |
| 15 | The convenience functions that a program would otherwise write itself are added before 1.0: API-11 and the time-out in API-4 (owner, 2026-12-27) | Without the time-out, each program with its own event loop repeats a calculation that is easy to get wrong. Without API-11, it cannot know that a client is gone |

## 9. Sources

Read on 2026-12-25, unless marked.

- Modbus Organization, [specifications](https://www.modbus.org/modbus-specifications): Application Protocol V1.1b3 (function codes in 5.1 and 6, exceptions in 7); Serial Line V1.02 (addresses 2.2, broadcast 2.4.1, RTU and ASCII 2.5, defaults 5); Messaging on TCP/IP V1.0b (connections 4.2, unit and open requests 4.4.1); Security Protocol (port 802, R-01 to R-03). [Legal page](https://www.modbus.org/legal)
- libmodbus, for the interop tests: [reference](https://libmodbus.org/reference/)
- Zephyr: [Modbus](https://docs.zephyrproject.org/latest/services/connectivity/modbus/index.html) and its [serial source](https://github.com/zephyrproject-rtos/zephyr/blob/main/subsys/modbus/modbus_serial.c), [UART](https://docs.zephyrproject.org/latest/hardware/peripherals/uart.html), [sockets](https://docs.zephyrproject.org/latest/services/connectivity/networking/api/sockets.html), [releases](https://docs.zephyrproject.org/latest/releases/index.html)
- Linux: [RS-485](https://docs.kernel.org/driver-api/serial/serial-rs485.html). USB adapter delay: [FTDI](https://www.ftdichip.com/Support/Knowledgebase/settingacustomdefaultlaten.htm), read only as a search result
- Other libraries: [nanoMODBUS](https://github.com/debevv/nanoMODBUS), [pymodbus](https://github.com/pymodbus-dev/pymodbus). Version 3.16.3 has client calls for all function codes of section 4 except 43/13 (its source, read on 2026-12-26)
- [Semantic Versioning 2.0.0](https://semver.org), read on 2026-12-26
