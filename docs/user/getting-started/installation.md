# Installation

`scope-lab` installs from one archive. You need no compiler, Docker or Node.js.

> **Work in progress, no releases.** `scope-lab` is still being built, so no archives are published. Build one from a checkout with `scripts/package_release.sh` (needs the [developer workspace](../../dev/README.md)); it is written to `build/package/`.

**Requirements:** 64-bit x86 Linux with OpenSSL 3 and glibc 2.38 or newer, for example Ubuntu 24.04, Debian 13 or Fedora 39. `ldd --version` shows your glibc.

## Install

```bash
sha256sum -c scope-lab-v0.1.0-linux-x86_64.tar.gz.sha256
tar xf scope-lab-v0.1.0-linux-x86_64.tar.gz
cd scope-lab-v0.1.0-linux-x86_64
./install.sh --user
```

The package includes the browser page, which `scoped` serves itself: see the [Web UI Guide](../operation/web-ui-guide.md).

| Command | Installs | Where |
|---|---|---|
| `./install.sh --user` | everything, for you | `~/.local` |
| `sudo ./install.sh --system` | everything, for all users | `/usr/local` |
| `./install.sh --cli-only` | `scope-cli` and the agent skill | `~/.local` |

Use `--cli-only` on machines without the oscilloscope, such as a server where an AI agent runs. Add `--system` to put it in `/usr/local`.

If the installer says so, add `~/.local/bin` to your `PATH`.

## Check It

```bash
scoped --driver mock
```

It prints one line when it is ready:

```text
scoped 0.1.0 ready http://127.0.0.1:20700 unix:/run/user/1000/scoped/scoped.sock node=bench
```

In a second terminal:

```bash
scope-cli status --pretty
```

The browser UI is at <http://127.0.0.1:20700>.

Stop `scoped` with Ctrl+C. If port 20700 is taken, `scoped` says so and stops; choose another one as shown under [Settings](#settings).

## Run It as a Service

**For you only** (after `--user`):

```bash
mkdir -p ~/.config/systemd/user
cp ~/.local/share/scope-lab/scoped.service ~/.config/systemd/user/
systemctl --user daemon-reload
systemctl --user enable --now scoped
loginctl enable-linger "$USER"     # keep it running after you log out
```

**For the whole machine** (after `--system`):

```bash
sudo useradd --system --user-group --no-create-home scoped
sudo cp /usr/local/share/scope-lab/scoped.service /etc/systemd/system/
sudo systemctl daemon-reload
sudo systemctl enable --now scoped
sudo usermod -aG scoped "$USER"    # lets you use scope-cli; log in again afterwards
```

Logs: `journalctl --user -u scoped`, or `journalctl -u scoped`.

## Settings

Put your settings in `config/user.config.json` below the installation: `~/.local/share/scope-lab/` or `/usr/local/share/scope-lab/`. Upgrades keep this file. These are settings of the program; the channel, trigger and time settings of the oscilloscope are not among them. Save those as a [settings profile](../operation/cli-guide.md#settings-save-settings-under-a-name).

```json
{
  "hardware": {"driver": "mock"},
  "transport": {"http_port": 20800, "node_id": "bench-1"},
  "acquisition": {"capture_storage_limit_mb": 2048}
}
```

Each file in `config/systems/` describes the settings of one part. Settings marked `"user_override": true` can go in `user.config.json`. Those marked `"requires_restart": true` need a restart; the others apply at once.

The simulated oscilloscope returns the same picture every time. With `"hardware": {"mock_motion": true}` it adds a little noise and slow changes to the analog channels, so that a live view moves. The digital channels stand still, like clock signals on a triggered oscilloscope.

| Environment variable | Used by | Meaning |
|---|---|---|
| `SCOPED_DATA_DIR` | `scoped` | where captures and settings profiles are saved |
| `SCOPED_API_TOKEN` | `scoped` | the token that clients must send, see [Remote access](remote-access.md) |
| `SCOPED_UNIX`, `SCOPED_URL`, `SCOPED_TOKEN` | `scope-cli` | which daemon to use, see [below](#connect-to-more-than-one-daemon) |

Captures are saved in `var/captures/` below the installation, settings profiles in `var/settings_profiles.json`. With `SCOPED_DATA_DIR`, captures are directly in that folder and the profiles in `settings/settings_profiles.json` below it. The system service uses `/var/lib/scoped`, so its profiles are in `/var/lib/scoped/settings/settings_profiles.json`. If `scoped` cannot read the profiles, it starts with `Default`, says so in its log and in `scope-cli status`, and keeps the old file as `settings_profiles.json.broken-1`.

## Connect to More Than One Daemon

Without settings, `scope-cli` uses the `scoped` on the same machine. Name other daemons in `~/.config/scoped/cli.json`:

```json
{
  "default_profile": "bench",
  "profiles": {
    "bench": {"url": "http://127.0.0.1:20700"},
    "lab": {
      "url": "https://lab.example.lan:20700",
      "token_env": "LAB_SCOPE_TOKEN",
      "tls_ca_cert": "~/.config/scoped/lab-ca.pem"
    }
  }
}
```

```bash
scope-cli status                 # bench
scope-cli status --profile lab
```

| Key | Meaning |
|---|---|
| `url` or `unix` | address, or path of a Unix socket; exactly one of them |
| `token_env` | *name* of the environment variable that holds the token; the file never holds the token itself |
| `tls_ca_cert` | certificate to trust for `https://` |

## Upgrade

Stop `scoped` and run `install.sh` from the new archive with the same option. Your `user.config.json`, settings profiles and captures stay. The browser UI is replaced, and so are the other configuration files; the previous ones are kept in `config.previous/`.

If `scoped` runs as a service, copy `scoped.service` again as shown under [Run It as a Service](#run-it-as-a-service), then run `systemctl --user daemon-reload` and `systemctl --user start scoped` (with `sudo` and without `--user` for the system service).

## Remove

Export captures you want to keep first. For a `--user` installation:

```bash
systemctl --user disable --now scoped      # only if you use the service
rm -f ~/.config/systemd/user/scoped.service
systemctl --user daemon-reload
rm -f ~/.local/bin/scoped ~/.local/bin/scope-cli ~/.local/bin/scope
rm -r ~/.local/share/scope-lab             # also deletes captures, settings and profiles
rm -rf ~/.config/scoped                    # profiles, token and certificate
```

For a `--system` installation:

```bash
sudo systemctl disable --now scoped
sudo rm -f /etc/systemd/system/scoped.service
sudo systemctl daemon-reload
sudo rm -f /usr/local/bin/scoped /usr/local/bin/scope-cli /usr/local/bin/scope
sudo rm -r /usr/local/share/scope-lab
sudo rm -rf /var/lib/scoped /etc/scoped    # captures, profiles, token and certificate
sudo userdel scoped
```
