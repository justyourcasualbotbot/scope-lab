# Stage 3.1 Gate-4 User-Testing Checklist

- **Stage:** `3.1` — browser UI: app shell, live view, connection handling, sign-in, settings, UI in the package
- **Hardware Required:** `None (MockDriver / offline)`
- **Precondition:** Gates 1–3 are green. This checklist repeats no automated test.
- **Design:** [`scope-workspace` blueprint](../docs/ui-blueprints/scope-workspace/scope-workspace-ui-blueprint.md). Zoom, cursors, trigger marker, Measure, and changing settings belong to Stage 3.2 and are not visible yet.
- **Who does what:** Gate 4A (testing sub-agent) works through sections 0–8 in Chromium and Firefox and writes the results, with screenshots, to `tmp/handoff/gate4_stage_3_1.md`. Gate 4B (lead) reads that report, tries what looks interesting, and does section 9.
- **Rule for Gate 4A:** act as a new user in a real browser. Write down everything that looks wrong, feels slow, or is worded unclearly.

---

## 0. Setup

Run from the project root. Everything stays in one temporary directory; your own installation is not touched.

```bash
test -f deps.json && test -f CODEOWNERS && echo "OK: project root"
ls build/package/*.tar.gz 2>/dev/null || scripts/package_release.sh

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
start
cli config --set channels.B.enabled=true --set channels.C.enabled=true --set channels.D.enabled=true \
  --set digital_ports.PORT0.enabled=true --set digital_ports.PORT1.enabled=true
echo "Open http://127.0.0.1:$PORT"
```

- [ ] `scoped` prints one line with `ready`, and the page opens without a dev server or Node.js.

---

## 1. First Impression and Smoothness

- [ ] Before the first Run, the page says that there is no signal yet and offers Run and Single.
- [ ] After **Run**, the analog channels move a little and smoothly. The digital rows and the trigger point stand still.
- [ ] Dragging the line between plot and inspector is smooth, and the plot follows without flashing.
- [ ] `SIMULATED` and `LOCAL` are visible, and the status says `Live`.
- [ ] `MSO | Analog | Digital` shows the matching rows. The selected item is recognisable without colour.
- [ ] **Stop** keeps a picture on screen. **Single** takes a capture and opens it. Its address (`/captures/...`) still works after a reload.
- [ ] Opening a capture and pressing the browser's Back button behaves as expected.

---

## 2. Connection Lost

With the live view running:

```bash
stop
```

- [ ] A banner says `Stale data — reconnecting...`. The last picture stays and is marked as old.
- [ ] The banner fits at 360 px width and at 800 × 400, and covers no control that is still useful.

```bash
start
```

- [ ] Without a reload the banner disappears and the live view continues.
- [ ] The page now shows the start configuration, because `scoped` does not keep applied settings across restarts.

Use the page through another local port, as over SSH:

```bash
ssh -N -L 8080:127.0.0.1:$PORT localhost   # or another tunnel or TCP proxy
```

- [ ] `http://127.0.0.1:8080` works like the direct address, in Chromium and Firefox.

---

## 3. Several Users

Open the page in a second window. Then:

- [ ] **Manual** in window 1: window 2 shows that someone else has control. The countdown runs in window 1.
- [ ] `cli capture --samples 1000` fails with exit code and message `ManualLockActive`.
- [ ] **Stop** in window 2 freezes the picture and says why there is no capture.
- [ ] Close window 1. After about 15 seconds window 2 is free again.
- [ ] `cli capture --samples 1000`, then `cli analyze` on that capture (see `scope-cli --help`): both appear in **Agent Log**, and the capture in **Captures** is marked as the agent's. Your own Stop pictures are not in that list.
- [ ] **Release USB** asks first. Afterwards a banner offers to take it back.

---

## 4. Settings File and Storage

With the page open, edit `$S/config/ui.json`:

- [ ] `"theme": "light"` changes the open page, unless you chose a theme in this browser before.
- [ ] An extra key such as `"colour": "red"` shows a banner that names it. Removing the key removes the banner.
- [ ] A broken value such as `"stream_max_fps": "fast"` never breaks the page.

Make the capture folder read-only (`chmod 500 "$S/var/captures"`), take a **Single**, then undo it with `chmod 700`:

- [ ] A banner says that the capture could not be saved, and the list marks it, also after a reload.

---

## 5. LAN With Token

Follow "LAN with HTTPS" in [Remote Access](../docs/user/getting-started/remote-access.md) with a self-signed certificate, `127.0.0.0/8` as the network, and `https://127.0.0.1:$PORT` in `allowed_origins`. Keep the other settings from section 0.

- [ ] The page loads and asks for the token. The text says where the token comes from and how long it is kept.
- [ ] A wrong token gives a clear message. The right one opens the live view.
- [ ] In the developer tools: Local Storage and Session Storage contain no token, and `/ws/stream` uses `?ticket=`, not the token.
- [ ] After a reload the page asks again.
- [ ] The dialog is usable at 360 px width and with the keyboard only.

Afterwards restore the settings of section 0 and restart.

---

## 6. Sizes

Compare with the blueprint, dark and light. Resize slowly through all sizes, in both directions, with the live view running.

| Class | Smallest | Largest |
|---|---|---|
| 1 | 1600 × 900 | 2560 × 1080 |
| 2 | 1280 × 720 | 1599 × 900 |
| 3a | 900 × 640 | 1279 × 800 |
| 3b | 640 × 900 | 899 × 900, 1080 × 1920 |
| 4 | 360 × 800 | 639 × 900 |
| 5 | 800 × 480 | 1280 × 500 |

- [ ] Nothing overlaps or is cut off, and there is no sideways scrolling, also at 320 px width.
- [ ] Resizing and rotating keep the picture, the open tab, and the focus.
- [ ] The light theme is readable. The plot stays dark.

---

## 7. Keyboard and Errors

- [ ] Everything can be reached and used with Tab, Shift+Tab, arrow keys, Enter, and Esc. The focus is always visible and never trapped outside a dialog.
- [ ] The separator moves with the arrow keys.
- [ ] `/captures/bad-id` and `/nothing-here` explain the problem and offer a way back. Details with the correlation ID can be copied.
- [ ] With "reduce motion" switched on in the system, nothing is animated except the live signal.

---

## 8. Clean-Up

```bash
stop; sleep 1; ss -ltn | grep ":$PORT "; rm -rf "$T"
```

- [ ] `scoped` stops within a second and the port is free.

---

## 9. Lead Sign-Off (Gate 4B)

- [ ] Gate 4A's report has no open blocker.
- [ ] The live view and dragging feel smooth on your own screen.
- [ ] The workspace looks like the design you approved.
- [ ] You saw the token dialog and agree with it. It was only described in words before.
