# `scope-workspace` — UI Blueprint

**Status:** design approved by the lead (`2026-12-26`), ready for Phase 3. Covers the app shell, the live workspace (`/`), and saved captures (`/captures/:id`).
**Precedence:** where `docs/project_plan.md` or `docs/project_understanding.md` describe a different layout (side rail, `85dvh` bottom sheet, `control_rail`), this file wins. See [Changes to earlier plans](#8-changes-to-earlier-plans).
**Visual reference:** the lead keeps an interactive HTML preview outside this public repository. Do not commit it or link to it.

---

## 1. One Screen, Two Sources

There is one workspace. It shows either the **live view** or **one capture**; `/captures/:id` opens the same workspace on that capture.

| | Live | Capture |
|---|---|---|
| Source | binary preview frames | `GET /api/v1/captures/{id}/envelope` |
| Zoom, pan, Measure, Agent view | off, with the reason in a tooltip | on |
| Status text | `Live` | `Capture 14:02:18` |

- **Run / Stop:** Run subscribes to the preview. Stop unsubscribes and takes one capture with `persist: false`, so the picture can be zoomed and measured. If someone else holds the lock, Stop only freezes the last frame.
- **Single:** the one primary button. Takes a capture with the current settings and opens it. While it waits for the trigger it becomes **Cancel** (`POST /api/v1/capture/cancel`). It works in Observe, because it changes no settings.

## 2. Zones

| Zone | Content |
|---|---|
| **A** Top bar | name, `LOCAL`/`LAN` badge, `SIMULATED` badge when `driver` is `mock`, status, Run/Stop, Single, `MSO \| Analog \| Digital`, `Observe \| Manual` with lease countdown, Release USB, theme |
| **B** Readings | one chip per enabled analog channel (peak to peak), Δt, 1/Δt, ΔV, Copy. Can be collapsed |
| **C** Plot | analog lanes, digital rows, time axis, cursors, trigger marker, agent window |
| **C1** View bar | `Full \| Agent view`, Cursors, time per division, −, +, Fit. Always below the plot, never on top of it |
| **D** Inspector | tabs HW Config, Measure, Captures, Agent Log, JSON |
| **E** Unsaved bar | Discard, Apply. Only while the form differs from the active configuration |
| **F** Overlays | banner (connection lost, USB released, locked by another holder) directly above the plot, confirm dialog for Release USB, token dialog, toast for success only |

### Layout per display class

| Class | Layout |
|---|---|
| 1, 2 | A on top; B, C, C1 left; D right, 392 px, resizable from 340 px to half the window |
| 3a | as 2, but D is a 420 px drawer below the top bar, closed at first, opened by an **Inspector** button |
| 3b | A in two rows; B, C, C1 above; D below, 46 % high, resizable. Form in two or more columns where they fit, each packed without gaps (lead, `2027-01-03`) |
| 4 | A in two rows; C, then B, then C1; D below, 40 % high. Release USB, Copy, and theme move to a `…` menu. A button fills the screen with C and C1 |
| 5 | one-row A, then only C. B and C1 are hidden; zoom, cursors, Release USB, and theme are in the `…` menu; D is a drawer |

**Banners** (lead decision, `2027-01-02`) stand directly above the plot, below the readings where those are on top. Only the plot gets smaller, so a button never moves away from a pointer that is pressing it. An open drawer does not cover them: they end where it begins. Below 640 px width there is no room for both, so the drawer covers them until it is closed. On an upright phone the buttons of a banner are always in view; its text scrolls if it must.

**The unsaved bar** is the lowest part of D and takes its room from D, so the plot and the form above it stay still when it comes or goes. While D is hidden, it stands below the plot, which then gives way.

`320 px` wide must work without sideways scrolling. Resizing or rotating keeps the capture, zoom, cursors, open tab, unsaved changes, and focus.

## 3. Plot

- **Names:** analog channels are `A`–`D`, as in the API, `scope-cli`, and on the oscilloscope.
- **Lanes:** only enabled channels are shown. Each analog channel has its own lane with its tag (`A 10x ±20 V`; the range at the probe tip, so the 2 V setting with a 10x probe reads ±20 V) in a band above the highest possible peak, so the tag never touches the trace.
- **Many channels:** digital rows shrink to 20 px (18 px on phones), analog lanes to 60 px (48 px); the tag keeps its band. After that the plot scrolls vertically; a fade at its lower edge shows that more follows.
- **Cursors T1/T2:** near-white and dashed with a flag on top. Drag, or arrow keys (Shift for bigger steps). V1/V2 follow the same rules.
- **Trigger marker `T`:** on the right edge, in the colour of the source channel. Dragging it changes the level in the form; it still needs Apply. Locked in Observe.
- **Agent window:** blue edges, hatching, and a label with the tool name in its own band below the rows. It must never look like the cursor selection.
- **Agent view:** draws the coarse minimum/maximum bars that the agent received.

### Smoothness (required)

The preview felt jerky because it redrew about 16 times per second. The product must not.

- Dragging cursors, zooming, panning, and resizing the inspector run at the display's refresh rate: at most `16.6 ms` per frame at 60 Hz with 4 analog channels, 16 digital rows, and 1200 bins.
- Live frames are drawn as they arrive (`acquisition.preview_target_fps`, 30 by default, up to 60). Only the newest frame is drawn; late ones are dropped. A slow connection lowers the frame rate, never the response of the controls.
- A triggered live signal stands still on screen; `t = 0` is the trigger.
- Grid and labels, traces, and cursors are separate layers, so moving a cursor does not redraw the traces.
- While a new envelope loads after zooming, the old one is stretched, not blanked. Requests that are no longer needed are aborted.
- An automated test measures the frame times of cursor dragging and live view with all 20 channels.

## 4. Inspector

- **HW Config → Profile** (lead decision, `2027-01-02`) — first group: a list of the settings profiles, and below it **Save as new**, **Save changes** and **Delete**. Choosing a profile applies it at once; the page asks first when changes wait for Apply, and also when the applied settings are not saved in a profile. Save as new replaces the buttons by a name field with Save and Cancel. Both ways of saving also apply what is still waiting for Apply. Save changes and Delete are off for `Default`, with the reason. Delete asks first and goes back to `Default`. A line says when the settings differ from the saved profile.
- **HW Config** — analog channels (on, range, coupling, probe), digital ports (on, threshold with a slider), trigger (source, mode, edge, level with a slider, position in percent with a slider: 0 % is the left edge), time (sample rate, samples, resolution, resulting capture time). Choices come from `/api/v1/capabilities`. Everything here waits for **Apply**, which sends the complete configuration with `expected_config_revision`. In Observe the form is read-only and explains why, with a button to switch to Manual.
- **HW Config → This browser only** — trigger wait time for Single, and which digital rows to show. These act at once. `scoped` switches digital pins per port only, never one by one.
- **Measure** — the installed measurement plugins, for the whole capture or from T1 to T2. In the live view it explains that measuring needs a capture and offers Single.
- **Captures** — time (with the date if it is not from today), samples, ID, Open. Mentions that the oldest are deleted at the storage limit.
- **Agent Log** — newest first, at most 1000 entries, virtualized. **Show** opens the capture and zooms to the window.
- **JSON** — capture details, or the active configuration in the live view, with Copy.
- **Phase 5** adds a Decode tab and a decode mode. Until then neither is visible.

## 5. Components and Rules

- Switches and buttons act at once; form fields and checkboxes wait for Apply.
- Destructive or interrupting actions ask first (Release USB). Problems are banners or inline messages, never toasts.
- Leaving Manual with unsaved changes is refused with an explanation.
- Every container has loading, empty, error, and data states. First start says "No signal yet" and offers Run and Single.
- Flat groups in Zone A have no box. The selected item has the accent colour **and** a 2 px underline; colour alone is not enough.
- **Resizable seam:** 3 px line, wider grab area, dot grid on the plot side, collapse pill on the inspector side. `role="separator"`, arrow keys.
- No divider under the inspector tabs, and none between Zones D and E.

## 6. Tokens

| Token | Dark | Light |
|---|---|---|
| Zone A surface | `#19202C` | `#FFFFFF` |
| Zones B, D, E surface | `#0B0E14` | `#EEF2F7` |
| Plot | `#19202C` | `#19202C` |
| Text / secondary / muted | `#E6EDF3` / `#CBD5E1` / `#94A3B8` | `#0F172A` / `#334155` / `#526077` |
| Accent / text on accent | `#60A5FA` / `#0B192C` | `#1D4ED8` / `#FFFFFF` |
| Seam | `#64748B` | `#64748B` |
| Live / warning / problem | `#34D399` / `#FBBF24` / `#FB7185` | `#047857` / `#92400E` / `#BE123C` |

- **Plot colours, the same in both themes:** A `#FBBF24`, B `#38BDF8`, C `#F472B6`, D `#4ADE80`, digital `#CBD5E1`, cursors `#F8FAFC`, agent `#60A5FA`. The plot stays dark in the light theme, because the trace colours are too pale on white.
- **Type:** IBM Plex Sans and IBM Plex Mono (`tabular-nums slashed-zero` for all numbers), bundled, never loaded from the internet. 13 px body.
- **Shape:** panels are flush with square corners; small controls have 4 px corners. No shadows or glow.
- **Size:** controls 32 px. In Classes 4 and 5, and with a touch pointer anywhere, at least 44 × 44 px with 8 px between them, and 16 px text in inputs. The seam and cursors have the same grab size.
- **Contrast:** text 4.5:1, control borders and the seam 3:1.

## 7. Open Points for Planning

The design shows things that the API cannot deliver yet. Decide each with the lead before the task that needs it.

1. **Who took a capture.** The Captures tab marks captures as agent or yours, but `CaptureListItem` has no origin. Options: an optional origin on `CaptureRequest` that is stored with the capture, or no mark.
2. **What an agent measured.** `analysis.completed` carries neither channel nor time window, so the log can show the window only for `slice` (`agent.inspection_recorded`). Suggested: add optional `t_start_ns`, `t_end_ns`, and `channels`.
3. **Captures made by Stop.** With `persist: false` they still appear in `GET /api/v1/captures` while they are in memory. Suggested: leave out captures that will not be saved, or mark them so that the UI can.

Designed only in words, and built without a drawing: V1/V2 cursors, token dialog, command palette (`Ctrl+K`), and downloading a capture (JSON tab). The lead looks at each one in the running UI at Gate 4B.

## 8. Changes to Earlier Plans

| Earlier | Now |
|---|---|
| Three blueprints: `app-shell`, `live-workspace`, `capture-inspector` | this one |
| Control rail at the side; bottom sheet on phones | inspector on the right or below, with a resizable seam |
| Separate capture view | the same workspace with another source |
| Decode mode and tab | hidden until Phase 5; Measure instead |
