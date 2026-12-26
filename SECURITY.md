# Security

For anyone who finds a vulnerability in omnimodbus, or decides where to use it.

## Report a vulnerability

Please report it in private, not in a public issue or pull request: open the security advisories of this repository on GitHub and choose **Report a vulnerability**. Only the maintainers see the report.

Say which version and which function it concerns, what an attacker can do, and how to repeat it, if possible with the bytes that cause it.

## What the library protects against

- Received bytes, whatever they are, must not cause a wrong memory access, an endless loop or a wait without a limit. If they do, that is a vulnerability: please report it.
- A client that stops inside a request loses its connection after a time limit. So does a client that does not read its replies, but only when the buffers of the system are full. Neither stops the other clients.

## What it cannot protect against

Modbus has no login and no encryption. Everyone who reaches a server can read and change its data, and everyone on the way can read and change the messages. The library cannot tell a permitted write from a harmful one.

- Use a client or server only on a protected network, never directly on the internet.
- Let a server listen only on the address that needs it.
- Each connection of a client that does not read can hold some megabytes of memory in the system. The number of connections that you give the server limits this.
- A filter by address (`accept` in the settings of the server) keeps out wrong devices, but not an attacker who can use an allowed address.

Modbus Security, which adds TLS, is not supported yet.
