/*
 * Copyright 2026 The omnimodbus authors
 * SPDX-License-Identifier: Apache-2.0
 *
 * QUA-7: every header works in C++ (also C++11), and its functions link. all_headers.h includes each
 * file of include/omnimodbus; CMake writes it, so that no new header is forgotten.
 */
#include "all_headers.h"
#include "check.h"

static void the_functions_link_from_cpp()
{
	omnimodbus_tcp_decoder decoder = omnimodbus_tcp_decoder();

	CHECK(omnimodbus_tcp_decoder_missing(&decoder) > 0U);
	CHECK_BYTES(omnimodbus_result_text(OMNIMODBUS_OK), "success", 8);
	CHECK(omnimodbus_table_callbacks.read_registers != NULL);
}

#ifdef OMNIMODBUS_TCP_H_
static void a_client_talks_to_a_server_in_cpp()
{
	uint16_t registers[2] = {11, 22};
	uint16_t values[2] = {0, 0};
	omnimodbus_tables tables = omnimodbus_tables();
	omnimodbus_server_connection connections[1];
	omnimodbus_pollfd entries[2];
	omnimodbus_server_settings settings = omnimodbus_server_settings();
	omnimodbus_tcp server_tcp;
	omnimodbus_tcp client_tcp;
	omnimodbus_server server = omnimodbus_server();
	omnimodbus_client client = omnimodbus_client();
	omnimodbus_request request = omnimodbus_request();
	omnimodbus_result result;

	tables.holding_registers.registers = registers;
	tables.holding_registers.count = 2;
	settings.callbacks = &omnimodbus_table_callbacks;
	settings.context = &tables;
	settings.connections = connections;
	settings.connection_count = 1;
	CHECK_INT(omnimodbus_tcp_server(&server_tcp, "127.0.0.1", 0, entries, 2), OMNIMODBUS_OK);
	CHECK_INT(omnimodbus_server_open(&server, &server_tcp.transport, &settings), OMNIMODBUS_OK);
	CHECK_INT(omnimodbus_tcp_client(&client_tcp, "127.0.0.1", omnimodbus_tcp_port(&server_tcp)),
		  OMNIMODBUS_OK);
	CHECK_INT(omnimodbus_client_open(&client, &client_tcp.transport, NULL), OMNIMODBUS_OK);
	request.unit = OMNIMODBUS_UNIT_TCP;
	request.function = OMNIMODBUS_READ_HOLDING_REGISTERS;
	request.quantity = 2;
	request.registers = values;
	CHECK_INT(omnimodbus_client_start(&client, &request), OMNIMODBUS_OK);
	while ((result = omnimodbus_client_step(&client)) == OMNIMODBUS_PENDING) {
		CHECK_INT(omnimodbus_server_run(&server, 1), OMNIMODBUS_OK);
	}
	CHECK_INT(result, OMNIMODBUS_OK);
	CHECK_INT(values[0], 11);
	CHECK_INT(values[1], 22);
	omnimodbus_client_close(&client);
	omnimodbus_server_close(&server);
}
#endif

int main()
{
	RUN(the_functions_link_from_cpp);
#ifdef OMNIMODBUS_TCP_H_
	RUN(a_client_talks_to_a_server_in_cpp);
#endif
	return check_result();
}
