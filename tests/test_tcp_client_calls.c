/*
 * Copyright 2026 The omnimodbus authors
 * SPDX-License-Identifier: Apache-2.0
 *
 * The client calls on a simulated TCP connection: what they send, and what they make of a reply.
 * The byte vectors are our own, in the formats of "MODBUS Application Protocol Specification
 * V1.1b3" (APS) and of "MODBUS Messaging on TCP/IP Implementation Guide V1.0b" (MTG 3.1.3).
 */
#include "check.h"
#include "sim_transport.h"
#include <omnimodbus/client.h>

#define UNIT 0x2AU

static struct sim sim;
static struct omb_client client;

/* The PDU that the peer answers with. It takes the header from the request. */
static uint8_t reply_pdu[OMB_PDU_MAX];
static size_t reply_pdu_length;

static void answer(struct sim *peer, const uint8_t *frame, size_t length)
{
	uint8_t reply[OMB_TCP_FRAME_MAX];

	CHECK(length > OMB_TCP_HEADER_LENGTH);
	memcpy(&reply[OMB_TCP_HEADER_LENGTH], reply_pdu, reply_pdu_length);
	length = omb_tcp_frame_finish(reply, sizeof(reply),
				      (uint16_t)(frame[0] << 8 | frame[1]), frame[6],
				      reply_pdu_length);
	sim_peer_sends(peer, reply, length, 3000U, 0U);
}

static void open_with_reply(const uint8_t *pdu, size_t length)
{
	sim_init(&sim);
	memcpy(reply_pdu, pdu, length);
	reply_pdu_length = length;
	sim.on_request = answer;
	client = (struct omb_client){0};
	CHECK_INT(omb_client_open(&client, &sim.transport, NULL), OMB_OK);
}
#define OPEN_WITH_REPLY(...)                                                                       \
	open_with_reply((const uint8_t[]){__VA_ARGS__}, sizeof((const uint8_t[]){__VA_ARGS__}))

static void check_request(const uint8_t *pdu, size_t length)
{
	const uint8_t *frame = sim.sent;

	CHECK_INT(sim.frames, 1);
	CHECK_INT(sim.sent_count, OMB_TCP_HEADER_LENGTH + length);
	CHECK_INT(frame[2] << 8 | frame[3], 0);
	CHECK_INT(frame[4] << 8 | frame[5], length + 1U);
	CHECK_INT(frame[6], UNIT);
	CHECK_BYTES(&frame[OMB_TCP_HEADER_LENGTH], pdu, length);
	omb_client_close(&client);
}
#define CHECK_REQUEST(...)                                                                         \
	check_request((const uint8_t[]){__VA_ARGS__}, sizeof((const uint8_t[]){__VA_ARGS__}))

/* APS 6.1, 6.2 */
static void reads_bits(void)
{
	uint8_t bits[3] = {0xFF, 0xFF, 0xFF};

	/* The peer sets the unused bits, which the client clears. */
	OPEN_WITH_REPLY(0x01, 0x02, 0x5C, 0xFB);
	CHECK_INT(omb_read_coils(&client, UNIT, 0x0123, 10, bits), OMB_OK);
	CHECK_BYTES(bits, ((const uint8_t[]){0x5C, 0x03, 0xFF}), 3);
	CHECK_REQUEST(0x01, 0x01, 0x23, 0x00, 0x0A);

	OPEN_WITH_REPLY(0x02, 0x01, 0x91);
	CHECK_INT(omb_read_discrete_inputs(&client, UNIT, 0xFFF8, 8, bits), OMB_OK);
	CHECK_INT(bits[0], 0x91);
	CHECK_REQUEST(0x02, 0xFF, 0xF8, 0x00, 0x08);
}

/* APS 6.3, 6.4 */
static void reads_registers(void)
{
	uint16_t registers[3] = {0, 0, 0x7777};

	OPEN_WITH_REPLY(0x03, 0x04, 0x12, 0x34, 0xAB, 0xCD);
	CHECK_INT(omb_read_holding_registers(&client, UNIT, 0x0405, 2, registers),
		  OMB_OK);
	CHECK_INT(registers[0], 0x1234);
	CHECK_INT(registers[1], 0xABCD);
	CHECK_INT(registers[2], 0x7777);
	CHECK_REQUEST(0x03, 0x04, 0x05, 0x00, 0x02);

	OPEN_WITH_REPLY(0x04, 0x02, 0x80, 0x01);
	CHECK_INT(omb_read_input_registers(&client, UNIT, 0x0007, 1, registers),
		  OMB_OK);
	CHECK_INT(registers[0], 0x8001);
	CHECK_REQUEST(0x04, 0x00, 0x07, 0x00, 0x01);
}

/* APS 6.5, 6.6 */
static void writes_one(void)
{
	OPEN_WITH_REPLY(0x05, 0x00, 0x31, 0xFF, 0x00);
	CHECK_INT(omb_write_coil(&client, UNIT, 0x0031, true), OMB_OK);
	CHECK_REQUEST(0x05, 0x00, 0x31, 0xFF, 0x00);

	OPEN_WITH_REPLY(0x05, 0x00, 0x31, 0x00, 0x00);
	CHECK_INT(omb_write_coil(&client, UNIT, 0x0031, false), OMB_OK);
	CHECK_REQUEST(0x05, 0x00, 0x31, 0x00, 0x00);

	OPEN_WITH_REPLY(0x06, 0x02, 0x10, 0xBE, 0x0F);
	CHECK_INT(omb_write_register(&client, UNIT, 0x0210, 0xBE0F), OMB_OK);
	CHECK_REQUEST(0x06, 0x02, 0x10, 0xBE, 0x0F);
}

/* APS 6.11, 6.12 */
static void writes_several(void)
{
	static const uint8_t bits[] = {0xA5, 0xFE};
	static const uint16_t registers[] = {0x0102, 0xF0E0};

	OPEN_WITH_REPLY(0x0F, 0x00, 0x09, 0x00, 0x0B);
	CHECK_INT(omb_write_coils(&client, UNIT, 9, 11, bits), OMB_OK);
	CHECK_REQUEST(0x0F, 0x00, 0x09, 0x00, 0x0B, 0x02, 0xA5, 0x06);

	OPEN_WITH_REPLY(0x10, 0x01, 0x00, 0x00, 0x02);
	CHECK_INT(omb_write_registers(&client, UNIT, 0x0100, 2, registers), OMB_OK);
	CHECK_REQUEST(0x10, 0x01, 0x00, 0x00, 0x02, 0x04, 0x01, 0x02, 0xF0, 0xE0);
}

/* APS 6.13 */
static void reports_the_server_id(void)
{
	uint8_t data[OMB_PDU_MAX];
	size_t length = 0U;

	OPEN_WITH_REPLY(0x11, 0x03, 0x42, 0xFF, 0x31);
	CHECK_INT(omb_report_server_id(&client, UNIT, data, sizeof(data), &length),
		  OMB_OK);
	CHECK_INT(length, 3);
	CHECK_BYTES(data, ((const uint8_t[]){0x42, 0xFF, 0x31}), 3);
	CHECK_REQUEST(0x11);
}

/* APS 6.16, 6.17 */
static void writes_with_a_mask_and_writes_with_a_read(void)
{
	static const uint16_t written[] = {0x1122};
	uint16_t registers[2] = {0};

	OPEN_WITH_REPLY(0x16, 0x00, 0x04, 0xF0, 0xFF, 0x0A, 0x00);
	CHECK_INT(omb_mask_write_register(&client, UNIT, 4, 0xF0FF, 0x0A00), OMB_OK);
	CHECK_REQUEST(0x16, 0x00, 0x04, 0xF0, 0xFF, 0x0A, 0x00);

	OPEN_WITH_REPLY(0x17, 0x04, 0x55, 0x66, 0x77, 0x88);
	CHECK_INT(omb_write_read_registers(&client, UNIT, 0x0020, 1, written, 0x0030, 2,
					   registers),
		  OMB_OK);
	CHECK_INT(registers[0], 0x5566);
	CHECK_INT(registers[1], 0x7788);
	CHECK_REQUEST(0x17, 0x00, 0x30, 0x00, 0x02, 0x00, 0x20, 0x00, 0x01, 0x02, 0x11, 0x22);
}

static void sends_a_raw_request(void)
{
	uint8_t reply[OMB_PDU_MAX];
	size_t length = 0U;

	OPEN_WITH_REPLY(0x41, 0x09, 0x08, 0x07);
	CHECK_INT(omb_raw_request(&client, UNIT, (const uint8_t[]){0x41, 0xEE}, 2, reply,
				  sizeof(reply), &length),
		  OMB_OK);
	CHECK_INT(length, 4);
	CHECK_BYTES(reply, ((const uint8_t[]){0x41, 0x09, 0x08, 0x07}), 4);
	CHECK_REQUEST(0x41, 0xEE);
}

static void the_largest_messages_fit(void)
{
	uint8_t request[OMB_PDU_MAX] = {0x64};
	uint8_t reply[OMB_PDU_MAX] = {0};
	size_t length = 0U;

	memset(&request[1], 0x5A, sizeof(request) - 1U);
	open_with_reply(request, sizeof(request));
	CHECK_INT(omb_raw_request(&client, UNIT, request, sizeof(request), reply,
				  sizeof(reply), &length),
		  OMB_OK);
	CHECK_INT(length, OMB_PDU_MAX);
	CHECK_BYTES(reply, request, sizeof(request));
	check_request(request, sizeof(request));
}

/* Also the codes that APS 7 does not define. */
static void an_exception_is_the_result(void)
{
	uint16_t value = 0x7777;
	uint8_t reply[OMB_PDU_MAX];
	size_t length;

	for (unsigned int value_of_code = 1U; value_of_code <= 0xFFU; value_of_code++) {
		const uint8_t code = (uint8_t)value_of_code;

		OPEN_WITH_REPLY(0x83, code);
		CHECK_INT(omb_read_holding_registers(&client, UNIT, 0, 1, &value), code);
		CHECK_INT(value, 0x7777);
		omb_client_close(&client);

		OPEN_WITH_REPLY(0xC1, code);
		CHECK_INT(omb_raw_request(&client, UNIT, (const uint8_t[]){0x41}, 1, reply,
					  sizeof(reply), &length),
			  code);
		omb_client_close(&client);
	}
}

static enum omb_result read_one_with_reply(const uint8_t *pdu, size_t length)
{
	uint16_t value = 0x7777;
	enum omb_result result;

	open_with_reply(pdu, length);
	result = omb_read_holding_registers(&client, UNIT, 0, 1, &value);
	CHECK_INT(value, 0x7777);
	CHECK_INT(sim.closes, 0);
	omb_client_close(&client);
	return result;
}

static enum omb_result raw_with_reply(const uint8_t *pdu, size_t length)
{
	static const uint8_t request[] = {0x41};
	uint8_t reply[OMB_PDU_MAX];
	size_t reply_length = 0x7777U;
	enum omb_result result;

	open_with_reply(pdu, length);
	result = omb_raw_request(&client, UNIT, request, 1, reply, sizeof(reply),
				 &reply_length);
	CHECK_INT(reply_length, 0x7777);
	CHECK_INT(sim.closes, 0);
	omb_client_close(&client);
	return result;
}

static void a_wrong_reply_is_an_error_and_the_connection_stays(void)
{
	/* Two registers, not one. */
	CHECK_INT(read_one_with_reply((const uint8_t[]){0x03, 0x04, 0, 1, 0, 2}, 6),
		  OMB_ERROR_MALFORMED);
	CHECK_INT(read_one_with_reply((const uint8_t[]){0x04, 0x02, 0, 1}, 4),
		  OMB_ERROR_FUNCTION_MISMATCH);
	CHECK_INT(raw_with_reply((const uint8_t[]){0x42}, 1), OMB_ERROR_FUNCTION_MISMATCH);
	/* An exception with code 0 would pass for OMB_OK. */
	CHECK_INT(raw_with_reply((const uint8_t[]){0xC1, 0x00}, 2), OMB_ERROR_MALFORMED);
	CHECK_INT(raw_with_reply((const uint8_t[]){0xC1, 0x02, 0x00}, 3),
		  OMB_ERROR_MALFORMED);
	CHECK_INT(raw_with_reply((const uint8_t[]){0xC1}, 1), OMB_ERROR_MALFORMED);
}

/* MTG 4.4.1.3: the connection already names the device, so its unit is not compared. */
static void a_reply_with_another_unit_is_taken(void)
{
	uint16_t value = 0;
	uint8_t frame[] = {0x00, 0x00, 0x00, 0x00, 0x00, 0x05, 0x01, 0x03, 0x02, 0x00, 0x63};
	const struct omb_request request = {
		.unit = UNIT, .function = 3, .quantity = 1, .registers = &value};

	OPEN_WITH_REPLY(0x03);
	sim.on_request = NULL;
	CHECK_INT(omb_client_start(&client, &request), OMB_OK);
	CHECK_INT(omb_client_step(&client), OMB_PENDING);
	frame[0] = sim.sent[0];
	frame[1] = sim.sent[1];
	sim_peer_sends(&sim, frame, sizeof(frame), 0U, 0U);
	CHECK_INT(omb_client_step(&client), OMB_OK);
	CHECK_INT(value, 0x63);
	omb_client_close(&client);
}

static void wrong_arguments_send_nothing(void)
{
	uint8_t bytes[OMB_PDU_MAX] = {0x41};
	uint16_t registers[2] = {0};
	size_t length;
	const uint8_t zero = 0x00;
	const uint8_t exception = 0x81;

	OPEN_WITH_REPLY(0x03);
	CHECK_INT(omb_read_coils(&client, UNIT, 0, 0, bytes), OMB_ERROR_ARGUMENT);
	CHECK_INT(omb_read_coils(&client, UNIT, 0, 1, NULL), OMB_ERROR_ARGUMENT);
	CHECK_INT(omb_read_discrete_inputs(&client, UNIT, 0xFFFF, 2, bytes),
		  OMB_ERROR_ARGUMENT);
	CHECK_INT(omb_read_holding_registers(&client, UNIT, 0, 126, registers),
		  OMB_ERROR_ARGUMENT);
	CHECK_INT(omb_read_holding_registers(&client, UNIT, 0, 1, NULL),
		  OMB_ERROR_ARGUMENT);
	CHECK_INT(omb_read_input_registers(&client, UNIT, 0, 1, NULL),
		  OMB_ERROR_ARGUMENT);
	CHECK_INT(omb_write_coils(&client, UNIT, 0, 1, NULL), OMB_ERROR_ARGUMENT);
	CHECK_INT(omb_write_registers(&client, UNIT, 0, 0, registers),
		  OMB_ERROR_ARGUMENT);
	CHECK_INT(omb_write_registers(&client, UNIT, 0, 1, NULL), OMB_ERROR_ARGUMENT);
	CHECK_INT(omb_write_read_registers(&client, UNIT, 0, 1, NULL, 0, 1, registers),
		  OMB_ERROR_ARGUMENT);
	CHECK_INT(omb_write_read_registers(&client, UNIT, 0, 1, registers, 0, 1, NULL),
		  OMB_ERROR_ARGUMENT);
	/* A buffer that a reply may not fit into is refused before the request has an effect. */
	CHECK_INT(omb_report_server_id(&client, UNIT, bytes, OMB_PDU_MAX - 1U,
				       &length),
		  OMB_ERROR_ARGUMENT);
	CHECK_INT(omb_report_server_id(&client, UNIT, bytes, sizeof(bytes), NULL),
		  OMB_ERROR_ARGUMENT);
	CHECK_INT(omb_raw_request(&client, UNIT, bytes, 1, bytes, OMB_PDU_MAX - 1U,
				  &length),
		  OMB_ERROR_ARGUMENT);
	CHECK_INT(omb_raw_request(&client, UNIT, bytes, 1, NULL, OMB_PDU_MAX,
				  &length),
		  OMB_ERROR_ARGUMENT);
	CHECK_INT(omb_raw_request(&client, UNIT, bytes, 0, bytes, sizeof(bytes), &length),
		  OMB_ERROR_ARGUMENT);
	CHECK_INT(omb_raw_request(&client, UNIT, NULL, 1, bytes, sizeof(bytes), &length),
		  OMB_ERROR_ARGUMENT);
	CHECK_INT(omb_raw_request(&client, UNIT, bytes, OMB_PDU_MAX + 1U, bytes,
				  sizeof(bytes), &length),
		  OMB_ERROR_ARGUMENT);
	/* Function codes are 1 to 0x7F (APS 4.1). */
	CHECK_INT(omb_raw_request(&client, UNIT, &zero, 1, bytes, sizeof(bytes), &length),
		  OMB_ERROR_ARGUMENT);
	CHECK_INT(omb_raw_request(&client, UNIT, &exception, 1, bytes, sizeof(bytes),
				  &length),
		  OMB_ERROR_ARGUMENT);
	CHECK_INT(omb_client_start(&client,
				   &(const struct omb_request){.function = 8}),
		  OMB_ERROR_ARGUMENT);
	CHECK_INT(omb_client_start(&client, NULL), OMB_ERROR_ARGUMENT);
	CHECK_INT(sim.sent_count, 0);
	omb_client_close(&client);
}

static enum omb_result no_client(void *context, struct omb_peer_address *peer)
{
	(void)context;
	(void)peer;
	return OMB_PENDING;
}

static void a_client_that_is_not_open_refuses_calls(void)
{
	struct omb_transport_ops server_ops = sim_ops;
	uint16_t value;

	server_ops.accept = no_client;
	sim_init(&sim);
	client = (struct omb_client){0};
	omb_client_close(&client);
	CHECK_INT(omb_read_holding_registers(&client, UNIT, 0, 1, &value),
		  OMB_ERROR_NOT_OPEN);
	CHECK_INT(omb_client_step(&client), OMB_ERROR_NOT_OPEN);
	CHECK(omb_client_deadline(&client) == OMB_NEVER);

	CHECK_INT(omb_client_open(&client, NULL, NULL), OMB_ERROR_ARGUMENT);
	CHECK_INT(omb_client_open(NULL, &sim.transport, NULL), OMB_ERROR_ARGUMENT);
	/* The transport of a server. */
	sim.transport.ops = &server_ops;
	CHECK_INT(omb_client_open(&client, &sim.transport, NULL), OMB_ERROR_ARGUMENT);
	sim.transport.ops = NULL;
	CHECK_INT(omb_client_open(&client, &sim.transport, NULL), OMB_ERROR_ARGUMENT);
	CHECK_INT(sim.opens, 0);
}

static void a_closed_client_can_be_opened_again(void)
{
	uint16_t value = 0;

	OPEN_WITH_REPLY(0x03, 0x02, 0x00, 0x01);
	CHECK_INT(omb_read_holding_registers(&client, UNIT, 0, 1, &value), OMB_OK);
	omb_client_close(&client);
	omb_client_close(&client);
	CHECK_INT(sim.closes, 1);
	CHECK_INT(omb_read_holding_registers(&client, UNIT, 0, 1, &value),
		  OMB_ERROR_NOT_OPEN);
	CHECK_INT(omb_client_open(&client, &sim.transport, NULL), OMB_OK);
	CHECK_INT(omb_read_holding_registers(&client, UNIT, 0, 1, &value), OMB_OK);
	CHECK_INT(sim.opens, 2);
	omb_client_close(&client);
}

/* The program must close the client first, also when the connection has ended. */
static void an_open_client_refuses_a_second_open_and_goes_on(void)
{
	uint16_t value = 0;

	OPEN_WITH_REPLY(0x03, 0x02, 0x00, 0x01);
	CHECK_INT(omb_client_open(&client, &sim.transport, NULL), OMB_ERROR_ALREADY_OPEN);
	CHECK_INT(sim.opens, 1);
	CHECK_INT(omb_read_holding_registers(&client, UNIT, 0, 1, &value), OMB_OK);
	CHECK_INT(value, 1);

	sim.closed_us = sim.now_us;
	CHECK_INT(omb_read_holding_registers(&client, UNIT, 0, 1, &value),
		  OMB_ERROR_CLOSED);
	CHECK_INT(omb_client_open(&client, &sim.transport, NULL), OMB_ERROR_ALREADY_OPEN);
	CHECK_INT(sim.opens, 1);
	omb_client_close(&client);
	CHECK_INT(sim.closes, 1);
}

static void the_client_tells_whether_it_is_connected(void)
{
	uint16_t value = 0;

	client = (struct omb_client){0};
	CHECK(!omb_client_is_connected(&client));
	OPEN_WITH_REPLY(0x03, 0x02, 0x00, 0x01);
	CHECK(omb_client_is_connected(&client));
	/* Without a reply, the connection stays. */
	sim.on_request = NULL;
	CHECK_INT(omb_read_holding_registers(&client, UNIT, 0, 1, &value), OMB_ERROR_TIMEOUT);
	CHECK(omb_client_is_connected(&client));
	/* The client notices the end only with a request. */
	sim.closed_us = sim.now_us;
	CHECK(omb_client_is_connected(&client));
	CHECK_INT(omb_read_holding_registers(&client, UNIT, 0, 1, &value), OMB_ERROR_CLOSED);
	CHECK(!omb_client_is_connected(&client));
	omb_client_close(&client);

	OPEN_WITH_REPLY(0x03, 0x02, 0x00, 0x01);
	CHECK(omb_client_is_connected(&client));
	omb_client_close(&client);
	CHECK(!omb_client_is_connected(&client));
}

static void a_client_that_still_connects_is_not_connected(void)
{
	const struct omb_client_settings settings = {.reconnect = true};
	uint16_t value = 0;

	sim_init(&sim);
	sim.script[0].delay_us = 1000U;
	sim.script[1] = (struct sim_open){OMB_ERROR_SYSTEM, 0U};
	client = (struct omb_client){0};
	CHECK_INT(omb_client_open(&client, &sim.transport, &settings), OMB_OK);
	sim.now_us += 5000U;
	CHECK(!omb_client_is_connected(&client));
	CHECK_INT(omb_read_holding_registers(&client, UNIT, 0, 1, &value), OMB_ERROR_TIMEOUT);
	CHECK(omb_client_is_connected(&client));
	/* A new attempt that fails, then one that succeeds. */
	sim.closed_us = sim.now_us;
	CHECK_INT(omb_read_holding_registers(&client, UNIT, 0, 1, &value), OMB_ERROR_SYSTEM);
	CHECK(!omb_client_is_connected(&client));
	CHECK_INT(omb_read_holding_registers(&client, UNIT, 0, 1, &value), OMB_ERROR_TIMEOUT);
	CHECK(omb_client_is_connected(&client));
	omb_client_close(&client);
}

/* Neither the attempt nor the close of another client may touch the transport. */
static void check_that_others_are_refused(void)
{
	const struct omb_client_settings settings[] = {{0}, {.reconnect = true}};
	const unsigned int opens = sim.opens;
	const unsigned int closes = sim.closes;
	const unsigned int events = sim.events;

	for (unsigned int i = 0U; i < 2U; i++) {
		struct omb_client other = {0};

		CHECK_INT(omb_client_open(&other, &sim.transport, &settings[i]),
			  OMB_ERROR_ALREADY_OPEN);
		omb_client_close(&other);
	}
	CHECK_INT(sim.opens, opens);
	CHECK_INT(sim.closes, closes);
	CHECK_INT(sim.events, events);
}

/* From its open to its close, whatever happens to the connection. */
static void a_transport_belongs_to_one_client_until_that_closes(void)
{
	static const struct omb_client_settings reconnect = {.reconnect = true};
	struct omb_client other = {0};
	uint16_t value = 0;

	for (unsigned int serial = 0U; serial < 2U; serial++) {
		for (unsigned int again = 0U; again < 2U; again++) {
			if (serial != 0U) {
				sim_init_line(&sim);
			} else {
				sim_init(&sim);
			}
			client = (struct omb_client){0};
			/* The connection is not there yet. */
			sim.script[0].delay_us = 5000U;
			CHECK_INT(omb_client_open(&client, &sim.transport,
						  again != 0U ? &reconnect : NULL),
				  OMB_OK);
			CHECK(sim.opening);
			check_that_others_are_refused();
			/* It is there and then lost. */
			sim.closed_us = sim.now_us + 6000U;
			sim.script[1].result = OMB_ERROR_SYSTEM;
			CHECK(omb_read_holding_registers(&client, UNIT, 0, 1, &value) !=
			      OMB_OK);
			CHECK_INT(sim.closes, 1);
			check_that_others_are_refused();
			(void)omb_read_holding_registers(&client, UNIT, 0, 1, &value);
			CHECK(again != 0U ? sim.opens > 1U : sim.opens == 1U);
			check_that_others_are_refused();
			omb_client_close(&client);
			sim.script[1].result = OMB_OK;
			CHECK_INT(omb_client_open(&other, &sim.transport, NULL),
				  OMB_OK);
			omb_client_close(&other);
		}
	}
}

static void a_client_that_does_not_open_leaves_the_transport_to_others(void)
{
	struct omb_client other = {0};

	sim_init(&sim);
	client = (struct omb_client){0};
	sim.script[0].result = OMB_ERROR_SYSTEM;
	CHECK_INT(omb_client_open(&client, &sim.transport, NULL), OMB_ERROR_SYSTEM);
	CHECK_INT(omb_client_open(&other, &sim.transport, NULL), OMB_OK);
	check_that_others_are_refused();
	omb_client_close(&other);

	/* With reconnect, it is open and tries again. */
	sim_init(&sim);
	sim.script[0].result = OMB_ERROR_SYSTEM;
	CHECK_INT(omb_client_open(&client, &sim.transport,
				  &(const struct omb_client_settings){
					  .reconnect = true}),
		  OMB_OK);
	check_that_others_are_refused();
	omb_client_close(&client);
}

int main(void)
{
	RUN(reads_bits);
	RUN(reads_registers);
	RUN(writes_one);
	RUN(writes_several);
	RUN(reports_the_server_id);
	RUN(writes_with_a_mask_and_writes_with_a_read);
	RUN(sends_a_raw_request);
	RUN(the_largest_messages_fit);
	RUN(an_exception_is_the_result);
	RUN(a_wrong_reply_is_an_error_and_the_connection_stays);
	RUN(a_reply_with_another_unit_is_taken);
	RUN(wrong_arguments_send_nothing);
	RUN(a_client_that_is_not_open_refuses_calls);
	RUN(a_closed_client_can_be_opened_again);
	RUN(an_open_client_refuses_a_second_open_and_goes_on);
	RUN(the_client_tells_whether_it_is_connected);
	RUN(a_client_that_still_connects_is_not_connected);
	RUN(a_transport_belongs_to_one_client_until_that_closes);
	RUN(a_client_that_does_not_open_leaves_the_transport_to_others);
	return check_result();
}
