# Stage 4.0 Gate-4 User-Testing Checklist

- **Stage:** `4.0` — settings profiles, a live view that waits for its trigger correctly, limits and messages for refused settings, banners above the plot
- **Hardware Required:** `None (MockDriver / offline)`
- **Precondition:** Gates 1–3 are green. This checklist repeats no automated test: it covers what only a person, or an agent in a real browser, can judge.
- **Design:** [`scope-workspace` blueprint](../docs/ui-blueprints/scope-workspace/scope-workspace-ui-blueprint.md), sections 2 (banners) and 4 (Profile)
- **Who does what:** Gate 4A (a testing agent) works through sections 0–6 in Chromium and Firefox and writes a report with screenshots. Gate 4B (lead) reads that report, tries what looks interesting, and does section 7.
- **Rule for Gate 4A:** work as a new user with the guides only. Write down every step where the product and the guide disagree, and everything that looks wrong, feels slow, or is worded unclearly.

---

## 0. Setup

Run from the project root. Everything stays in one temporary directory; your own installation is not touched.

```bash
test -f deps.json && test -f CODEOWNERS && echo "OK: project root"
scripts/package_release.sh          # always: an old archive holds an old page

export T="$(mktemp -d)" PORT=20793
export PORTMAP_HOME="$T/portmap" PKG="$(ls "$PWD"/build/package/*.tar.gz | tail -1)"
env | grep '^SCOPED_' && echo "WARNING: unset these variables first"
ss -ltn | grep -q ":$PORT " && echo "WARNING: port $PORT is in use; choose another"

mkdir "$T/user" && tar xf "$PKG" -C "$T" && (cd "$T"/scope-lab-v*/ && HOME="$T/user" ./install.sh --user)
export S="$T/user/.local/share/scope-lab" BIN="$T/user/.local/bin"
cat > "$S/config/user.config.json" <<JSON
{
  "hardware": { "mock_motion": true },
  "transport": {
    "http_port": $PORT,
    "uds_path": "$T/s",
    "allowed_origins": ["http://127.0.0.1:$PORT", "http://localhost:$PORT"]
  }
}
JSON
start() { "$BIN/scoped" --config "$S/config" --driver mock >> "$T/scoped.log" 2>&1 & echo $! > "$T/pid"; sleep 1; tail -3 "$T/scoped.log"; }
stop() { kill "$(cat "$T/pid")"; sleep 1; }
cli() { "$BIN/scope-cli" --unix "$T/s" "$@"; }
start
echo "Open http://127.0.0.1:$PORT"
```

- [ ] The page opens. **HW Config** starts with **Profile**, and `Default` is chosen: channel A on, ±10 V.

---

## 1. Profiles in the Page

Follow [Save Your Settings](../docs/user/operation/web-ui-guide.md#save-your-settings).

- [ ] In Observe the group shows the active profile and is off, with a way to Manual. In Manual it works.
- [ ] `Default`: **Save changes** and **Delete** are off and say why.
- [ ] Turn on channel B and choose another range, do **not** press Apply, and use **Save as new**. The settings are applied and saved, and nothing is left to apply.
- [ ] Make a second profile. Switch between the two during the live view: the picture follows at once.
- [ ] Change something and choose another profile: the page asks. Try **Cancel** and **Discard and load**.
- [ ] Change something, press **Apply**: the line says that the settings differ. **Save changes** ends that.
- [ ] `stop; start`: the page comes back with the same profile and settings.
- [ ] Delete the active profile: `Default` comes back.
- [ ] Names: empty, one that exists in other letter case, 70 characters, `Motor ⚡ 24 V / ESP32`, a very long word. Messages are clear and the layout holds.
- [ ] Keyboard only: arrow keys open the list and load nothing before `Enter`; the name field takes `Enter` and `Escape`.
- [ ] At 360 px and 320 px width everything can be reached and read.

## 2. Several Users

- [ ] Two browser tabs: a profile saved in one shows in the other without reloading.
- [ ] One tab holds Manual. `cli settings use Default`, `save` and `delete` are refused, and the message says what to do.
- [ ] Release Manual. `cli settings list`, `save NAME --new`, `use`, `delete` work as the [CLI guide](../docs/user/operation/cli-guide.md) says, and the page follows.
- [ ] Give the `scope-ops` skill to a fresh agent and let it measure the signal of channel B. It gets a correct result and leaves the saved profiles alone.

## 3. When Something Is Wrong

- [ ] `stop`, write `broken` into `$S/var/settings_profiles.json`, `start`: `scoped` starts with `Default`, says what happened, and the old file is still there.
- [ ] Make the folder of that file read-only (`chmod 500`) and save a profile: the page says that the settings are applied but not saved. Undo with `chmod 700` and save again.
- [ ] Ask for something wrong, for example `cli config --set channels.A.range_mv=12345`. The message names the field, and `$T/scoped.log` has one line for it with the same correlation ID, without the content of the request.

## 4. Trigger

- [ ] The list of trigger sources has no `EXT`: the 5444D MSO has no such input.
- [ ] Mode `Auto`, **Trigger by itself after** 7000 ms, a level that the signal does not reach, **Apply**, **Run**: a picture without a trigger comes about every 7 seconds.
- [ ] Press **Stop** while it waits: the page reacts at once.
- [ ] The same with new settings and with **Release USB** while it waits.
- [ ] Mode `Normal` with the same level: `Waiting for trigger` without flickering.

## 5. Banners

Cause banners: change `http_port` in `$S/config/user.config.json` while `scoped` runs (Restart needed), release USB, hold Manual in another tab.

- [ ] Banners stand directly above the plot. Top bar, readings, view bar and settings do not move when one comes or goes.
- [ ] Look at 1600, 1280, 900, 640 and 360 px width, a phone held sideways (640 × 360, 480 × 320), the full-screen plot, and with an open inspector drawer.
- [ ] Three banners: "n more" and "Show fewer" work by mouse and keyboard.

## 6. Regression

- [ ] In a window of about 800 × 1000 px, in Manual, drag **Trigger position** back and forth across the applied value: **Discard** and **Apply** come and go, the plot and the slider stay where they are.
- [ ] **Run**, **Stop**, **Single**, zoom, cursors, one measurement, one download, `cli capture`, `cli analyze` and `cli slice` with **Show** in the Agent Log.

```bash
stop; rm -rf "$T"
```

---

## 7. Gate 4B (Lead)

- [x] `[Human]` Save the setup of your bench as a profile and come back to it after a restart.
- [x] `[Human]` The new place of the banners feels right, also on your phone.
- [x] `[Human]` In Firefox: open the profile list with the arrow keys, choose with `Enter`, and leave it with `Escape`. The testers could not press keys there.
- [x] `[Human]` The changes in the protected systems `hardware` and `acquisition` are fine; the worklog lists them.

| Gate | Result | Date | Notes |
|---|---|---|---|
| 4A — Opus `high` | Pass with findings | 2027-01-02 | 1 major, 7 minor; fixed in `4.0.9`–`4.0.10` (one explained in the guide) |
| 4A — Opus `medium` | Pass with findings | 2027-01-02 | 1 major (the same), 5 minor; fixed in `4.0.9`–`4.0.10` (one was intended) |
| 4B — Lead | Pass | 2027-01-02 | 1 visual bug in a split-screen window, fixed in `4.0.11`; the changes in `hardware` and `acquisition` are fine |
