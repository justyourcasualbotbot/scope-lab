# Remote Access

By default `scoped` only answers on its own machine. There are two ways to reach it from another one.

| | Use it when | Effort |
|---|---|---|
| [SSH tunnel](#ssh-tunnel) | you can log in from one machine to the other | none on the daemon |
| [LAN with HTTPS](#lan-with-https) | several people or machines need direct access | certificate and token |

`scope-cli` must be installed on the other machine: `./install.sh --cli-only` ([Installation](installation.md)).

## SSH Tunnel

### The agent runs on a server, the oscilloscope is at your desk

On the machine with the oscilloscope, add this to `~/.ssh/config`:

```text
Host scope-tunnel
    HostName server.example.com
    User you
    RemoteForward 127.0.0.1:20700 127.0.0.1:20700
    ServerAliveInterval 15
    ServerAliveCountMax 3
    ExitOnForwardFailure yes
```

Open the tunnel and leave it running:

```bash
ssh -N scope-tunnel
```

On the server:

```bash
export SCOPED_URL=http://127.0.0.1:20700
scope-cli status
```

`ServerAliveInterval` ends a dead connection after 45 seconds. `ExitOnForwardFailure` makes `ssh` fail instead of running without the tunnel, for example when port 20700 is taken on the server. To reconnect automatically, run the command from a systemd service with `Restart=always`, or use `autossh`.

### You are away from the oscilloscope

If you can log in to its machine, forward in the other direction. `-f` keeps the tunnel running in the background:

```bash
ssh -f -N -L 20700:127.0.0.1:20700 you@bench
scope-cli status --url http://127.0.0.1:20700
```

The browser page is then at `http://127.0.0.1:20700`. If that port is taken on your machine, forward another one, for example `-L 8080:127.0.0.1:20700`, and open `http://127.0.0.1:8080`; no setting is needed.

### Who else can use the tunnel

Every user of the server can connect to the forwarded port. If you share the server, set a token before starting `scoped`:

```bash
export SCOPED_API_TOKEN="$(openssl rand -hex 32)"
```

Give the same value to `scope-cli` as `SCOPED_TOKEN`.

You can also forward the Unix socket, which file permissions protect:

```bash
ssh -N -R /home/you/scoped.sock:SOCKET server.example.com
# on the server:
scope-cli status --unix /home/you/scoped.sock
```

Replace `SOCKET` with the path that `scoped` prints after `unix:` when it starts. It is `/run/scoped/scoped.sock` for the system service, otherwise usually `/run/user/<your user ID>/scoped/scoped.sock`, or `/tmp/scoped-<your user ID>/scoped.sock` without a login session.

Two things to know: the server's `sshd_config` needs `StreamLocalBindUnlink yes`, otherwise the old socket file blocks a reconnect. And whoever can open the socket is treated as a local administrator: they need no token and can take away the manual lock.

### When the tunnel breaks during a capture

The capture still runs. `scope-cli` exits with code `3` and prints a `request_id`. Once the tunnel is back, repeat the command with that ID. You get the same capture instead of a second one, for up to 5 minutes:

```bash
scope-cli capture --request-id cli-6abbb334188840c8
```

## LAN with HTTPS

In `lan` mode `scoped` refuses to start without a token and encryption.

**1. Create a certificate**, unless you have one. Replace the name and address with those of the oscilloscope machine:

```bash
mkdir -p ~/.config/scoped && cd ~/.config/scoped
openssl req -x509 -newkey ec -pkeyopt ec_paramgen_curve:prime256v1 -nodes \
  -keyout server-key.pem -out server-cert.pem -days 825 -subj "/CN=bench.lan" \
  -addext "subjectAltName=DNS:bench.lan,IP:192.168.1.50"
chmod 600 server-key.pem
```

The system service cannot read files in `/home`. If you use it, move both files to `/etc/scoped` and use those paths in step 2:

```bash
sudo mkdir -p /etc/scoped
sudo install -o root -g scoped -m 644 server-cert.pem /etc/scoped/
sudo install -o root -g scoped -m 640 server-key.pem /etc/scoped/
rm server-key.pem
```

**2. Configure `scoped`** in `config/user.config.json` ([where is it?](installation.md#settings)):

```json
{
  "transport": {
    "mode": "lan",
    "bind_host": "0.0.0.0",
    "tls_enabled": true,
    "tls_cert_path": "/home/you/.config/scoped/server-cert.pem",
    "tls_key_path": "/home/you/.config/scoped/server-key.pem",
    "allowed_origins": ["https://bench.lan:20700", "https://192.168.1.50:20700"],
    "allowed_cidrs": ["192.168.1.0/24"]
  }
}
```

- `allowed_origins`: every address that clients use. Names and IP addresses that are not listed get `ForbiddenOrigin`.
- `allowed_cidrs`: networks that may connect. Connections from others are closed at once. Leave it out to allow all.
- If a reverse proxy handles HTTPS, set `"behind_tls_proxy": true` instead of the three `tls_` settings. `scoped` then no longer limits connections per address, because all of them come from the proxy: set such a limit in the proxy.

**3. Set the token and start:**

```bash
export SCOPED_API_TOKEN="$(openssl rand -hex 32)"
scoped
```

A service reads the token from a file that only its owner can read:

```bash
# service for you only
mkdir -p ~/.config/scoped
(umask 077; echo "SCOPED_API_TOKEN=$(openssl rand -hex 32)" > ~/.config/scoped/scoped.env)
systemctl --user restart scoped

# system service
sudo mkdir -p /etc/scoped
sudo sh -c 'umask 077; echo "SCOPED_API_TOKEN=$(openssl rand -hex 32)" > /etc/scoped/scoped.env'
sudo systemctl restart scoped
```

In a browser, open `https://bench.lan:20700` and enter the token; see the [Web UI Guide](../operation/web-ui-guide.md).

**4. Connect from the other machine.** Copy `server-cert.pem` there (never the key):

```bash
export SCOPED_URL=https://bench.lan:20700
export SCOPED_TOKEN=...                     # the same value
scope-cli status --ca-cert server-cert.pem
```

A [profile](installation.md#connect-to-more-than-one-daemon) saves typing this each time.

## When It Does Not Work

| Message | Reason |
|---|---|
| `ConnectionFailed` | `scoped` or the tunnel is not running, or the address is wrong |
| `Unauthorized` | `SCOPED_TOKEN` is missing or differs from the daemon's `SCOPED_API_TOKEN` |
| `ForbiddenOrigin` | the address you use is not in `allowed_origins`, or another website tried to use `scoped` |
| connection closed at once (`TlsFailed` or `ConnectionLost`) | your address is not in `allowed_cidrs`, or too many connections are open; the daemon's log says which |
| `TlsFailed` | the certificate is not trusted (`--ca-cert`), or does not contain the name you use |
| `Refusing to send the token unencrypted` | use `https://` or an SSH tunnel |
