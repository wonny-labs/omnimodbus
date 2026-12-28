/*
 * Copyright 2026 The omnimodbus authors
 * SPDX-License-Identifier: Apache-2.0
 *
 * A gateway for the command line: a TCP server that passes each request on to the device with the
 * same unit on a serial line (RTU), and returns its answer. main() and what is above it have the
 * whole use of the library; below it is only the command line.
 *
 *   - One request at a time: while one waits for the serial line, all TCP clients wait. Give the
 *     clients time limits that are long enough for that. A request whose client has given up can
 *     still go to the device.
 *   - Function codes 1 to 6, 15 and 16 are forwarded. The callbacks do not see the code, so a write
 *     of one value always reaches the device as code 5 or 6, also when the client sent 15 or 16.
 *   - Codes 22 and 23 reach the device as separate reads and writes (codes 3, 6 and 16), so they
 *     are not one step on the device. Code 23 reads twice: a register that a read clears loses its
 *     value, and if the second read is refused, the write stays.
 *   - No other code is forwarded, such as 7, 8, 17 or 43: the client gets exception 1.
 *   - Broadcasts (unit 0) are not forwarded, because no device would confirm them.
 *   - When the serial port is lost, for example an adapter is unplugged, the next request gets
 *     exception 11 and the program ends with code 1. Something else has to start it again.
 */
#define _POSIX_C_SOURCE 200809L

#include <errno.h>
#include <omnimodbus.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#define CLIENTS 4U /* how many can be connected at the same time */
/* How long to wait for the reply of a device, after the request left. Longer than the slowest one needs, because a late reply can pass
 * for the next one. The time limit of the TCP clients must be longer than this plus the
 * time of both frames on the line, or they give up before they get the answer. */
#define REPLY_MS 500U

struct arguments {
	const char *address;
	uint16_t port;
	const char *device;
	struct omb_serial_settings line;
};

static bool get_arguments(int argc, char **argv, struct arguments *arguments);
static int print_usage(const char *program);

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

/* The callbacks of the TCP server. Their context is the client on the serial line. */

static enum omb_result read_bits(const struct omb_access *access, enum omb_table table,
				 uint16_t address, uint16_t quantity, uint8_t *bits)
{
	return answer(table == OMB_COILS ? omb_read_coils(access->context, access->unit, address,
							  quantity, bits)
					 : omb_read_discrete_inputs(access->context, access->unit,
								    address, quantity, bits));
}

static enum omb_result read_registers(const struct omb_access *access, enum omb_table table,
				      uint16_t address, uint16_t quantity, uint16_t *registers)
{
	return answer(table == OMB_HOLDING_REGISTERS
			      ? omb_read_holding_registers(access->context, access->unit, address,
							   quantity, registers)
			      : omb_read_input_registers(access->context, access->unit, address,
							 quantity, registers));
}

static enum omb_result write_coils(const struct omb_access *access, uint16_t address,
				   uint16_t quantity, const uint8_t *bits)
{
	if (access->unit == OMB_RTU_BROADCAST) {
		return OMB_GATEWAY_PATH_UNAVAILABLE;
	}
	return answer(quantity == 1U ? omb_write_coil(access->context, access->unit, address,
						      omb_get_bit(bits, 0))
				     : omb_write_coils(access->context, access->unit, address,
						       quantity, bits));
}

static enum omb_result write_registers(const struct omb_access *access, uint16_t address,
				       uint16_t quantity, const uint16_t *registers)
{
	if (access->unit == OMB_RTU_BROADCAST) {
		return OMB_GATEWAY_PATH_UNAVAILABLE;
	}
	return answer(quantity == 1U ? omb_write_register(access->context, access->unit, address,
							  registers[0])
				     : omb_write_registers(access->context, access->unit, address,
							   quantity, registers));
}

static const struct omb_server_callbacks callbacks = {
	.read_bits = read_bits,
	.read_registers = read_registers,
	.write_coils = write_coils,
	.write_registers = write_registers,
};

static int print_error(const char *name, enum omb_result result,
		       const struct omb_transport *transport)
{
	fprintf(stderr, "%s: %s\n", name,
		result == OMB_ERROR_SYSTEM ? strerror(transport->system_error)
					   : omb_result_text(result));
	return 1;
}

int main(int argc, char **argv)
{
	static struct omb_server_connection connections[CLIENTS];
	static omb_pollfd entries[CLIENTS + 1U]; /* and one for listening */
	const struct omb_client_settings line_settings = {.reply_ms = REPLY_MS};
	struct omb_serial serial;
	struct omb_client line = {0};
	const struct omb_server_settings settings = {
		.callbacks = &callbacks,
		.context = &line,
		.connections = connections,
		.connection_count = CLIENTS,
	};
	struct omb_tcp tcp;
	struct omb_server server = {0};
	struct arguments arguments;
	enum omb_result result;

	/* 1. Store the serial port and the address on which the server listens. */
	if (!get_arguments(argc, argv, &arguments) ||
	    omb_serial_linux_init(&serial, arguments.device, &arguments.line) != OMB_OK) {
		return print_usage(argv[0]);
	}
	result = omb_tcp_server_init(&tcp, arguments.address, arguments.port, entries,
				     CLIENTS + 1U);
	if (result == OMB_ERROR_ARGUMENT) {
		return print_usage(argv[0]);
	}
	/* 2. Open the serial port, and then listen. */
	if (result == OMB_OK) {
		result = omb_client_open(&line, &serial.transport, &line_settings);
		if (result != OMB_OK) {
			return print_error(arguments.device, result, &serial.transport);
		}
		result = omb_server_open(&server, &tcp.transport, &settings);
	}
	if (result == OMB_OK) {
		printf("listening on %s port %u; Ctrl-C ends it\n", arguments.address,
		       (unsigned int)omb_tcp_port(&tcp));
		(void)fflush(stdout);
	}
	/* 3. Serve the clients. A request that finds the serial port broken closes it. */
	while (result == OMB_OK && omb_client_is_connected(&line)) {
		result = omb_server_run(&server, 1000);
	}
	/* 4. The server or the serial port has failed. */
	if (result == OMB_OK) {
		fprintf(stderr, "%s: the serial port is lost\n", arguments.device);
	} else {
		(void)print_error(arguments.address, result, &tcp.transport);
	}
	omb_server_close(&server);
	omb_client_close(&line);
	return 1;
}

/* The rest is only the command line. */

static int print_usage(const char *program)
{
	fprintf(stderr,
		"usage: %s [-p port] [-b baud] [-P even|odd|none] [-s stop bits] address device\n"
		"Forwards Modbus TCP requests to the devices on a serial line, until it is interrupted.\n"
		"The address is the IPv4 or IPv6 address on which it listens: 127.0.0.1 for clients on\n"
		"this computer only, 0.0.0.0 for all networks of this computer. Modbus has no login, so\n"
		"everyone on these networks can then change the values of the devices.\n"
		"Defaults: port 502, which often needs a special right; 19200 baud, even parity, 1 stop\n"
		"bit. With port 0, the system chooses.\n",
		program);
	return 2;
}

/* Reads a decimal number; false when it is none, or not in the range. */
static bool get_number(const char *text, unsigned long min, unsigned long max,
		       unsigned long *number)
{
	char *end;

	/* strtoul() also takes a sign and spaces. */
	if (text[0] < '0' || text[0] > '9') {
		return false;
	}
	errno = 0;
	*number = strtoul(text, &end, 10);
	return errno == 0 && *end == '\0' && *number >= min && *number <= max;
}

static bool get_parity(const char *text, enum omb_parity *parity)
{
	if (strcmp(text, "even") == 0) {
		*parity = OMB_PARITY_EVEN;
	} else if (strcmp(text, "odd") == 0) {
		*parity = OMB_PARITY_ODD;
	} else if (strcmp(text, "none") == 0) {
		*parity = OMB_PARITY_NONE;
	} else {
		return false;
	}
	return true;
}

static bool get_arguments(int argc, char **argv, struct arguments *arguments)
{
	unsigned long number = 0UL;
	bool good = true;
	int option;

	/* The line is an RS-232 port or an RS-485 adapter that switches by itself. For others, set
	 * mode of struct omb_serial_settings. */
	*arguments = (struct arguments){.port = OMB_TCP_PORT};
	while (good && (option = getopt(argc, argv, "p:b:P:s:")) != -1) {
		if (option == 'P') {
			good = get_parity(optarg, &arguments->line.parity);
		} else if (option == 'p' && (good = get_number(optarg, 0, UINT16_MAX, &number))) {
			arguments->port = (uint16_t)number;
		} else if (option == 'b' && (good = get_number(optarg, 1, UINT32_MAX, &number))) {
			arguments->line.baud = (uint32_t)number;
		} else if (option == 's' && (good = get_number(optarg, 1, 2, &number))) {
			arguments->line.stop_bits = (uint8_t)number;
		} else {
			good = false;
		}
	}
	if (!good || argc - optind != 2) {
		return false;
	}
	arguments->address = argv[optind];
	arguments->device = argv[optind + 1];
	return true;
}
