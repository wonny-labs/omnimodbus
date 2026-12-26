# Copyright 2026 The omnimodbus authors
# SPDX-License-Identifier: Apache-2.0
"""The other side of other_codes_client.c and server.c, with pymodbus, for the interop test.

Usage: pymodbus_peer.py server <command> [argument...]
         A TCP server on 127.0.0.1: runs the command, in which {port} stands for the port, serves it,
         and ends with its exit code.
       pymodbus_peer.py server -d <device>
         A slave on a serial line with 115200 baud and no parity, until it is ended.
       pymodbus_peer.py client <port on 127.0.0.1>
       pymodbus_peer.py client <device> <unit>
"""

import asyncio
import sys

from pymodbus import ModbusDeviceIdentification
from pymodbus.client import ModbusSerialClient, ModbusTcpClient
from pymodbus.server import ModbusSerialServer, ModbusTcpServer
from pymodbus.simulator import DataType, SimData, SimDevice

IDENTITY = {0: "omni", 1: "io", 2: "4.2"}
ECHO = b"\xc3\x5a"


async def serve(arguments):
    # The server needs a register, although no request reads it. Unit 0 stands for every unit.
    device = SimDevice(0, [SimData(0, values=0, datatype=DataType.REGISTERS)])
    identity = ModbusDeviceIdentification(info=IDENTITY)
    if arguments[0] == "-d":
        await ModbusSerialServer(
            device, identity=identity, port=arguments[1], baudrate=115200
        ).serve_forever()
        return 1
    server = ModbusTcpServer(device, identity=identity, address=("127.0.0.1", 0))
    await server.serve_forever(background=True)
    port = str(server.transport.sockets[0].getsockname()[1])
    command = [port if argument == "{port}" else argument for argument in arguments]
    child = await asyncio.create_subprocess_exec(*command)
    code = await child.wait()
    await server.shutdown()
    return 0 if code == 0 else 1


def ask(arguments):
    if len(arguments) == 1:
        unit = 0xFF
        client = ModbusTcpClient("127.0.0.1", port=int(arguments[0]))
    else:
        unit = int(arguments[1])
        client = ModbusSerialClient(arguments[0], baudrate=115200)
    if not client.connect():
        print("no connection")
        return 1
    echo = client.diag_query_data(ECHO, device_id=unit)
    print("code 8:", echo)
    identity = client.read_device_information(device_id=unit)
    print("code 43/14:", identity)
    client.close()
    expected = {number: text.encode() for number, text in IDENTITY.items()}
    good = (
        not echo.isError()
        and echo.message == ECHO
        and not identity.isError()
        and identity.information == expected
    )
    print("ok" if good else "FAILED")
    return 0 if good else 1


if len(sys.argv) < 3 or sys.argv[1] not in ("client", "server"):
    sys.exit(__doc__)
if sys.argv[1] == "client":
    sys.exit(ask(sys.argv[2:]))
sys.exit(asyncio.run(serve(sys.argv[2:])))
