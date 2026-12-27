# Handle errors

For a developer whose client or master must go on when a device is slow, away or refuses a request. This page says what a result means, whether a write was carried out, and how to connect again. If something does not work at all, start with [Troubleshooting](#troubleshooting). For a server, see [Failures](server.md#failures).

[`examples/monitor`](../examples/monitor/linux.c) reads a device once a second and applies this page.

## Troubleshooting

| What you see | Likely cause | What to do |
|---|---|---|
| `OMB_ERROR_TIMEOUT` on TCP | The device does not answer, or needs longer than the time limit | Check the address and the unit, then the [time limits](#time-limits) |
| `OMB_ERROR_TIMEOUT` on every request of a serial line | The unit or the baud rate is wrong, or nothing switches an RS-485 transceiver | Compare the unit and the [line settings](serial-line.md#master) with the device, then check [the serial mode](serial-line.md#the-serial-mode) |
| `OMB_ERROR_TIMEOUT` on a simulated serial line | The line passes bytes on faster than the baud rate | Set [`ignores_baud`](serial-line.md#master) |
| Connection refused: `OMB_ERROR_SYSTEM`, and `system_error` is `ECONNREFUSED` | Nobody listens at this address and port | Start the server. Check the port, 502 unless you chose another, and the address: a server listens only where [it was told to](server.md#address-and-port) |
| Serial port busy: `system_error` is `EBUSY` (Linux) | Another program has reserved the port, or a killed one left a pseudo terminal reserved | End the other program, or close the other end of the pseudo terminal; see [one program for each port](serial-line.md#master) |
| TCP port busy: `omb_server_open()` returns `OMB_ERROR_SYSTEM` | `system_error` is `EADDRINUSE`: another program uses the port. `EACCES`: the port is below 1024 and the program has no right to it | Choose another port, or end the other program |
| Register off by one: the values are those of the neighbour, or the last one of a table gives exception 2 | The manual numbers the registers from 1, or as 40001 and up; the library counts [from 0](client.md#read-and-write) | Take 1 from the number, or 40001 from a number of that kind |
| `OMB_ERROR_NOT_SUPPORTED` when a serial port opens, or with `reconnect` on each request | The driver cannot do what `mode` or another line setting asks for | If the adapter switches by itself, use `OMB_SERIAL_NORMAL`. A pseudo terminal of Linux has no parity: use `OMB_PARITY_NONE`. [other modes](serial-line.md#the-serial-mode) |

With `reconnect`, `omb_client_open()` returns `OMB_OK` although the port or connection fails, and each request reports the failure. A [trace](#look-at-the-frames) shows what was sent and received.

## What the result says

Every request returns an `enum omb_result`, and so do `omb_tcp_client_init()` and `omb_client_open()`. `omb_result_text()` has a text for it. Before you send a write again, read [Was the write carried out?](#was-the-write-carried-out)

| Result | Meaning | What to do |
|---|---|---|
| `OMB_OK` | Done | – |
| 1 to 3: `OMB_ILLEGAL_FUNCTION`, `OMB_ILLEGAL_DATA_ADDRESS`, `OMB_ILLEGAL_DATA_VALUE` | The device refuses the request | Compare the request with the manual of the device. The same request usually fails again |
| 4: `OMB_SERVER_DEVICE_FAILURE` | The device failed while it worked on the request. It may have carried out a part of a write | Read the value back before you send a write again |
| 5: `OMB_ACKNOWLEDGE` | The server is still working on the request | Do not send a write again. Read the value back later |
| 0x0B: `OMB_GATEWAY_TARGET_FAILED` | A gateway got no reply from the device. The device may have carried out a write all the same | Read the value back before you send a write again |
| 6: `OMB_SERVER_DEVICE_BUSY`, 8: `OMB_MEMORY_PARITY_ERROR`, 0x0A: `OMB_GATEWAY_PATH_UNAVAILABLE` | The device or a gateway cannot carry out the request now | Try again later |
| Any other from 7 to 0xFF | The specification does not define this code. Only the manual of the device says what it means | Look there, and read the value back before you send a write again |
| `OMB_ERROR_ARGUMENT`, `OMB_ERROR_BUSY` | The call is wrong, and nothing was sent | Correct the program |
| `OMB_ERROR_NOT_OPEN` | The client is not open, and nothing was sent: it was never opened, `omb_client_open()` failed, or the program closed it | Open it, and check the result of `omb_client_open()` |
| `OMB_ERROR_ALREADY_OPEN` | From `omb_client_open()`: this client is open already, or the transport serves another one. Also when the client was not set to zero before its first open | Close the client first, or start with `struct omb_client client = {0}` |
| `OMB_ERROR_TIMEOUT` | No reply in time, or no connection | Go on with the next call. If the connection was closed, that call says so. On a serial line, a late reply can pass for the reply to the next request, so [`reply_ms`](#time-limits) must be long enough |
| `OMB_ERROR_CLOSED` | There is no connection any more | [Connect again](#connect-again) |
| `OMB_ERROR_SYSTEM` | A call of the system failed, for example because nobody listens | Read the `errno` value in `tcp.transport.system_error`, or `serial.transport.system_error`; then connect again |
| `OMB_ERROR_NOT_SUPPORTED` | The driver of the serial port cannot do what the settings ask for | Change the [settings of the line](serial-line.md#master) |
| `OMB_ERROR_CHECKSUM`, `OMB_ERROR_LINE` | Serial line: the reply is damaged | Try again. If it happens often, check the settings of the line, the wiring and `local_echo` |
| `OMB_ERROR_HOST` | `omb_tcp_client_init()` did not find the host name | Check the name and the name server, or give the address in numbers. On Zephyr, a name needs [`CONFIG_DNS_RESOLVER`](zephyr.md#tcp) |
| Any other | The reply is wrong | Try again. If it happens always, look at the frames with a [trace](#look-at-the-frames) |

The [API reference](api.md#results) lists all results.

## Was the write carried out?

**An error does not tell,** because the reply may have been lost.

- **Not carried out:** after `OMB_ERROR_ARGUMENT`, `OMB_ERROR_NOT_OPEN`, `OMB_ERROR_BUSY`, and the exceptions 1, 2, 3, 6, 8 and 0x0A.
- **Still being carried out:** after exception 5. Read the value back later.
- **In all other cases,** also after any other exception, read the value back before you decide.

So the client repeats no request unless you set `retries`. Set it only if a write that is carried out twice does no harm, or for a client that only reads.

## Time limits

Set them in `struct omb_client_settings`; 0 means the default.

| Setting | Default | Choose it |
|---|---|---|
| `connect_ms` | 5 s | Shorter, if the program must notice soon that a device is away |
| `reply_ms` | 1 s | Longer than the slowest device needs. This matters most on a [serial line](serial-line.md#master) |
| `whole_reply_ms` | 5 s | Rarely needed: from the first to the last byte of a TCP reply |

On TCP, a reply that comes after its time does no harm: the client drops it.

**A host name with several addresses** has one `connect_ms` for all of them, up to four. If an address refuses the connection, the client tries the next one at once. If an address does not answer, it uses up the time, and the request ends with `OMB_ERROR_TIMEOUT`. The next attempt then begins with the next address. So try again after a time-out: with `reconnect`, by the next request; otherwise close the client and open it again.

## Connect again

Without a setting, the client stays closed after its connection is lost. `omb_client_is_connected()` tells after a failed request whether that is so. Close the client and open it again. If `omb_client_open()` fails, the client is closed: wait a moment and open it once more.

Or set `reconnect`. Then each request that finds the connection closed tries once to connect. The library never tries by itself between two requests, so your program sets the pace: wait a moment before the next request if one fails. A request to a device that is away can then take the time of `connect_ms`.

With `reconnect`, `omb_client_open()` returns `OMB_OK` also for an error that lasts, such as a wrong name of a serial port. Each request then reports it, so look at the result of the first one.

```c
const struct omb_client_settings settings = {
	.connect_ms = 2000,
	.reply_ms = 500,
	.reconnect = true,
};
```

Give the settings to `omb_client_open()`.

## Look at the frames

Set `trace` in the settings of a client or server to a function of yours. It gets each frame that is sent, received or dropped, and for a dropped one the reason. Without it, the library writes nothing anywhere. The example shows the frames with `-v`:

```text
sent     00 01 00 00 00 06 ff 04 00 00 00 02
received 00 01 00 00 00 07 ff 04 04 41 a0 00 00
```

The function must not call the same client or server. The bytes are valid only during the call.
