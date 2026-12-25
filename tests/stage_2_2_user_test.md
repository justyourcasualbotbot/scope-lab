# Stage 2.2 Gate-4 User-Testing Checklist

- **Stage:** `2.2` — `scoped` daemon, `scope-cli`, release package, user and agent guides, skills
- **Hardware Required:** `None (MockDriver / offline)`
- **Precondition:** Gates 1–3 are green. This checklist repeats no automated test.
- **Who does what:** Gate 4A (testing sub-agent) works through sections 0–7 and writes the results to `tmp/handoff/gate4_stage_2_2.md`. Gate 4B (lead) reads that report, tries what looks interesting, and does section 8.
- **Rule for Gate 4A:** act as a new user. Use only the package, `docs/user/`, `docs/agent/` and `.agents/skills/`. Do not read source code. Write down everything that was unclear, missing or wrong in a guide.

---

## 0. Setup

Run from the project root. Everything stays in one temporary directory; your real home and services are not touched.

```bash
test -f deps.json && test -f CODEOWNERS && echo "OK: project root"
command -v ssh sshd jq openssl python3 curl || ls /usr/sbin/sshd
ls build/package/*.tar.gz 2>/dev/null || scripts/package_release.sh

export T="$(mktemp -d)"
export REAL_HOME="$HOME"
export PKG="$(ls "$PWD"/build/package/*.tar.gz | tail -1)"
export PORTMAP_HOME="$T/portmap"
env | grep '^SCOPED_' && echo "WARNING: unset these variables first"
ss -ltn | grep -q ':20700 ' && echo "WARNING: port 20700 is in use; stop that service first"
```

- [ ] A package exists and there are no warnings.

Remember `$T`. In every new terminal, set `T`, `HOME="$T/user"` and `PATH="$T/user/.local/bin:$PATH"` again.

---

## 1. Install Without Developer Tools

Follow [Installation](../docs/user/getting-started/installation.md) with a new home directory, from outside the repository:

```bash
mkdir -p "$T/user" && export HOME="$T/user" && cd "$T"
(cd "$(dirname "$PKG")" && sha256sum -c "$(basename "$PKG").sha256")
tar xf "$PKG" && cd scope-lab-v*/ && ./install.sh --user
export PATH="$HOME/.local/bin:$PATH" && cd "$T"
scoped --version && scope --version
(scoped --driver mock > "$T/scoped.log" 2>&1 & echo $! > "$T/scoped.pid"); sleep 1; cat "$T/scoped.log"
scope-cli status --pretty
```

- [ ] The checksum is `OK` and the installer names the version and the next steps.
- [ ] `scoped` prints exactly one line, with `ready` and both addresses. No warnings.
- [ ] `status` reports `"daemon_health": "healthy"`.
- [ ] The guide matches what you see. Its service and removal sections make sense to a new user.

---

## 2. A First Session

Follow [Overview](../docs/user/getting-started/overview.md) and [Command-Line Guide](../docs/user/operation/cli-guide.md). Run every command of the guide at least once. Then check:

- [ ] The simulated signal scales with the range and never clips: `analog_stats` always says `"clipped": false`.
- [ ] After `capture --set ...`, `scope-cli config` is unchanged. After `config --set ...`, it is changed.
- [ ] `config > file`, a change, and `config --file file` restore the old settings.
- [ ] The NumPy example of the `export` section works. Without NumPy, check the header with `xxd <file>.bin | head -4` against the file layout. The highest voltage equals `max_v` from the capture.
- [ ] Each of these gives a clear message and the documented exit code: a wrong option, an unknown capture ID, a capture while the hardware is released, `status` while `scoped` is stopped.

---

## 3. Remote Agent Through a Real SSH Tunnel

This starts a private SSH server on your machine as "the server". It follows [Remote Access](../docs/user/getting-started/remote-access.md).

```bash
mkdir -p "$T/ssh" && chmod 700 "$T/ssh"
ssh-keygen -q -t ed25519 -N '' -f "$T/ssh/host" && ssh-keygen -q -t ed25519 -N '' -f "$T/ssh/user"
cp "$T/ssh/user.pub" "$T/ssh/authorized_keys"
cat > "$T/ssh/sshd_config" <<EOF
Port 20790
ListenAddress 127.0.0.1
HostKey $T/ssh/host
PidFile $T/ssh/sshd.pid
AuthorizedKeysFile $T/ssh/authorized_keys
StrictModes no
UsePAM no
PasswordAuthentication no
StreamLocalBindUnlink yes
EOF
/usr/sbin/sshd -f "$T/ssh/sshd_config" -E "$T/ssh/sshd.log"

cat > "$T/ssh/config" <<EOF
Host scope-tunnel
    HostName 127.0.0.1
    Port 20790
    User $(id -un)
    IdentityFile $T/ssh/user
    UserKnownHostsFile $T/ssh/known_hosts
    StrictHostKeyChecking accept-new
    RemoteForward 127.0.0.1:20791 127.0.0.1:20700
    RemoteForward $T/remote.sock $(sed 's/.*unix:\([^ ]*\).*/\1/' "$T/scoped.log")
    ServerAliveInterval 15
    ServerAliveCountMax 3
    ExitOnForwardFailure yes
EOF
ssh -F "$T/ssh/config" -f -N scope-tunnel
```

Port 20791 stands for port 20700 on the server.

```bash
scope-cli status --url http://127.0.0.1:20791
SCOPED_UNIX="$T/remote.sock" scope-cli capture
```

- [ ] Both work.

**Break the tunnel during a capture.** The daemon is paused, so that the timing is certain:

```bash
kill -STOP "$(cat "$T/scoped.pid")"
(scope-cli capture --url http://127.0.0.1:20791 --request-id tunnel-1; echo "exit $?") > "$T/lost.txt" 2>&1 &
sleep 1; pkill -f "$T/ssh/config"; wait $!; cat "$T/lost.txt"
kill -CONT "$(cat "$T/scoped.pid")"
ssh -F "$T/ssh/config" -f -N scope-tunnel
scope-cli capture --url http://127.0.0.1:20791 --request-id tunnel-1 | jq '{capture_id, request_id, deduplicated}'
scope-cli captures | jq '.captures | length'
```

- [ ] The first command ends at once with exit `3` and names the `request_id` to repeat.
- [ ] The second returns a capture. `deduplicated` is `true` if the request reached the daemon before the break. In both cases only one capture was added.
- [ ] `scope-cli export` through the tunnel writes both files.

---

## 4. LAN With HTTPS and Token

Follow "LAN with HTTPS" in [Remote Access](../docs/user/getting-started/remote-access.md) literally, with `127.0.0.1` instead of the example address, `localhost` instead of the name, and `127.0.0.0/8` as the network. Stop the first `scoped` before. Then check:

- [ ] `scoped` without `SCOPED_API_TOKEN` refuses to start and names the variable.
- [ ] `scope-cli` works with the token and `--ca-cert`, and with a profile in `~/.config/scoped/cli.json`.
- [ ] These fail with the message from the guide's table: no token, no `--ca-cert`, an address missing from `allowed_origins`, `allowed_cidrs` set to `10.0.0.0/8`.
- [ ] `ps` shows no token when it comes from `SCOPED_TOKEN`.

Afterwards stop `scoped`, remove the settings and start the simulated one again:

```bash
unset SCOPED_API_TOKEN SCOPED_TOKEN SCOPED_URL
echo '{}' > "$HOME/.local/share/scope-lab/config/user.config.json"
(scoped --driver mock > "$T/scoped.log" 2>&1 & echo $! > "$T/scoped.pid"); sleep 1; cat "$T/scoped.log"
```

---

## 5. The Agent's View

Give a fresh agent only the installed folder `$HOME/.local/share/scope-lab/skills/scope-ops/` and this task:

> Measure the frequency and the peak-to-peak voltage of the signal on channel A. Then find out which digital pins of PORT0 change most often.

- [ ] It succeeds with the skill alone, says that the signal is simulated, and names the `capture_id`.
- [ ] It does not read raw samples into the conversation.
- [ ] Statements in `docs/agent/operation/*.md` match the behaviour (sizes, retries, exit codes).

---

## 6. Upgrade and Client-Only Install

```bash
echo '{"transport":{"node_id":"kept"}}' > "$HOME/.local/share/scope-lab/config/user.config.json"
(cd "$T"/scope-lab-v*/ && ./install.sh --user)
cat "$HOME/.local/share/scope-lab/config/user.config.json"
scope-cli captures | jq '.captures | length'
(export HOME="$T/agent"; mkdir -p "$HOME"; cd "$T"/scope-lab-v*/ && ./install.sh --cli-only; find "$HOME" -type f -o -type l)
```

- [ ] Settings and captures are still there.
- [ ] `--cli-only` installs `scope-cli`, `scope` and the skill, but no daemon.

---

## 7. Regression and Clean-Up

```bash
curl -s http://127.0.0.1:20700/api/v1/capabilities | jq '.plugins[].id'
kill "$(cat "$T/scoped.pid")" "$(cat "$T/ssh/sshd.pid")"; pkill -f "$T/ssh/config"; sleep 1
pgrep -a scoped; ss -ltn | grep -E ':(20700|2079[01]) '
export HOME="$REAL_HOME"; cd /; rm -rf "$T"
```

- [ ] Three plugins are listed. `scoped` stops within a second and nothing is left running.

---

## 8. Lead Sign-Off (Gate 4B)

- [ ] Gate 4A's report has no open blocker.
- [ ] You installed the package yourself and took one capture.
- [ ] The guides are clear to you as a reader.
- [ ] Library lifecycle review: pins only in `deps.json` and `ui/package.json`, no unpinned branches, every library still used, no vendored copies.
- [ ] Close Phase 2: PR `dev -> main`, tags `phase/2` and `v0.1.0`.
