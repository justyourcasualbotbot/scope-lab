# Stage 3.2 Gate-4 User-Testing Checklist

- **Stage:** `3.2` — the complete browser UI: live view, captures, zoom and cursors, Agent view, settings, trigger marker, Measure, command list, download, guides
- **Hardware Required:** `None (MockDriver / offline)`
- **Precondition:** Gates 1–3 are green. This checklist repeats no automated test: it covers what only a person, or an agent in a real browser, can judge.
- **Design:** [`scope-workspace` blueprint](../docs/ui-blueprints/scope-workspace/scope-workspace-ui-blueprint.md)
- **Who does what:** Gate 4A (a testing agent) works through sections 0–7 in Chromium and Firefox and writes a report with screenshots. Gate 4B (lead) reads that report, tries what looks interesting, and does section 8.
- **Rule for Gate 4A:** follow the [Web UI Guide](../docs/user/operation/web-ui-guide.md) as a new user. Write down every step where the page and the guide disagree, and everything that looks wrong, feels slow, or is worded unclearly.

---

## 0. Setup

Run from the project root. Everything stays in one temporary directory; your own installation is not touched.

```bash
test -f deps.json && test -f CODEOWNERS && echo "OK: project root"
scripts/package_release.sh          # always: an old archive holds an old page

export T="$(mktemp -d)" PORT=20792
export PORTMAP_HOME="$T/portmap" PKG="$(ls "$PWD"/build/package/*.tar.gz | tail -1)"
env | grep '^SCOPED_' && echo "WARNING: unset these variables first"
ss -ltn | grep -q ":$PORT " && echo "WARNING: port $PORT is in use; choose another"

mkdir "$T/user" && tar xf "$PKG" -C "$T" && (cd "$T"/scope-lab-v*/ && HOME="$T/user" ./install.sh --user)
export S="$T/user/.local/share/scope-lab" BIN="$T/user/.local/bin"
cat > "$S/config/user.config.json" <<JSON
{
  "hardware": { "mock_motion": true },
  "acquisition": { "preview_target_fps": 60 },
  "transport": {
    "http_port": $PORT,
    "uds_path": "$T/s",
    "allowed_origins": ["http://127.0.0.1:$PORT", "http://localhost:$PORT"]
  }
}
JSON
start() { "$BIN/scoped" --config "$S/config" --driver mock > "$T/scoped.log" 2>&1 & echo $! > "$T/pid"; sleep 1; cat "$T/scoped.log"; }
stop() { kill "$(cat "$T/pid")"; }
cli() { "$BIN/scope-cli" --unix "$T/s" "$@"; }
channels() {   # again after every restart: scoped does not keep them
  cli config --set channels.B.enabled=true --set channels.C.enabled=true --set channels.D.enabled=true \
    --set digital_ports.PORT0.enabled=true --set digital_ports.PORT1.enabled=true > /dev/null
}
start; channels
echo "Open http://127.0.0.1:$PORT"
```

- [ ] `scoped` prints one line with `ready`, and the page opens without a dev server or Node.js.

---

## 1. Core Smoke

- [ ] `cli status --pretty` shows the simulator. `cli capture --samples 10000` returns a capture, and `cli analyze <id> --plugin basic_voltage` gives values.
- [ ] **Run**, **Stop**, **Single**, one measurement, and one download work by following the guide.

---

## 2. Following the Guide

- [ ] Every section of the [Web UI Guide](../docs/user/operation/web-ui-guide.md) can be followed step by step.
- [ ] Pick five rows of [Troubleshooting](../docs/user/operation/troubleshooting.md), cause them, and check that the text on screen and the advice help.
- [ ] The downloaded files equal what `cli export <id> --out "$T/x"` saves: `cmp` for `.bin`; for `.json`, which `export` ends with a newline, `diff <(jq -S . downloaded.json) <(jq -S . "$T/x/<id>.json")`.
- [ ] After `cli analyze` and `cli slice`, **Show** in the Agent Log marks the right part, and **Agent view** matches what `cli slice` printed.

---

### Sliders

In **Manual**, under **HW Config**:

- [ ] Drag **Position** to `0 %`, apply: `t = 0` is at the left edge. At `100 %` it is at the right edge.
- [ ] Drag each **Threshold** slider and **Level**; the field follows, and **Discard** puts both back. Arrow keys, `Shift`, `Home` and `End` work on each.
- [ ] At 360 px width, scroll the form with the finger (or the device emulation of the developer tools) starting on a slider: no value changes. A tap or a sideways drag does change it. Do it in Firefox too: the automatic tests cover touch in Chromium only.

### Waiting for the Trigger

The simulator's channel A swings about ±1.2 V, so a level of `1.9` V is never reached. Choose mode `Normal`, set the level to `1.9`, and apply.

- [ ] **Single** shows `Waiting for trigger` and **Cancel**. **Cancel** ends it. Without **Cancel**, `No trigger` appears after about 5 seconds.
- [ ] **Run** shows `Waiting for trigger` without flickering and without an error.
- [ ] With the live view waiting, set the level to `0` and apply: the picture moves again within a moment.
- [ ] Drag **T** to another level and apply: the trace of A crosses that level at `t = 0`.

Set mode `Auto` and level `0` again.

### Sign-In Over the Network

The same daemon in `lan` mode, with the commands of [Remote Access](../docs/user/getting-started/remote-access.md#lan-with-https), on this machine only:

```bash
stop; sleep 1
cp "$S/config/user.config.json" "$T/local.config.json"
(cd "$T" && openssl req -x509 -newkey ec -pkeyopt ec_paramgen_curve:prime256v1 -nodes \
  -keyout server-key.pem -out server-cert.pem -days 825 -subj "/CN=bench.lan" \
  -addext "subjectAltName=DNS:bench.lan,IP:127.0.0.1" 2>/dev/null && chmod 600 server-key.pem)
cat > "$S/config/user.config.json" <<JSON
{
  "hardware": { "mock_motion": true },
  "transport": {
    "mode": "lan",
    "bind_host": "127.0.0.1",
    "http_port": $PORT,
    "uds_path": "$T/s",
    "tls_enabled": true,
    "tls_cert_path": "$T/server-cert.pem",
    "tls_key_path": "$T/server-key.pem",
    "allowed_origins": ["https://127.0.0.1:$PORT"],
    "allowed_cidrs": ["127.0.0.0/8"]
  }
}
JSON
export SCOPED_API_TOKEN="$(openssl rand -hex 32)"
start; channels
SCOPED_URL=https://127.0.0.1:$PORT SCOPED_TOKEN=$SCOPED_API_TOKEN "$BIN/scope-cli" status --ca-cert "$T/server-cert.pem"
echo "Open https://127.0.0.1:$PORT and use the token $SCOPED_API_TOKEN"
```

- [ ] The browser warns about the certificate, then the page asks for the token. A wrong one is refused, the right one opens the live view.
- [ ] The token dialog works at 360 px width and with the keyboard only; after a reload it asks again.

Back to the setup of section 0:

```bash
stop; sleep 1; unset SCOPED_API_TOKEN
cp "$T/local.config.json" "$S/config/user.config.json"
start; channels
```

---

## 3. Feel

On the live view, then on a capture:

- [ ] The live view moves smoothly. Dragging T1, T2, V1, V2, **T**, and the line beside the inspector follows the pointer without lag.
- [ ] Fast wheel zoom and drag on a stopped capture: the picture gets sharper without flashing or going blank, and ends on the last position.
- [ ] Nudging a cursor with arrow keys and `Shift`, and by tapping its flag first, moves it in sensible steps.
- [ ] With developer tools network throttling (`Slow 3G`, or an SSH tunnel with added delay) and the live view running: buttons, tabs and cursor dragging stay responsive, the picture is old at most by a moment, and nothing piles up after the throttling ends.

---

## 4. Several Users

Open the page in a second window.

- [ ] **Manual** in window 1: window 2 says who has control and counts down. `cli capture` fails with `ManualLockActive`.
- [ ] While window 1 holds **Manual**, window 2 greys out **Release USB**, and `cli hardware release` fails with `ManualLockActive`. A second person cannot take the device away.
- [ ] Close window 1: within a couple of seconds window 2 and `cli capture` work again. (If the connection is cut instead, this takes about 15 seconds.)
- [ ] Leave **Manual** alone in one window: after 5 minutes it ends by itself, and unsaved changes are kept with a message.

---

## 5. Keyboard, Contrast, Motion

Without a mouse, in both themes:

- [ ] Every control is reached with `Tab` in an order that follows the screen. The focus is always visible, also on the plot, its cursors, and the line beside the inspector. No trap outside dialogs.
- [ ] Zoom, both cursor pairs, **T**, a settings change with Apply, a measurement, a download, and the command list work by keyboard alone.
- [ ] Which item is chosen (tabs, MSO/Analog/Digital, Observe/Manual, T1 T2) is clear without relying on colour.
- [ ] Trace colours and digital rows are distinguishable, also for a colour-blind reader (developer tools can simulate it).
- [ ] With "reduce motion" switched on in the system, nothing is animated except the live signal.

---

## 6. Sizes Against the Design

Compare with the blueprint at the smallest and largest size of classes `1, 2, 3a, 3b, 4, 5`, on `/` and on a capture:

| Class | Smallest | Largest |
|---|---|---|
| 1 | 1600 × 900 | 2560 × 1080 |
| 2 | 1280 × 720 | 1599 × 900 |
| 3a | 900 × 640 | 1279 × 800 |
| 3b | 640 × 900 | 899 × 900, 1080 × 1920 |
| 4 | 360 × 800 | 639 × 900 |
| 5 | 800 × 480 | 1280 × 500 |

- [ ] The layout looks like the design: nothing squeezed, clipped, or oddly empty.
- [ ] Resizing slowly and continuously through all sizes, and rotating, with the live view running, looks calm: no jumping or flashing.
- [ ] On a real phone or tablet, if one is at hand (over the SSH tunnel or LAN): flags can be grabbed with a finger, pinch zooms, one finger scrolls, and the on-screen keyboard does not cover the token dialog or the field being typed in.
- [ ] Browser zoom at 200 % on a desktop keeps everything usable.

---

## 7. Errors and Clean-Up

- [ ] `/captures/bad-id` and `/captures/bad%20id` explain the problem, offer a way back, and the details copy.
- [ ] `cli hardware release` while the page is live: the banner is clear, and **Acquire USB** brings the signal back.
- [ ] `stop`, then `start`: the page recovers by itself. Then run `channels` again.

```bash
stop; sleep 1; ss -ltn | grep ":$PORT "; rm -rf "$T"
```

- [ ] `scoped` stops within a second and the port is free.

**Cannot be tested without the equipment, leave open:** a second physical machine over LAN, a real reverse proxy, Safari, a screen reader.

---

## 8. Lead Sign-Off (Gate 4B)

- [ ] Gate 4A's report has no open blocker.
- [ ] Sections 3, 5, and 6 are spot-checked on your own screen, in Chromium and Firefox.
- [ ] Over your own SSH tunnel, the live view follows a changed setting within a moment.
- [ ] In a normal Firefox window, `Tab` after the last control reaches the browser's own bar, and then the page again.
- [ ] You opened and read both guides.
- [ ] Library Lifecycle Review: pins match `deps.json` and `ui/package.json`, branch-ref register, each library still justified, `$WS_ROOT` clean.
- [ ] Then: pull request `dev -> main` and tag `phase/3`. No release or version tag until you ask.
