# Poll Chat (C)

A small TCP chat room written in C using `poll()` for I/O multiplexing. The project includes a multi-client server (`pollserver.c`) and an interactive client (`client.c`).

## Files

- `pollserver.c` - chat server (listens on `127.0.0.1:9000`)
- `client.c` - chat client (connects to a server on port `9000`)

## Features

### Server (`pollserver.c`)
- Handles multiple clients in a single process using `poll()`.
- Line-based message protocol (messages are delimited by `\n`).
- Per-client input buffering to handle partial reads.
- Broadcasts chat messages to other connected clients as `name: message`.
- Simple handshake: client sends a name, then a password line.
- Optional admin role (password-based).
- Admin moderation commands:
  - `mute(name)` - stop a user's messages from being broadcast
  - `unmute(name)` - remove a mute
  - `kick(name)` - disconnect a user
  - `ban(name)` - disconnect a user and block the name from rejoining
  - `unban(name)` - remove a ban
- Banned/muted name lists are stored in memory and grow dynamically.

### Client (`client.c`)
- Connects to the server using `getaddrinfo()`.
- Uses `poll()` to monitor both `stdin` and the server socket.
- Sends the initial handshake (`name`, then password/empty line).
- Prints incoming server messages as complete lines.
- Echoes your own chat messages locally (the server does not echo them back).
- Skips local echo for command-style input containing `(` (e.g. `kick(alice)`).

## Build

Compile with `gcc`:

```bash
gcc pollserver.c -o pollserver
gcc client.c -o client
```

> Note: The code uses POSIX/Linux socket APIs (including `MSG_NOSIGNAL`), so it is intended for Linux.

## Run

### 1. Start the server

```bash
./pollserver
```

The server listens on `127.0.0.1` port `9000` (configured by `PORT` and the bind address in `pollserver.c`).

### 2. Start one or more clients

```bash
./client <host> <name> [admin-password]
```

Examples:

```bash
./client 127.0.0.1 alice
./client 127.0.0.1 bob
./client 127.0.0.1 adminUser admin
```

- `<host>`: server hostname/IP (e.g. `127.0.0.1`)
- `<name>`: display name sent during handshake
- `[admin-password]`: optional; if it matches the server password, the client gets admin privileges

## Chat and Command Usage

After connecting, type a message and press Enter to send it.

### Admin commands

Admin users can run these commands from the client prompt:

```text
kick(name)
ban(name)
unban(name)
mute(name)
unmute(name)
```

Examples:

```text
mute(bob)
unmute(bob)
kick(bob)
ban(bob)
unban(bob)
```

Notes:
- `kick`, `ban`, and `mute` require the target user to be connected.
- `unban` and `unmute` work by name (target does not need to be connected).
- Admin-only commands are rejected for non-admin users.
- An admin cannot kick or ban themselves.

## Protocol (High Level)

1. Client connects to the server.
2. Client sends `name\n`.
3. Client sends `password\n` (empty line if no password).
4. Server validates the name against the banned list.
5. Client enters chat mode:
   - normal lines are broadcast as `name: message\n`
   - admin command lines are parsed and executed by the server

## Configuration

Server settings are defined as constants in `pollserver.c`:

- `PORT` - listening port (`"9000"`)
- `PASSWORD` - admin password (`"admin"`)
- `BACKLOG` - listen backlog (`10`)

To change them, edit `pollserver.c` and recompile.

## Limitations / Known Behavior

- Server binds to `127.0.0.1` only (localhost) by default.
- No encryption (plain TCP).
- Authentication is a simple shared admin password.
- Names are not checked for uniqueness.
- Bans/mutes are stored in memory only (lost when the server exits).
- Server and client use fixed-size buffers; very long lines are rejected/handled as errors.
- Client suppresses local echo for any input containing `(`, treating it as a command-style message.
