# What `scope-lab` Does

`scope-lab` turns a USB oscilloscope into a service. One program, `scoped`, owns the oscilloscope. People and AI agents then capture and measure signals through it, from the same machine or from another one.

> **Version 0.1.0 works with simulated hardware only.** You can try every command below without an oscilloscope. The simulated one reacts to the trigger settings like a real one, but nothing is connected to `EXT`. Support for the PicoScope 5444D MSO arrives in `v0.3.0`.

## The Parts

| Part | What it is |
|---|---|
| `scoped` | The daemon. Controls the oscilloscope, stores captures and runs measurements. |
| Browser page | Served by `scoped`: live view, captures, settings and measurements. See the [Web UI Guide](../operation/web-ui-guide.md). |
| `scope-cli` (short: `scope`) | The command-line client. Prints JSON, so it works in scripts and for AI agents. |
| Plugins | Measurements that run inside `scoped`: [voltage](../plugins/basic_voltage.md), [timing](../plugins/timing_edges.md), [digital events](../plugins/gpio_events.md). |

```text
 your firmware ──probes──> oscilloscope ──USB──> scoped ──┬── scope-cli on the same machine
                                                          ├── scope-cli on a server, through SSH
                                                          ├── your browser
                                                          └── any HTTP or WebSocket client
```

## Ideas Worth Knowing

- **A capture is a recording.** Each one gets an ID such as `cap-1798225017283-1`. You can measure it, look at any part of it and download it later, without triggering the oscilloscope again.
- **Time zero is the trigger.** All times are nanoseconds relative to it; negative times are before the trigger.
- **Captures use up to 10 GB of disk space.** Beyond that the oldest are deleted. [Export](../operation/cli-guide.md#export-save-the-raw-data) the ones you want to keep.
- **One capture runs at a time.** Others wait briefly in a queue.
- **Settings for one capture do not stick.** `scope-cli capture --set ...` affects that capture; `scope-cli config --set ...` changes the oscilloscope for everyone, until `scoped` restarts.
- **The manual lock protects your bench.** While someone holds it, nobody else can capture or change settings.

## A First Session

```bash
scoped --driver mock &                              # simulated oscilloscope
scope-cli status --pretty
scope-cli capture --samples 10000
ID=cap-1798225017283-1                              # the capture_id from the line above
scope-cli analyze "$ID" --plugin basic_voltage
scope-cli slice "$ID" --from-ns 0 --to-ns 50000 --bins 20
```

## Next

- [Installation](installation.md)
- [Web UI Guide](../operation/web-ui-guide.md) and [Troubleshooting](../operation/troubleshooting.md)
- [Command-line guide](../operation/cli-guide.md)
- [Remote access](remote-access.md): SSH tunnels and LAN
