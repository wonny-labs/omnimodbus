# Write a client

For a developer whose program reads or writes the data of a Modbus device. This page is about TCP. The master of a serial line is the same client with the same calls; [Use a serial line](serial-line.md) has what differs.

**Modbus has no login and no encryption.** Use a client only on a protected network; [Security](../SECURITY.md) says more.

The [first program](../README.md#your-first-program) of the README is a whole client. It has these steps:

1. `omb_tcp_client_init()` stores the address of the device.
2. `omb_client_open()` starts to connect and does not wait. It reports only what fails at once; if the connection fails later, the first request reports that. So check both results. With the setting [`reconnect`](errors.md#connect-again), it returns `OMB_OK` also for an error that lasts, and only the requests report it.
3. One call for each request. Make as many as you like.
4. `omb_client_close()` closes the connection.

**Do not copy or move `struct omb_tcp` or `struct omb_client` after step 1.** The library keeps pointers to them, also from one to the other. So do not return them from a function, and do not put them in an array that grows. Declare them where they stay, and give your functions pointers to them. Set `struct omb_client` to zero before the first open, as with `= {0}`.

[Add OmniModbus to a build](build.md) comes before that.

## Address and unit

- **Address:** a host name or an address in numbers. Only a name needs a lookup, and [the lookup waits](event-loop.md#exception-1-the-lookup-of-a-host-name). A name can have several addresses, see [Time limits](errors.md#time-limits).
- **Unit:** the address of a device, also called slave ID. Use `OMB_UNIT_TCP` for a device that is connected directly by TCP, and the unit of the device behind a gateway.
- **Several devices:** use one client for each connection. Units behind the same gateway can share one client, because the unit is an argument of each call.

## Read and write

A device has four tables. Its manual says which data are at which address.

| Table | Read | Write |
|---|---|---|
| Coils: single bits | `omb_read_coils()` | `omb_write_coil()`, `omb_write_coils()` |
| Discrete inputs: single bits | `omb_read_discrete_inputs()` | – |
| Holding registers: 16 bits | `omb_read_holding_registers()` | `omb_write_register()`, `omb_write_registers()` |
| Input registers: 16 bits | `omb_read_input_registers()` | – |

[`examples/requests`](../examples/requests/linux.c) uses each of these calls once, and those of the sections below.

To write several holding registers in one request, give the first address, the quantity and the values. This function writes 11, 22 and 33 to the registers 10, 11 and 12, with a client that is open:

```c
#include <omnimodbus.h>

enum omb_result write_three(struct omb_client *client)
{
	const uint16_t values[3] = {11, 22, 33};

	return omb_write_registers(client, OMB_UNIT_TCP, 10, 3, values);
}
```

The [API reference](api.md#clienth) has the signatures of all request calls.

- **Addresses start at 0.** Many manuals number the registers from 1, or as 40001 and up for holding registers. The first one then has address 0.
- **Limits:** one request reads up to 125 registers or 2000 bits, and writes up to 123 registers or 1968 bits. The [API reference](api.md#pduh) has the names of these limits.
- **Bits are packed,** eight to a byte. Give an array of `OMB_BITS_TO_BYTES(count)` bytes, and use `omb_get_bit()` and `omb_set_bit()`.
- **Several values that belong together:** read or write them with one call. Between two calls, the device can change them.

## Change a part of a register

`omb_mask_write_register()` changes single bits of a register in one request. A read and a write by your program could undo what somebody else writes in between. `omb_write_read_registers()` writes some registers and then reads some, also in one request. Many devices offer neither; the result is then `OMB_ILLEGAL_FUNCTION`.

## Numbers of more than one register

Modbus has only registers of 16 bits. A device with a larger number chooses the order of its bytes, and its manual names that order. For a `float` that starts with the low register:

```c
#include <omnimodbus/convert.h>

float temperature(const uint16_t registers[2])
{
	return omb_get_float(registers, OMB_ORDER_CDAB);
}
```

There are the same calls for 32-bit and 64-bit integers. If the manual does not name the order, read a value that you know and try the four orders.

## Other function codes

- `omb_report_server_id()` asks a device what it is (code 17). What the bytes mean depends on the device.
- `omb_raw_request()` sends any other request PDU. The PDU (protocol data unit) is the function code and its data, without address and checksum. The library checks only the function code of the reply; you check the data.

## Next

- [Handle errors](errors.md): time limits, lost connections, and whether a write was carried out.
- [Your own event loop](event-loop.md#your-own-event-loop), if the program must not wait.
