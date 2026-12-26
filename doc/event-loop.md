# Waiting, event loops and threads

For a developer whose program does more than Modbus: which calls wait, how to run clients and servers in your own event loop, and what threads may share.

The simplest way needs none of this: a thread that uses only the blocking calls, one for each serial line and one for each TCP server.

## When a call can wait

| Call | Waits |
|---|---|
| A request such as `omnimodbus_read_holding_registers()` | For the reply, within the time limits of the client's settings |
| `omnimodbus_server_run()` | Until there is something to do, for at most the time that you give |
| Every other call of a client or server and its connection, also `omnimodbus_client_step()`, `omnimodbus_server_step()` and the calls that open and close | Never, with the three exceptions below |

Closing a serial port discards what is not sent yet, so that it does not wait for it. This is not verified with every Linux driver.

### Exception 1: the lookup of a host name

`omnimodbus_tcp_client()` waits for the name server if you give it a name. On Linux, the system sets the limit. On Zephyr, it is about 5 s. The lookup happens only there and only once: a new connection uses the addresses that were found.

**To avoid it,** give the address in numbers, or call `omnimodbus_tcp_client()` before your event loop starts.

### Exception 2: TCP on Zephyr without a free network buffer

When Zephyr's own network has no free buffer, it waits for one, although the library asked it not to. So a call that otherwise never waits can wait when it opens or closes a connection, sends or receives.

- **Limit:** each wait takes about `CONFIG_NET_TCP_PKT_ALLOC_TIMEOUT`. The default is 100 ms, and the shortest is 10 ms.
- **The waits add up:** one step serves all connections of a server, and each can wait. So a step of a server with many clients can need much longer. The same holds for a client that tries several addresses.
- **What to do:** set the option to 10, as the examples do, and give the network enough buffers (`CONFIG_NET_BUF_TX_COUNT`, `CONFIG_NET_PKT_TX_COUNT`).
- **If no buffer comes:** a send is tried again until the time limit of the request or reply. A connection that cannot be opened for this reason fails with `OMNIMODBUS_ERROR_SYSTEM` and `ENOBUFS`.

### Exception 3: a serial line on Zephyr with a PL011 or Ambiq UART

The drivers of these UARTs call the library in a loop when it begins to send. If the FIFO of the UART lasts less than two kernel ticks, the step that sends waits until the UART has taken the whole frame. That is the case at 2000 ticks per second with a FIFO of 16 characters above 176000 baud, or with a FIFO that is switched off.

- **Limit:** about the time of the frame on the line. If the UART stops, the wait ends 10 characters or 20 ms, whichever is longer, after the calculated end, and the request or the server ends with an error.
- **Other threads:** interrupts and threads that are more urgent than the one that sends still run. Less urgent ones do not.
- **With `local_echo`:** your thread cannot take the echo during the wait. The default buffer holds any echo. If you set `CONFIG_OMNIMODBUS_SERIAL_BUFFER_SIZE` to less than the echo, a part of it is lost, and it counts as damaged.
- **To avoid it,** set a higher `CONFIG_SYS_CLOCK_TICKS_PER_SEC`.

Your own callbacks also count: while one runs, the server and all its clients wait.

## Your own event loop

One thread can run many clients and servers with the steps. A step takes what has arrived, sends what it can and returns. Then your program waits, together with everything else that it waits for, until there is something to do or the deadline has come:

```c
#include <omnimodbus/client.h>
#include <omnimodbus/tcp.h>

/* Runs one request. Add the descriptors of your program to entries. */
enum omnimodbus_result run(struct omnimodbus_client *client, struct omnimodbus_tcp *tcp,
		    const struct omnimodbus_request *request)
{
	enum omnimodbus_result result = omnimodbus_client_start(client, request);

	if (result != OMNIMODBUS_OK) {
		return result;
	}
	while ((result = omnimodbus_client_step(client)) == OMNIMODBUS_PENDING) {
		omnimodbus_pollfd entries[1];
		size_t count = omnimodbus_tcp_poll_entries(tcp, entries, 1);
		uint64_t now = tcp->transport.ops->now_us(tcp->transport.context);
		uint64_t deadline = omnimodbus_client_deadline(client);
		int timeout = -1; /* no limit */

		if (deadline != OMNIMODBUS_NEVER) {
			timeout = deadline > now ? (int)((deadline - now) / 1000 + 1) : 0;
		}
		poll(entries, count, timeout);
	}
	return result;
}
```

[`examples/machine`](../examples/machine/linux.c) is a server that shares one `poll()` with the work of its program. The code above is for Linux. On Zephyr, call `zsock_poll()` in place of `poll()`; `omnimodbus_pollfd` is the right type for both.

- **Server:** use `omnimodbus_server_step()` with `omnimodbus_tcp_poll_entries()` and `omnimodbus_server_deadline()`. The array for `poll()` needs as many entries as `omnimodbus_tcp_server()` got. The deadline is often `OMNIMODBUS_NEVER`, when only a client can give the server something to do. A step of the server never returns `OMNIMODBUS_PENDING`: step again after each `poll()`.
- **Serial line:** use `omnimodbus_serial_poll_entries()` with a `struct pollfd` in place of `omnimodbus_tcp_poll_entries()`. Always step at the deadline: for a slave on Linux, it is never `OMNIMODBUS_NEVER`, and with `OMNIMODBUS_SERIAL_RTS` the port holds the line until you do.
- **Serial line on Zephyr:** the call needs `CONFIG_OMNIMODBUS_SERIAL_POLL` and takes a `struct zsock_pollfd`. [Zephyr](zephyr.md#serial-line) has the options that go with it.
- Get the entries again after each step, because they change.

## Threads

The library has no global or static variables that change. You can use any number of clients, servers and connections at the same time, in any threads, without a lock, as long as each call has its own buffers and decoder. One `struct omnimodbus_client` or `struct omnimodbus_server`, with its `struct omnimodbus_tcp` or `struct omnimodbus_serial`, belongs to one thread at a time.

The library takes no lock, so your code protects what threads share:

- **A decoder or buffer** used by several threads needs a lock.
- **The data behind the [callbacks](server.md#your-own-data-functions)**, also the arrays of the ready-made tables, needs a lock when anything else uses it. Hold it during a whole request, not in each callback, because codes 22 and 23 read and write in several callbacks. With `server.h`, take it in `begin` and release it in `end`, both in the settings. Otherwise hold it during the whole `omnimodbus_server_reply()` call. A request never waits, unless your callbacks do.
