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

The installed library also has a file for `pkg-config`. The program `pkg-config` must be installed; on Ubuntu or Debian, `sudo apt install pkg-config`. Tell `pkg-config` where the file is, unless the library is in a usual place. On some systems, the folder is `lib64` or `lib/<architecture>` in place of `lib`:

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

## Development container

This is for changing or testing the library itself. The folder [`.devcontainer/`](../.devcontainer) describes a container that has all tools for the [tests](testing.md) on Linux and on Zephyr, with libmodbus, pymodbus, and the Arm toolchain and NXP module for real boards. It works on x86-64 and on 64-bit Arm. On your computer you need only Docker. The image takes about 4 GB of disk space. On x86-64, the image build adds [J-Link](#j-link) by default.

With Docker alone, in the folder of the library:

```sh
docker build -t omnimodbus-dev -f .devcontainer/Dockerfile .
docker run --rm -it --user "$(id -u):$(id -g)" \
       -v "$PWD:/omnimodbus" -w /omnimodbus omnimodbus-dev
```

The second command opens a shell in the container. The folder is shared, so you can edit the files with any editor outside. An editor or tool that knows the format of [containers.dev](https://containers.dev/supporting), such as Visual Studio Code with the extension Dev Containers, can open the folder in the container without these commands.

In the container, run the tests:

```sh
sh scripts/test-linux.sh
sh scripts/test-linux.sh -s
sh scripts/test-zephyr.sh
```

Or build an example for a real board:

```sh
cmake -G Ninja -S examples/tcp_server/zephyr -B build-board \
      -DBOARD=mimxrt1060_evk@B/mimxrt1062/qspi -DZEPHYR_EXTRA_MODULES="$PWD"
cmake --build build-board
```

- **Flashing:** on x86-64 the container can flash through a J-Link probe, as [J-Link](#j-link) says. Otherwise, give `build-board/zephyr/zephyr.elf` to the program of your probe on your computer. `west flash` does not work outside the container with this build folder, because the folder holds paths of the container.
- **Build folders:** CMake refuses a build folder that was made at another path. Use one name in the container and another outside, for example `build-container`.
- **Clang** is not in the container, to keep it small; CI tests with it. To add it, put `clang` and `libclang-rt-dev` in the list of packages in the Dockerfile.
- **Tested** on GitHub, on Linux with x86-64 and with 64-bit Arm, without J-Link; the x86-64 image with J-Link was built there once, see [J-Link](#j-link). On a Mac with Apple silicon, only the build and `scripts/test-linux.sh` were tried.

### J-Link

On x86-64, the image build downloads SEGGER's J-Link software and so **accepts SEGGER's terms of use**. If the download fails or its SHA-256 is wrong, the build prints a warning and leaves J-Link out. The 64-bit Arm image never has it. The x86-64 image with J-Link was built once on GitHub: `JLinkExe` V9.96a started in it, and the command-line tool `@devcontainers/cli` started the container. No probe was attached, and it was not tried in WSL 2. If the build fails, leave J-Link out:

- with Docker alone, add `--build-arg OMB_JLINK=0` to `docker build`;
- with a tool that reads [`devcontainer.json`](../.devcontainer/devcontainer.json), set the environment variable `OMB_JLINK=0` before the tool starts.

[The package folder](../.devcontainer/jlink/packages/README.md) says how to use a package that you downloaded yourself.

To reach a probe from the container on Linux or WSL 2 (Windows Subsystem for Linux):

1. On Windows with WSL 2, attach the probe with [usbipd-win](https://learn.microsoft.com/en-us/windows/wsl/connect-usb): `usbipd list` shows the bus ID (SEGGER's vendor ID is 1366), `usbipd bind --busid <busid>` once as administrator, then `usbipd attach --wsl --busid <busid>`. Run `attach` again after each replug, after a firmware update of the probe and after a restart of WSL.
2. On the Linux host or in WSL 2: `sudo cp .devcontainer/jlink/99-omnimodbus-jlink.rules /etc/udev/rules.d/`, then `sudo udevadm control --reload-rules`, and plug the probe in again. In WSL 2, run `usbipd detach` and `attach` again instead.
3. With Docker alone, add `--group-add plugdev --device-cgroup-rule='c 189:* rmw' -v /dev/bus/usb:/dev/bus/usb` to `docker run`. `devcontainer.json` has these settings already.

In WSL 2, the second step needs `systemd`: put `systemd=true` under `[boot]` in `/etc/wsl.conf`, run `wsl --shutdown` in PowerShell, and attach the probe again. Use Docker Engine inside WSL 2; the way through Docker Desktop is not verified. SEGGER says that [WSL does not fully support USB devices](https://kb.segger.com/WSL). If the probe still does not work, run J-Link on Windows, as [Windows with WSL 2](bench.md#windows-with-wsl-2) says. In the container, `lsusb -d 1366:` shows the probe and `command -v JLinkExe` the software; if the latter shows nothing, read the output of the image build.

`devcontainer.json` gives the container access to the USB devices of the host, with or without a probe. On macOS, run J-Link on the Mac itself. **No probe was ever attached: the steps to reach one, on Linux or in WSL 2, were not tried.**
