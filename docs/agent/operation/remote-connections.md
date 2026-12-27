# Remote Connections

For an agent on a machine without the oscilloscope. Human setup guide: [Remote access](../../user/getting-started/remote-access.md). SSH configuration: [`ssh-tunnels.md`](../../../.agents/skills/scope-ops/references/ssh-tunnels.md).

## Address (first match wins)

1. `--unix PATH` | `--url URL` | `--profile NAME` (only one)
2. `SCOPED_UNIX` | `SCOPED_URL` (only one)
3. `default_profile` in `~/.config/scoped/cli.json`
4. `/run/scoped/scoped.sock`, `$XDG_RUNTIME_DIR/scoped/scoped.sock`, `/tmp/scoped-<uid>/scoped.sock`

## Token

`--token` | `--token-file`, then `SCOPED_TOKEN`, then the profile's `token_env`. With `--profile` on the command line, a profile that has `token_env` uses only that. A profile's token is used only with that profile's address. Never print a token or write it to a file in a repository.

## Typical Setups

| Setup | Setting on the agent's machine |
|---|---|
| Reverse tunnel, TCP | `SCOPED_URL=http://127.0.0.1:20700` |
| Reverse tunnel, Unix socket | `SCOPED_UNIX=/home/<user>/scoped.sock` |
| LAN | `SCOPED_URL=https://<host>:20700`, `SCOPED_TOKEN`, `--ca-cert FILE` or `SSL_CERT_FILE` |

## Failures

| `code` | Cause |
|---|---|
| `ConnectionFailed` | tunnel or daemon down, wrong port |
| `ConnectionLost`, `RequestTimeout` | tunnel broke during the request; see [Retries](workflow.md#retries) |
| `TlsFailed` | certificate not trusted, or issued for another name |
| `TlsFailed` or `ConnectionLost` on every request | your address may be missing in `allowed_cidrs`; the user has to fix it |
| `Unauthorized`, `ForbiddenOrigin` | daemon settings; the user has to fix them |
