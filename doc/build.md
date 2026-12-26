# Add OmniModbus to a build

For a developer whose own program is to use the library, on Linux with CMake or on Zephyr. There is no package to install: the build of your program compiles the library.

## CMake

Put the library in a folder of your project. Add the folder and link the target. Your program can then use `#include <omnimodbus.h>`, which brings in every header that your system has:

```cmake
add_subdirectory(omnimodbus)
target_link_libraries(my_program PRIVATE omnimodbus::omnimodbus)
```

## Zephyr

Add the folder as a module with `-DZEPHYR_EXTRA_MODULES=<absolute path>`, or in the west manifest (not tried). Set `CONFIG_OMNIMODBUS=y`, and see [Zephyr](zephyr.md) for the settings that go with it.

For a first `prj.conf`, copy the one of the example for your role: [`tcp_client`](../examples/tcp_client/zephyr), [`tcp_server`](../examples/tcp_server/zephyr), [`rtu_master`](../examples/rtu_master/zephyr) or [`rtu_slave`](../examples/rtu_slave/zephyr).

**TCP needs Zephyr 4.4 or later.** An older version gives an error in the build, unless you leave TCP out with `CONFIG_OMNIMODBUS_TCP=n`.

The library does not use Zephyr's own Modbus stack (`CONFIG_MODBUS`); the two have different names, so that one image can hold both.

## Leave parts out

The messages and frames are always there. All other parts are there too, unless you switch them off. If your program uses a part that a CMake build left out, it fails to link:

| Part | CMake | Zephyr |
|---|---|---|
| Client, also the serial master | `-DOMNIMODBUS_CLIENT=OFF` | `CONFIG_OMNIMODBUS_CLIENT=n` |
| Server, also the serial slave | `-DOMNIMODBUS_SERVER=OFF` | `CONFIG_OMNIMODBUS_SERVER=n` |
| TCP connections | `-DOMNIMODBUS_TCP=OFF` | `CONFIG_OMNIMODBUS_TCP=n`; it also needs `CONFIG_NET_SOCKETS` |
| Serial line | `-DOMNIMODBUS_SERIAL=OFF` | `CONFIG_OMNIMODBUS_SERIAL=n`; it also needs `CONFIG_UART_INTERRUPT_DRIVEN` |

The tests and examples for Linux need all parts.
