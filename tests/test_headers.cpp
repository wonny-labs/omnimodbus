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
	omb_tcp_decoder decoder = omb_tcp_decoder();

	CHECK(omb_tcp_decoder_missing(&decoder) > 0U);
	CHECK_BYTES(omb_result_text(OMB_OK), "success", 8);
	CHECK(omb_table_callbacks.read_registers != NULL);
}

#ifdef OMB_TCP_H_
static void a_client_talks_to_a_server_in_cpp()
{
	uint16_t registers[2] = {11, 22};
	uint16_t values[2] = {0, 0};
	omb_tables tables = omb_tables();
	omb_server_connection connections[1];
	omb_pollfd entries[2];
	omb_server_settings settings = omb_server_settings();
	omb_tcp server_tcp;
	omb_tcp client_tcp;
	omb_server server = omb_server();
	omb_client client = omb_client();
	omb_request request = omb_request();
	omb_result result;

	tables.holding_registers.registers = registers;
	tables.holding_registers.count = 2;
	settings.callbacks = &omb_table_callbacks;
	settings.context = &tables;
	settings.connections = connections;
	settings.connection_count = 1;
	CHECK_INT(omb_tcp_server_init(&server_tcp, "127.0.0.1", 0, entries, 2), OMB_OK);
	CHECK_INT(omb_server_open(&server, &server_tcp.transport, &settings), OMB_OK);
	CHECK_INT(omb_tcp_client_init(&client_tcp, "127.0.0.1", omb_tcp_port(&server_tcp)),
		  OMB_OK);
	CHECK_INT(omb_client_open(&client, &client_tcp.transport, NULL), OMB_OK);
	request.unit = OMB_UNIT_TCP;
	request.function = OMB_READ_HOLDING_REGISTERS;
	request.quantity = 2;
	request.registers = values;
	CHECK_INT(omb_client_start(&client, &request), OMB_OK);
	while ((result = omb_client_step(&client)) == OMB_PENDING) {
		CHECK_INT(omb_server_run(&server, 1), OMB_OK);
	}
	CHECK_INT(result, OMB_OK);
	CHECK_INT(values[0], 11);
	CHECK_INT(values[1], 22);
	omb_client_close(&client);
	omb_server_close(&server);
}
#endif

int main()
{
	RUN(the_functions_link_from_cpp);
#ifdef OMB_TCP_H_
	RUN(a_client_talks_to_a_server_in_cpp);
#endif
	return check_result();
}
