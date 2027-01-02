# Web UI Guide

`scoped` comes with a web page that shows the signals and controls the oscilloscope. It runs in any current desktop or phone browser; nothing has to be installed there.

If something looks wrong, see [Troubleshooting](troubleshooting.md). To try it without hardware, start the simulator:

```bash
scoped --driver mock
```

## Open the Page

| Where you are | What to do |
|---|---|
| On the oscilloscope's machine | Open `http://127.0.0.1:20700` (the address that `scoped` prints when it starts). |
| On another machine, with an SSH login | Run `ssh -N -L 20700:127.0.0.1:20700 you@bench`, leave it running, and open `http://127.0.0.1:20700`. |
| On the network | Open the `https://` address that the person who set it up gives you. See [LAN with HTTPS](../getting-started/remote-access.md#lan-with-https). |

A page that asks for an **access token** is protected. The token is the value of `SCOPED_API_TOKEN` on the machine that runs `scoped`. The page keeps it only until you close or reload it. With a self-signed certificate the browser warns first; accept it only if you know the certificate is yours.

## What Is on the Screen

- **Top bar:** name of the daemon, `LOCAL` or `LAN`, `SIMULATED` when the signals are not real, the state (`Live`, `Stopped`, `Capture 14:03:22`, …), **Run** / **Stop**, **Single**, which signals to show (**MSO**, **Analog**, **Digital**), **Observe** / **Manual**, **Release USB**, the command list, and the light or dark theme. Small screens shorten `SIMULATED` to `SIM` and leave out `LOCAL` / `LAN`.
- **Readings:** one label per analog channel with its probe setting and its peak-to-peak voltage, for example `A 10x: 2.00 Vpp`. `clipped` means that the signal leaves the range: choose a larger one.
- **Plot:** analog channels on top, digital rows D0–D15 below, time along the bottom. It is dark in both themes. A digital row that is filled means the level changed within that step.
- **View bar:** below the plot: **Full** / **Agent view**, cursors, time per grid line, zoom, and **Fit**.
- **Inspector:** beside or below the plot, with the tabs **HW Config**, **Measure**, **Captures**, **Agent Log**, and **JSON**. Drag the line between them to resize it; press the small arrow on the line to hide it.

## First Signal

1. Press **Run**. The live signal appears and the state says `Live`.
2. Press **Stop**. The last picture stays, as a capture that you can zoom and measure. It is kept in memory only. If the trigger has not happened by then, there is no capture: the last live picture stays, if there was one, and cannot be zoomed.
3. Press **Single** to take one capture. It is saved and gets its own address (`/captures/…`), which you can reload, bookmark, or send to someone who can reach this page.

**Back** in the browser returns to where you came from; a live view runs again. **Run** always returns to the live view.

### A Moving Picture With All Channels

The simulator starts with channel A only, and its picture stands still: that is not a hang. To see every channel move:

1. Put this into `config/user.config.json` ([where is it?](../getting-started/installation.md#settings)) and restart `scoped`. If the file already has settings, add the `hardware` part to them.

   ```json
   {"hardware": {"mock_motion": true}}
   ```

2. Open the page, press **Manual**, then under **HW Config** tick the channels **B**, **C**, **D** and the ports **PORT0**, **PORT1**.
3. Press **Apply**, then **Observe** so that others can use the oscilloscope again, then **Run**.

The analog channels now move a little. The digital rows stand still, like clock signals on a triggered oscilloscope.

## Zoom

Zoom works on a capture (after **Single** or **Stop**), not on the running live view.

| | Zoom | Move |
|---|---|---|
| Mouse | wheel | drag the picture |
| Touch | two fingers | one finger, sideways |
| Buttons | **−**, **+**, **Fit** | |
| Keyboard (plot focused) | `+`, `-` | `←` `→`, with `Shift` for larger steps |

**Fit** shows the whole capture again. With many channels, `Shift` + wheel scrolls the plot up and down.

## Cursors

- **T1 T2** puts two time cursors on the plot. The readings show the time between them (`Δt`) and its inverse (`1/Δt`).
- **V1 V2** puts two voltage cursors on one analog channel and shows `ΔV`. With several channels, a list next to the button chooses which.

Drag a cursor by its line or its flag (on touch screens by the flag). Or select its flag with `Tab` and use the arrow keys; `Shift` takes larger steps, `Home` and `End` jump to the edges.

**Copy** next to the readings (on a phone in the `…` menu) puts all readings on the clipboard as text.

## Settings

The page starts in **Observe**: you do not hold the oscilloscope, and others can use it. In **Observe** you can still press **Run**, **Single** and **Release USB**, but not change settings. There is one oscilloscope: settings that anyone applies change it for everyone.

Press **Manual** to change settings. While you hold it, nobody else can change settings or take captures. Releasing and acquiring the USB device is refused for them too: their page greys out **Release USB** and **Acquire USB**, and `scope-cli hardware release` fails with `ManualLockActive`. The countdown beside **Manual** shows when control returns by itself if you do nothing (5 minutes unless configured otherwise). Closing or reloading the page gives it up at once. After about 15 seconds it ends if the connection is cut, or if Firefox was closed with unsaved changes.

Under **HW Config**:

- **Analog channels:** on or off, range, coupling, and probe (`1x`, `10x`, `100x`). Set the probe to what is really on the probe, or the voltages will be wrong.
- **Digital ports:** D0–D7 and D8–D15, with their threshold. Type it, or drag the slider under it.
- **Trigger:** source, mode (`Auto`, `Normal`, `Single`, `None`), edge, level, position, and after how long `Auto` triggers by itself. **Position** says how much of the capture lies before the trigger: `0 %` puts the trigger at the left edge, `100 %` at the right edge. With mode `None` it places `t = 0`.
- **Time:** sample rate, number of samples, resolution.
- **This browser only:** how long **Single** waits, and which digital rows are shown. These act at once.

Changes are not sent while you edit. A bar at the bottom counts them: **Apply** sends them all, **Discard** forgets them. `Enter` in a number field also applies. If a value cannot work, the form says so before you press Apply. With unsaved changes you cannot go back to **Observe** until you press **Apply** or **Discard**, and the browser asks before you close or reload the page.

The sliders also work with the arrow keys; `Shift` or `PageUp` / `PageDown` take ten steps, `Home` and `End` jump to the ends. On a touch screen, drag a slider sideways or tap it; scrolling the form over it changes nothing.

**Single** waits 5 seconds for its trigger, unless you set **Wait for Single**. While it waits, the button reads **Cancel**. The live view in `Normal` or `Single` mode shows **Waiting for trigger** and keeps the last picture until the trigger happens again. A picture that stays keeps the scale and channels it was taken with: new settings show with the first new picture.

When `scoped` restarts, it loads the profile that was in use, as it was saved. Changes that you did not save are gone.

## Save Your Settings

A **profile** is a set of channel, trigger and time settings under a name. `scoped` keeps the profiles on its own machine, so every browser, `scope-cli` and agents see the same ones. **Profile** is the first part of **HW Config**; changing anything there needs **Manual**.

- **Load:** choose it in the list. It is applied at once. With unsaved changes in the form, the page asks first.
- **Save as new:** type a name and press `Enter`. The settings in the form are applied and saved, also changes that still wait for **Apply**. Names that differ only in capital letters A–Z count as the same.
- **Save changes:** stores the settings in the form in the profile in use, and applies them.
- **Delete:** removes the profile in use and loads `Default`.

While a profile is being saved, **Cancel** and `Esc` do nothing. If a load, save or delete fails, the **Profile** part says so in a few words; the banner above the plot has the details. If the list of profiles cannot be read, press **Try again**.

`Default` is built in: channel A on, ±10 V, triggering by itself. It cannot be changed or deleted. **Differs from the saved profile** means that the settings were changed since they were loaded or saved. The command list (`Ctrl+K`) also loads profiles. In a terminal, see [`scope-cli settings`](cli-guide.md#settings-save-settings-under-a-name).

## Trigger Marker T

The marker **T** on the right edge of the plot shows the trigger level on its channel. In **Manual**, drag it, or select it and use the arrow keys. It changes the same value as the field and the slider under **Trigger**, and it waits for **Apply** too.

On a capture, **T** appears only in **Manual** and sets the level for the next capture. For a digital source it is a label; choose the pin under **HW Config**.

## Measure

1. Take a capture, then open **Measure**.
2. Choose **Voltage**, **Digital edges**, or **Timing**, and the channel.
3. Choose **Whole capture** or **T1 to T2** (the time between the time cursors).
4. Press **Measure**.

The result shows which capture, window and inputs it belongs to, and is marked **Outdated** when one of them changes. **More options** holds the other inputs. **Copy** takes the result with you; **Copy JSON**, inside **Raw result**, takes all of it.

## Agent Log and Agent View

**Agent Log** lists what an AI agent or a script did: captures, measurements, and parts of a capture that it looked at. It starts empty when the page is opened, so what was done before is not listed. **Open** shows the capture. **Show** also zooms to the part that was looked at and marks it.

**Agent view** draws a capture the way an agent gets it: 50 steps of minimum and maximum, instead of the full detail. After **Show** on a part that an agent looked at, it draws exactly what the agent got: its window, its number of steps and only its channels, and nothing else. Use it to see what an agent could and could not see. **Full** switches back.

## Captures and Download

**Captures** lists the saved captures, newest first, also those taken with `scope-cli`. A capture from an earlier day shows its date, and its year if that is not this year. The oldest are deleted when the storage limit is reached.

**JSON** shows the details of the capture on screen and downloads it:

- **Data (.bin):** the raw samples.
- **Description (.json):** how to read them.

These are the same two files that `scope-cli export` saves. The picture that **Stop** keeps is not saved and not listed, and a capture marked **NOT SAVED** is not on disk: both are lost when `scoped` restarts. Download them here to keep them.

## Command List

`Ctrl+K` (`⌘K` on a Mac), the button next to the theme button, or **Commands** in the `…` menu opens a list of everything the page can do. Type to search, use `↑` `↓` and `Enter`. A command that is not possible now says why.

## Release USB

**Release USB** hands the oscilloscope to other software, such as PicoScope 7, after asking. Live view and captures stop; saved captures stay. **Acquire USB** takes it back.

## Phones and Small Screens

- **Upright phone:** the inspector is below the plot. The icon at the right of the view bar fills the screen with the plot. The `…` menu at the top holds USB, theme, commands, and Copy.
- **Phone held sideways and narrow windows:** **Inspector** at the top opens the inspector over the plot; `Esc` or **✕** closes it. On a phone held sideways, the `…` menu holds zoom, cursors, Agent view, **MSO** / **Analog** / **Digital**, **Manual**, USB, theme, commands, and Copy. On narrow ones it is the only place for some of these.

## Keyboard

| Keys | Action |
|---|---|
| `Tab`, `Shift+Tab` | move between controls; the focused one has an outline |
| `Enter`, `Space` | press |
| `Ctrl+K` / `⌘K` | command list |
| `Esc` | close a dialog, the command list, or the inspector drawer |
| `+` `-` `←` `→` | zoom and move, when the plot has the focus |
| Arrow keys on a cursor or **T** | move it; `Shift` larger steps, `Home` / `End` to the edges |
| Arrow keys on the line beside the inspector | resize it; `Enter` hides or shows it |
| `Enter` in a number field | apply the settings (under Measure: measure) |
