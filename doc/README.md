# Documentation of OmniModbus

This page lists every document and says who needs it. If you are new, read the [README](../README.md) and then [Getting started](getting-started.md).

## Guides

Each guide is about one task. The programs in the guides were compiled, except the one for Zephyr. Not all were run as printed; the tests run those in [`examples/`](../examples/README.md).

| You want to | Read |
|---|---|
| Run the examples on Linux or in Zephyr's simulator | [Getting started](getting-started.md) |
| Find an example | [Examples](../examples/README.md) |
| Add the library to your program | [Add OmniModbus to a build](build.md) |
| Read and write the data of a device | [Write a client](client.md) |
| Offer data to clients | [Write a server](server.md) |
| Write a master or slave, or use RS-485 | [Use a serial line](serial-line.md) |
| Go on after a time-out or a lost connection | [Handle errors](errors.md) |
| Find out why it does not work | [Troubleshooting](errors.md#troubleshooting) |
| Write firmware | [Use OmniModbus on Zephyr](zephyr.md) |
| Know which calls wait, use your own event loop, or use threads | [Waiting, event loops and threads](event-loop.md) |
| Send the messages over a medium that the library does not have | [Use your own connection](own-connection.md) |

## Reference

- [API reference](api.md): every call, setting and result. The [headers](../include/omnimodbus) have the full contract.
- [Changes](../CHANGELOG.md): what to change in your program when you update the library.
- [Security](../SECURITY.md): how to report a vulnerability, and what the library cannot protect against.

## For those who change the library

- [Contributing](../CONTRIBUTING.md): the rules for a change.
- [Test OmniModbus](testing.md): all tests, and what CI runs.
- [Bench tests](bench.md): testing on real hardware: TCP on a Zephyr board, serial ports and RS-485.
- [Requirements](requirements.md): what version 1.0 must do, and the decisions.
- [Design](design.md): how the library works inside, and the open points.
