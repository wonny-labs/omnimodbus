# Add OmniModbus to a build

For a developer whose own program is to use the library, on Linux with CMake or on Zephyr. The usual way is to let the build of your program compile the library. On Linux, you can also install it once and use it in several programs.

## CMake

Put the library in a folder of your project. Add the folder and link the target. Your program can then use `#include <omnimodbus.h>`, which brings in every header that your system has:

```cmake
add_subdirectory(omnimodbus)
target_link_libraries(my_program PRIVATE omnimodbus::omnimodbus)
```

### Install it instead

In the folder of the library, choose where to install it. This needs no root if the folder is yours:

```sh
cmake -S . -B build-install -DCMAKE_BUILD_TYPE=Release \
      -DOMNIMODBUS_BUILD_TESTS=OFF -DOMNIMODBUS_BUILD_EXAMPLES=OFF
cmake --build build-install
cmake --install build-install --prefix "$HOME/omnimodbus"
```

This installs the static library, the headers, a CMake package, a file for pkg-config and the licence. In your `CMakeLists.txt`, find the package in place of `add_subdirectory()`:

```cmake
find_package(omnimodbus 0.2 REQUIRED)
target_link_libraries(my_program PRIVATE omnimodbus::omnimodbus)
```

Then tell CMake where the package is, unless it is in a usual place such as `/usr/local`:

```sh
cmake -S . -B build -DCMAKE_PREFIX_PATH="$HOME/omnimodbus"
```

- **Version:** a package of 0.2 serves only programs that ask for 0.2, because another 0.x version can change the calls.
- **Parts left out:** an installed library has only the parts that [its own build](#leave-parts-out) had.
- **As a subdirectory,** the library adds nothing to what your project installs. To install it with your project, set `-DOMNIMODBUS_INSTALL=ON`.

### Without CMake

The installed library also has a file for `pkg-config`. Tell `pkg-config` where it is, unless the library is in a usual place. On some systems, the folder is `lib64` or `lib/<architecture>` in place of `lib`:

```sh
export PKG_CONFIG_PATH="$HOME/omnimodbus/lib/pkgconfig"
cc -o my_program my_program.c $(pkg-config --cflags --libs omnimodbus)
```

`pkg-config` knows the version only as numbers, without `-beta`.

### Shared library

The library is static, unless you configure it with `-DBUILD_SHARED_LIBS=ON`. As a subdirectory, it follows this setting of your project.

**A program runs only with the version that it was built with.** So the name of the shared library has the whole version, for example `libomnimodbus.so.0.2.0-beta`, and an update to another version needs a new build of the program. Two states of the same beta version have the same name, although they can differ: after an update to a newer state, build the program again. If the library is not in a usual place, the system must also find it when the program starts, for example through `LD_LIBRARY_PATH`.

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
