# Waiting, event loops and threads

For a developer whose program does more than Modbus: which calls wait, how to run clients and servers in your own event loop, and what threads may share.

The simplest way needs none of this: a thread that uses only the blocking calls, one for each serial line and one for each TCP server.

## When a call can wait

| Call | Waits |
|---|---|
| A request such as `omb_read_holding_registers()` | For the reply, within the time limits of the client's settings |
| `omb_server_run()` | Until there is something to do, for at most the time that you give |
| Every other call of a client or server and its connection, also `omb_client_step()`, `omb_server_step()` and the calls that open and close | Never, with the three exceptions below |

Closing a serial port discards what is not sent yet, so that it does not wait for it. This is not verified with every Linux driver.

### Exception 1: the lookup of a host name

`omb_tcp_client_init()` waits for the name server if you give it a name. On Linux, the system sets the limit. On Zephyr, it is about 5 s. The lookup happens only there and only once: a new connection uses the addresses that were found.

**To avoid it,** give the address in numbers, or call `omb_tcp_client_init()` before your event loop starts.

### Exception 2: TCP on Zephyr without a free network buffer

When Zephyr's own network has no free buffer, it waits for one, although the library asked it not to. So a call that otherwise never waits can wait when it opens or closes a connection, sends or receives.

- **Limit:** each wait takes about `CONFIG_NET_TCP_PKT_ALLOC_TIMEOUT`. The default is 100 ms, and the shortest is 10 ms.
- **The waits add up:** one step serves all connections of a server, and each can wait. So a step of a server with many clients can need much longer. The same holds for a client that tries several addresses.
- **What to do:** set the option to 10, as the examples do, and give the network enough buffers (`CONFIG_NET_BUF_TX_COUNT`, `CONFIG_NET_PKT_TX_COUNT`).
- **If no buffer comes:** a send is tried again until the time limit of the request or reply. A connection that cannot be opened for this reason fails with `OMB_ERROR_SYSTEM` and `ENOBUFS`.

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
enum omb_result run(struct omb_client *client, struct omb_tcp *tcp,
		    const struct omb_request *request)
{
	enum omb_result result = omb_client_start(client, request);

	if (result != OMB_OK) {
		return result;
	}
	while ((result = omb_client_step(client)) == OMB_PENDING) {
		omb_pollfd entries[1];
		size_t count = omb_tcp_poll_entries(tcp, entries, 1);

		poll(entries, count,
		     omb_poll_timeout(&tcp->transport, omb_client_deadline(client)));
	}
	return result;
}
```

[`examples/event_loop`](../examples/event_loop/linux.c) is a client that shares one `poll()` with a timer and the standard input of its program, and [`examples/own_data_server`](../examples/own_data_server/linux.c) is a server that shares it with other work. The code above is for Linux. On Zephyr, call `zsock_poll()` in place of `poll()`; `omb_pollfd` is the right type for both.

- **Server:** use `omb_server_step()` with `omb_tcp_poll_entries()` and `omb_server_deadline()`. The array for `poll()` needs as many entries as `omb_tcp_server_init()` got. The deadline is often `OMB_NEVER`, when only a client can give the server something to do. A step of the server never returns `OMB_PENDING`: step again after each `poll()`.
- **Serial line:** use `omb_serial_poll_entries()` with a `struct pollfd` in place of `omb_tcp_poll_entries()`. Always step at the deadline: for a slave on Linux, it is never `OMB_NEVER`, and with `OMB_SERIAL_RTS` the port holds the line until you do.
- **Serial line on Zephyr:** the call needs `CONFIG_OMNIMODBUS_SERIAL_POLL` and takes a `struct zsock_pollfd`. [Zephyr](zephyr.md#serial-line) has the options that go with it.
- Get the entries again after each step, because they change.
- **Several clients, servers and times of your own:** give the earliest of all to `omb_poll_timeout()`. The times are on the clock `now_us()` of the transport, which is the same for all transports of the library on one system.

## Stop a server

`omb_server_run()` returns after `wait_ms` at the latest. So set a flag, and look at it before each call:

```c
#include <omnimodbus/server.h>
#include <signal.h>

static volatile sig_atomic_t stop;

static void on_signal(int number)
{
	(void)number;
	stop = 1;
}

/* Serves until SIGINT or SIGTERM comes, or until the server fails. */
enum omb_result serve(struct omb_server *server)
{
	const struct sigaction action = {.sa_handler = on_signal};
	enum omb_result result = OMB_OK;

	sigaction(SIGINT, &action, NULL);
	sigaction(SIGTERM, &action, NULL);
	while (result == OMB_OK && stop == 0) {
		result = omb_server_run(server, 200);
	}
	omb_server_close(server);
	return result;
}
```

- **From a signal handler on Linux:** a handler that runs during the wait also ends the wait, so the loop nearly always stops at once. If the signal comes just before the wait, or another thread of the program handles it, it takes up to `wait_ms`.
- **From another thread, also on Zephyr:** use an atomic flag, such as `atomic_t` on Zephyr. The loop stops after at most `wait_ms`. A shorter time stops sooner and wakes the thread more often.
- **Always at once:** use your own event loop, and add a descriptor of your own to the entries: a pipe or `eventfd()` on Linux, `zvfs_eventfd()` on Zephyr. The other thread writes to it; on Linux, a signal handler may do that, too.
- **Close the server in its own thread,** after the loop. Another thread or a signal handler must not call `omb_server_close()`.

A blocking request of a client does not end with a signal. It ends within the [time limits](errors.md#time-limits) of the client.

## Threads

The library has no global or static variables that change. You can use any number of clients, servers and connections at the same time, in any threads, without a lock, as long as each call has its own buffers and decoder. One `struct omb_client` or `struct omb_server`, with its `struct omb_tcp` or `struct omb_serial`, belongs to one thread at a time.

The library takes no lock, so your code protects what threads share:

- **A decoder or buffer** used by several threads needs a lock.
- **The data behind the [callbacks](server.md#your-own-data-functions)**, also the arrays of the ready-made tables, needs a lock when anything else uses it. Hold it during a whole request, not in each callback, because codes 22 and 23 read and write in several callbacks. With `server.h`, take it in `begin` and release it in `end`, both in the settings. Otherwise hold it during the whole `omb_pdu_answer()` call. A request never waits, unless your callbacks do.
