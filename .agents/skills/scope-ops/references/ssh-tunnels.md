# Connecting Through SSH

`scoped` listens on `127.0.0.1:20700` and on a Unix socket on the machine with the oscilloscope. Load this when `scope-cli` exits with code `3` or a connection must be set up.

## Agent on a server, oscilloscope elsewhere

`~/.ssh/config` on the **oscilloscope machine**; the user starts it with `ssh -N scope-tunnel`:

```text
Host scope-tunnel
    HostName server.example.com
    User you
    RemoteForward 127.0.0.1:20700 127.0.0.1:20700
    ServerAliveInterval 15
    ServerAliveCountMax 3
    ExitOnForwardFailure yes
```

On the **server**: `export SCOPED_URL=http://127.0.0.1:20700`

With a Unix socket instead (the server's `sshd_config` needs `StreamLocalBindUnlink yes`):

```text
    RemoteForward /home/you/scoped.sock SOCKET
```

`SOCKET` is the path after `unix:` in the line that `scoped` prints when it starts: `/run/scoped/scoped.sock` (system service), `/run/user/<uid>/scoped/scoped.sock`, or `/tmp/scoped-<uid>/scoped.sock`.

On the server: `export SCOPED_UNIX=/home/you/scoped.sock`. Whoever can open this socket counts as a local administrator.

## Agent can log in to the oscilloscope machine

```bash
ssh -f -N -o ExitOnForwardFailure=yes -L 20700:127.0.0.1:20700 you@bench
export SCOPED_URL=http://127.0.0.1:20700
```

## Finding the Problem

| Check | Meaning |
|---|---|
| `scope-cli status` says `ConnectionFailed` | nothing listens here: the tunnel is down |
| `ConnectionLost` | the tunnel is up, but `scoped` is not running at the other end |
| `Unauthorized` | the daemon has a token: `SCOPED_TOKEN` must be set |
| `ssh` prints `remote port forwarding failed` | port 20700 is taken on the server, often by an old session |

After a break during `capture`, repeat it with the `request_id` from the error within 5 minutes.
