# Troubleshooting

What you see, why, and what to do. For the page itself see the [Web UI Guide](web-ui-guide.md); for connections from other machines also [Remote Access](../getting-started/remote-access.md).

Problem messages have a **Details** part with a **Copy** button. It holds an error code and a correlation ID. Add both to a bug report.

The **log of `scoped`** is what it prints in the terminal where it runs. For a service it is `journalctl --user -u scoped`, or `journalctl -u scoped` for the system service.

## The Page Does Not Open

| What you see | Why | What to do |
|---|---|---|
| The browser cannot connect | `scoped` is not running, the port is another one, or the SSH tunnel is closed | Start `scoped`, use the address it prints, open the tunnel again |
| Connection reset or a certificate error, at once | Your address is not in `allowed_cidrs`, or too many connections are open | The log of `scoped` says which; see [Remote Access](../getting-started/remote-access.md#lan-with-https) |
| A certificate warning | The certificate is self-signed, or does not contain the name in the address | Check that it is your certificate; use the name or IP address it was made for |
| `http://` address does not answer on a protected network daemon | With `tls_enabled` only `https://` works | Use `https://` |
| `Page not found` | The address has a typing error | Press **Open the oscilloscope** |
| `This page stopped working` | An error in the page | Press **Reload**; the oscilloscope and captures are not affected. Copy the details into a bug report |

## Sign-In and Permission

| What you see | Why | What to do |
|---|---|---|
| Dialog `Access token needed` | The daemon has a token | Enter the value of `SCOPED_API_TOKEN` of the daemon |
| `This token is wrong` | Typing error, or the token was changed | Copy it again; ask who set it up |
| The dialog comes back after a reload | The page never stores the token | Enter it again |
| Banner `Page address not allowed` | The address in the browser is not in `allowed_origins` | Open the configured address, or add this one to `allowed_origins` and restart |
| Only a line of text with `Disallowed Host header` | The address is not allowed, and `scoped` refuses the page itself | Same as for `Page address not allowed` |

## Connection While You Use It

| What you see | Why | What to do |
|---|---|---|
| Banner `Stale data — reconnecting...`, state `Reconnecting`, **Old data** on the plot | The daemon does not answer: stopped, network or tunnel broken | Check `scoped` and the tunnel. The page reconnects by itself; **Try now** does not wait |
| After a restart of `scoped`, changes of the settings are gone | `scoped` loads the profile that was in use, as it was saved | Save them in a profile: see [Save Your Settings](web-ui-guide.md#save-your-settings) |
| Banner `Applied, but not saved.` | `scoped` could not write the profiles to disk; the settings may be active | Check the disk space and the folder permissions, then save again |
| State `No new data` | No pictures arrive although the daemon answers | Wait; if it stays, check the trigger settings and the log |
| State `Waiting for trigger`, with **Cancel** | **Single** waits for the trigger condition | Change level, source or edge, choose mode `Auto`, or press **Cancel**. A level outside the signal never triggers |
| `No trigger` | The trigger did not happen within the wait time | Same as above, or raise **Wait for Single** under **This browser only** |

## Control and Settings

| What you see | Why | What to do |
|---|---|---|
| Banner `Someone else is in control.` with `Time left` | Another tab, `scope-cli`, or an agent holds **Manual** | Wait for it to end, or ask its user to switch to **Observe**. Closing its tab ends it at once; if that tab only lost its connection, it ends by itself in about 15 seconds. An administrator can use `scope-cli lock release-admin` on the daemon's machine |
| **Manual**, **Single**, **Release USB** or **Acquire USB**, and the form are greyed out | Same | Same |
| `Apply or discard your changes before you leave Manual.` | You pressed **Observe** with unsaved changes | Press **Apply** or **Discard** first |
| The browser asks whether to leave or reload the page | There are unsaved changes | Stay and press **Apply**, or leave and lose them |
| Banner `Applied with warnings.` | The settings are active, but `scoped` has something to say about them | Read the text; change the settings if it matters |
| `You no longer have Manual control.` above **Apply** | The control timed out or `scoped` restarted | Your changes are kept. Press **Manual** again, then **Apply** |
| `The settings changed meanwhile. Your changes are kept.` | Someone else applied settings | Check the values, then **Apply** or **Discard** |
| Banner `Change dropped.` | Someone else's change removed what you were changing | Look at the form and set it again if needed |
| `The oscilloscope does not take this combination of settings.` | For example a high sample rate with 16 bit or many channels | Lower the sample rate or resolution, or switch channels off |
| `Not applied.` | The daemon refused a value; the named field says which | Correct it, then **Apply** |
| Banner `Restart needed.` | A daemon setting was changed that needs a restart | Restart `scoped` when convenient. The banner goes by itself if the old value comes back |
| Banner `Setting rejected.` | `ui.json` or `user.config.json` has a value that is not allowed | Correct the file; the old value stays in use |
| Banner `Some display settings were not used.` | Unknown or wrong keys in the page settings (`ui.json`) | Correct the keys named there |

## Oscilloscope and USB

| What you see | Why | What to do |
|---|---|---|
| Banner `USB released.` (state `No signal` if the live view ran, else `Stopped`) | **Release USB** was pressed, or `scope-cli hardware release` | Close the other program, then press **Acquire USB** |
| Banner `Oscilloscope not ready.` | No device found on USB, or it reported an error | Check the cable, then press **Acquire USB** |
| `Oscilloscope in use` | Another program holds the device | Close that program, then **Acquire USB** |

## Signals

| What you see | Why | What to do |
|---|---|---|
| `No signal yet` | Nothing was captured since the page opened | Press **Run** or **Single** |
| `No channel is on`, `No analog channel is on`, `No digital row to show` | Nothing is switched on, or hidden by **MSO / Analog / Digital** | Switch channels on under **HW Config**, show rows under **This browser only** |
| `clipped` beside a reading | The signal leaves the range | Choose a larger range |
| Voltages 10 times too large or too small | The probe setting does not match the probe | Set **Probe** to `1x`, `10x` or `100x` as on the probe |
| Zoom, Agent view and Measure are greyed out | They need a capture | Press **Single** or **Stop** |
| `This is the last live picture, not a capture` | **Stop** could not take a capture; the sentence says why | Fix that cause, then **Stop** or **Single** again |
| `Coarse picture: details did not load.` | The detail request failed, for example on a bad connection | Zoom again |
| **Single** is greyed out | Not connected, USB released, or someone else is in control | See the banner above the plot |

## Captures

| What you see | Why | What to do |
|---|---|---|
| `Only in memory` under **JSON** | The picture of **Stop** is not saved | Download it there if you want to keep it |
| `Capture not found` | It was deleted (the oldest are removed at the storage limit), never saved, or `scoped` restarted | Press **Back to live view** and take or open another |
| `Bad capture address` | The address was cut or changed | Open the capture from **Captures** |
| Banner `Could not save.`, or `NOT SAVED` in the list | The capture is only in memory: disk full, no permission, or taken without saving (`scope-cli capture --no-persist`) | Download it under **JSON**; check the disk and the folder |
| `No capture list` | The list did not arrive | Press **Try again** |
| `Not copied.` | The browser does not allow the clipboard | Select the text and copy it by hand |
| A download says why it failed | Capture gone, or connection lost | Press **Dismiss** and download again |

## Slow Connection

Over a slow SSH or network connection, live pictures arrive less often. The daemon sends new pictures only as fast as your browser receives them, and skips the others. So what you see is usually less than a second old. On a very slow connection it is as old as one or two pictures take to arrive. Buttons and cursors react at once; anything that needs the daemon takes a round trip.
