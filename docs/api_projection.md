# scope-lab — API Projection (`scoped` Wire Contract)

**Contract Version:** `0.1.0` (all routes below are implemented by `TransportSystem` and served by the `scoped` daemon. Updated under the same-change rule whenever `TransportSystem` routes, wire schemas, or error codes change)  
**Machine-Readable Schemas:**
- `schemas/common.schema.json` — shared enums, error payload, hardware config, sample metadata, plugin & diff types
- `schemas/api.schema.json` — REST `/api/v1/*` request and response DTOs
- `schemas/ws_events.schema.json` — WebSocket `/ws/stream` JSON text event envelopes and client control messages

Generated TypeScript interfaces live in `ui/src/types/generated/` (produced by `scripts/generate_ui.sh` via `json-schema-to-typescript`).

---

## 1. Transport Exposure, Security & Auth Rules

All `/api/v1/*` endpoints and `/ws/stream` flow through a single transport-agnostic `ApiDispatcher` fronted by `AuthMiddleware`.

| `transport.mode` | Listeners & Security Posture | Auth Requirement |
|---|---|---|
| `local` *(default)* | Loopback HTTP/WS (`127.0.0.1:20700`) + `0660` UDS (`/run/scoped/scoped.sock`, fallback `$XDG_RUNTIME_DIR/scoped/scoped.sock` → `/tmp/scoped-<uid>/scoped.sock`). `Host` must be a loopback name (any port) or a name from `allowed_origins`; `Origin` see below. | Off on UDS (`0660` POSIX permissions); **optional** on HTTP/WS if `SCOPED_API_TOKEN` is set in daemon environment. |
| `lan` | Configurable LAN/VPN bind (`bind_host:http_port`). **Fail-closed startup:** `scoped` refuses to start with `TransportErrorCode::InvalidTransportConfig` unless `SCOPED_API_TOKEN` is set **AND** either native OpenSSL TLS (`tls_enabled: true` + `tls_cert_path` + `tls_key_path`) or `behind_tls_proxy: true` is configured. Optional `allowed_cidrs` peer filtering. `Host` must be `bind_host` or a name from `allowed_origins`; `Origin` see below. | **Mandatory** on all HTTP/WS endpoints (`Authorization: Bearer <token>` via constant-time `CRYPTO_memcmp`). UDS remains local-only `0660`. |
| `relay_client` | Post-MVP outbound `wss://` relay seam. Returns `TransportErrorCode::UnsupportedTransportMode` during MVP Phases 0–5. | Outbound mTLS/Bearer (post-MVP). |

The Unix socket serves only `/api/v1/*`: it has no `/ws/stream` and no browser UI, and it skips the `Host`, `Origin`, and `allowed_cidrs` checks.

### Network and connection limits
- `allowed_cidrs` is checked when a TCP connection is accepted. A refused peer is closed at once, before TLS and without an HTTP answer. Every request is checked again, so a list changed while running gives `403 ForbiddenCidr` on a connection that is already open, and an open WebSocket from an address that is no longer allowed is closed.
- Open connections: 512 over TCP (HTTP and WebSocket together), 64 per remote address, 128 on the Unix socket. A connection over a limit is closed at once. Loopback addresses have no per-address limit, and 64 of the 512 are kept for them, so an SSH tunnel still gets in. With `behind_tls_proxy` no address has a limit and nothing is kept.
- Seven LAN machines, or one machine with several addresses, can still take all 448 places open to the network; `allowed_cidrs` is the protection against that.
- Users behind a TCP passthrough proxy or a container bridge share one address, and so its 64 places, unless `behind_tls_proxy` is set.
- `scoped` logs closed connections to stderr: each address and reason once a minute, with the number held back.
- The first request header must arrive within 10 s of connecting, TLS handshake included. A body then has 30 s, and a kept connection may idle 30 s between requests.

### `Host` and `Origin`
Both are checked on every TCP request, including static files and the WebSocket upgrade. A refused request gets `403 ForbiddenOrigin`.

- `Host` is checked first and stops DNS rebinding: a foreign name that points at this machine is refused. A missing, malformed or repeated `Host` is refused too.
- `Origin` may be absent (`scope-cli`, `curl`). Otherwise it must be listed in `allowed_origins`, or be the page's own origin: scheme, host and port match the address in `Host`. This is why the page also works through a forwarded port such as `http://127.0.0.1:8080`.
- The scheme must be `https` with `tls_enabled` or `behind_tls_proxy`, otherwise `http`. A missing port means `443` or `80`. `localhost` and `127.0.0.1` are different origins. `Origin: null` is always refused.
- A proxy that changes `Host` needs its public address in `allowed_origins`.

### WebSocket Auth (`ws-ticket`) Rule
- Long-lived Bearer tokens **must never** appear in URL query strings or browser `localStorage`.
- When auth is active (`status.auth_required === true`):
  1. Browser keeps the operator-entered token strictly **in memory**.
  2. Browser calls `POST /api/v1/auth/ws-ticket` with `Authorization: Bearer <token>`.
  3. Daemon issues a CSPRNG opaque ticket (`ws_ticket_ttl_s = 30`, `single_use: true`).
  4. Browser upgrades WebSocket via `wss://<host>/ws/stream?ticket=<ticket>`.
  5. Missing, expired, or replayed tickets fail upgrade with `401 Unauthorized` (`TransportErrorCode::InvalidWsTicket`).
- `GET /api/v1/ui-config` and the static UI files need no token, in `lan` mode too, so the browser can load the page and ask for the token when the API answers `401`. `allowed_cidrs`, `Host` and `Origin` are still checked.

### Static UI Files
| Request | Answer | `Cache-Control` |
|---|---|---|
| File below `/assets/` (hashed names) | the file, or `404 NotFound` if it is missing | `public, max-age=31536000, immutable` |
| Any other existing file, and `/index.html` | the file | `no-cache` |
| Any other path, such as `/captures/abc` | `index.html` (SPA route) | `no-cache` |

Every response carries `X-Content-Type-Options: nosniff` and `Content-Security-Policy: frame-ancestors 'none'`, so no website can show the page in a frame.

API responses and errors are sent with `Cache-Control: no-store`. `.woff2` files are served as `font/woff2`.

### Request Body & Path Safety
- Request bodies exceeding `max_request_body_bytes` (`1,048,576` B default) fail with `400 BadRequest` (or `413` mapped to `BadRequest`). A too large `Content-Length` is answered before the body is read, and `Expect: 100-continue` gets `100 Continue` only when the body will be read. After refusing a request, `scoped` reads up to 16 MiB more for up to 2 s, so that the answer arrives. Larger or slower uploads can still see a reset.
- Any `capture_id` containing `/`, `\`, `..`, or NUL fails fast with `400 InvalidCaptureId`; all file reads/writes are strictly confined inside `acquisition.data_dir`.
- Every HTTP request accepts an optional `X-Correlation-Id` header (daemon generates one when omitted) and echoes it in response headers and error payloads.

---

## 2. REST API Endpoints (`/api/v1/*`)

| Method & Path | Auth | Idempotent | Request Schema | Response Schema | Primary Bus Command / Action | Expected WS Events |
|---|---|---|---|---|---|---|
| `GET /api/v1/status` | Per mode | Yes | — | `StatusResponse` | Aggregated `AppStatus` + `GetHardwareStatus` + `GetConfigState` | — |
| `GET /api/v1/capabilities` | Per mode | Yes | — | `CapabilitiesResponse` | `GetCapabilities` + `GetAcquisitionLimits` + `ListPlugins` | — |
| `GET /api/v1/config` | Per mode | Yes | — | `HardwareConfigResponse` | `GetHardwareStatus` / active config | — |
| `PUT /api/v1/config` (`?dry_run=true`) | Per mode | With `expected_config_revision` | `UpdateHardwareConfigRequest` | `UpdateHardwareConfigResponse` | `ValidateHardwareConfig` / `ApplyHardwareConfig` | `hardware.config_applied` (when `!dry_run`) |
| `POST /api/v1/capture` | Per mode | With `request_id` | `CaptureRequest` | `CaptureResponse` | `RequestCapture` | `capture.ready` / `capture.failed`, then `capture.persisted` or, if saving fails, `capture.failed` with `capture_id` |
| `POST /api/v1/capture/cancel` | Per mode | Yes | `CancelCaptureRequest` | `CancelCaptureResponse` | `CancelCapture` | `capture.failed` (`CaptureAborted`) |
| `GET /api/v1/captures` | Per mode | Yes | Query: `limit` (`1` to `10000`): only the newest entries. Without it, all. Newest first | `CaptureListResponse` | `ListCaptures` | — |
| `GET /api/v1/captures/{id}` | Per mode | Yes | — | `CaptureMetadataResponse` | `GetCaptureMetadata` | — |
| `GET /api/v1/captures/{id}/envelope` | Per mode | Yes | Query: `t_start_ns`, `t_end_ns`, `bins`, `channels`, `transitions=true`, `source=ui\|agent`, `source_tool` (name shown in `agent.inspection_recorded`) | `EnvelopeResponse` | `GetCaptureEnvelope` / `GetCaptureSlice` | `agent.inspection_recorded` (when `source=agent`) |
| `GET /api/v1/captures/{id}/raw` | Per mode | Yes | Query: `part=bin\|json` (`RawDownloadQuery`) | `application/octet-stream` (`part=bin`) or `CaptureRawSidecar` (`part=json`) | `OpenCaptureRawStream` | — |
| `POST /api/v1/analyze` | Per mode | Yes (pure stateless) | `AnalyzeRequest` | `AnalyzeResponse` *(adds `math_output` in Phase 5 with `diff_channel`)* | `RunAnalysis` | `analysis.completed` |
| `GET /api/v1/lock` | Per mode | Yes | — | `LeaseStatus` | Query active `LeaseLock` | — |
| `POST /api/v1/lock` | Per mode | No (`renew` is idempotent) | `LockRequest` | `LockResponse` | `AcquireLease` / `ReleaseLease` | `lease.changed` |
| `POST /api/v1/lock/force-release` | UDS or Bearer token | Yes | `ForceReleaseLockRequest` | `LockResponse` | `ForceReleaseLease` | `lease.changed` |
| `POST /api/v1/hardware/release` | Per mode | Yes | `HardwareLifecycleRequest` | `HardwareLifecycleResponse` | `ReleaseHardware` | `hardware.released`, `hardware.status_changed` |
| `POST /api/v1/hardware/acquire` | Per mode | Yes | `HardwareLifecycleRequest` | `HardwareLifecycleResponse` | `AcquireHardware` | `hardware.acquired`, `hardware.status_changed` |
| `GET /api/v1/settings-profiles` | Per mode | Yes | — | `SettingsProfileListResponse` | `ListSettingsProfiles` | — |
| `POST /api/v1/settings-profiles/use` | Per mode | Yes | `UseSettingsProfileRequest` | `SettingsProfileChangeResponse` | `UseSettingsProfile` | `hardware.config_applied`, `settings_profiles.changed` |
| `POST /api/v1/settings-profiles/save` | Per mode | With `create: false` | `SaveSettingsProfileRequest` | `SettingsProfileChangeResponse` | `SaveSettingsProfile` | `hardware.config_applied`, `settings_profiles.changed` |
| `POST /api/v1/settings-profiles/delete` | Per mode | No | `DeleteSettingsProfileRequest` | `SettingsProfileChangeResponse` | `DeleteSettingsProfile` | `settings_profiles.changed`, and `hardware.config_applied` for the active profile |
| `GET /api/v1/ui-config` | Public (boot) | Yes | — | `UiConfigResponse` | `GetUiConfig` | — |
| `POST /api/v1/auth/ws-ticket` | Bearer token (when auth enabled) | No | `{}` | `WsTicketResponse` | `AuthMiddleware::issue_ws_ticket` | — |

### Timeout Guidance
- Fast metadata/status/lock/config routes: client timeout `5 s`.
- `POST /api/v1/capture`: set client HTTP timeout to `timeout_ms + 10000 ms` (server enforces `0 < timeout_ms <= capture_timeout_max_ms`, defaulting to `capture_timeout_default_ms = 5000 ms`). Captures run one at a time: a capture that cannot start within `5 s` is withdrawn and returns `503 QueueFull`, so it never runs after its client was told it failed. The `5 s` begins when the request arrives. At most 4 captures may be running or waiting across TCP and UDS; further requests get `503 QueueFull` at once, so other routes stay responsive.
- `POST /api/v1/capture/cancel`: stops the queued or running capture that was submitted with `request_id` (a capture submitted without one cannot be cancelled). `200` means the cancel was accepted; the capture request itself then returns `499 CaptureAborted`, or its normal result if it finished first. Returns `404 CaptureNotFound` when no such capture is queued or running, and `403 LeaseNotOwned` when the capture was submitted with a different `holder_id`.
- Daemon shutdown: clients waiting on a capture receive `499 CaptureAborted` before the connection closes.
- `PUT /api/v1/config` waits up to `5 s` behind a running capture, then returns `504 RequestTimeout` and drops the change. Re-read `GET /api/v1/config` before retrying.
- `POST /api/v1/settings-profiles/*` waits for the oscilloscope like `PUT /api/v1/config`, one change after the other, and then for the disk: client timeout `15 s`. After `504 RequestTimeout` read `GET /api/v1/settings-profiles` before retrying.
- `GET /api/v1/captures/{id}/envelope` returns min/max envelopes only. Add `transitions=true` for `digital_rle`, the list of digital level changes. It holds at most 16,384 entries; `digital_rle_truncated: true` means it covers only the start of the window, so request a shorter window for the rest.
- `POST /api/v1/analyze` and `GET /api/v1/captures/{id}/envelope`: client timeout `15 s` (cancellable via `AbortController` on browser zoom/pan).

### Raw Capture File (`.bin`)
`GET /api/v1/captures/{id}/raw?part=bin` returns the file that `scoped` saves as `<capture_id>.bin` (`bin_format: "soa_int16_le_v1"`). All fields are little-endian.

| Offset | Type | Field | Description |
|---|---|---|---|
| `0` | `char[8]` | `magic` | `SCOPBIN1` |
| `8` | `uint32` | `version` | `1` |
| `12` | `uint32` | `header_size` | `64` |
| `16` | `uint64` | `num_samples` | Samples per channel |
| `24` | `uint64` | `plane_stride_bytes` | Distance between channel blocks (`2 * num_samples`, rounded up to a multiple of 64) |
| `32` | `uint32` | `analog_channel_mask` | Bit 0 = `A` … bit 3 = `D` |
| `36` | `uint32` | `digital_port_mask` | Bit 0 = `PORT0`, bit 1 = `PORT1` |
| `40` | `uint8` | `resolution_bits` | ADC resolution |
| `48` | `uint64` | `trigger_index` | Sample index of the trigger (`t = 0`) |

- After the header comes one block of `num_samples` `int16` values per enabled channel: analog `A`–`D`, then `PORT0` and `PORT1`. Each block starts at `64 + n * plane_stride_bytes`.
- Analog volts: `raw * volts_per_count + offset_volts`, with the `ChannelScale` from the JSON sidecar.
- Digital samples hold the port's 8 pins in bits 0–7, lowest pin first.

---

## 3. Idempotency, Revision Safety & Control Arbitration

### 3.1 Capture `request_id` Deduplication
- Callers may pass an optional `request_id` (1–128 chars) on `POST /api/v1/capture`.
- `AcquisitionSystem` maintains a bounded LRU + TTL cache (`request_id_cache_size = 64`, `request_id_ttl_s = 300`).
- If a flaky SSH/LAN/WAN retry arrives with the same `request_id`:
  - **In-flight capture:** attaches to the existing capture instead of re-arming hardware, returning the same `CaptureResponse` once complete (`deduplicated: true`).
  - **Completed within TTL:** immediately returns the cached `CaptureResponse` with `deduplicated: true`.
  - **Failed capture:** not cached as a success; caller may retry with a fresh `request_id`.

### 3.2 Capture Retention
- Persisted captures may use `acquisition.capture_storage_limit_mb` (default `10240` MiB, `0` = unlimited). Beyond that, the oldest are deleted automatically and their routes return `404 CaptureNotFound`. Downloads already in progress finish. Copy captures you want to keep.

### 3.3 Optimistic Concurrency (`expected_config_revision`)
- Every successful `PUT /api/v1/config` (non-dry-run) monotonically increments `config_revision`.
- `PUT /api/v1/config` and `POST /api/v1/capture` accept optional `expected_config_revision`.
- `num_samples` and `config` on `POST /api/v1/capture` apply to that capture only. They change neither `GET /api/v1/config` nor `config_revision`, and the response carries the revision that was active. Use `PUT /api/v1/config` to change the oscilloscope for all captures, until `scoped` restarts; a [settings profile](#36-settings-profiles) lasts longer.
- If supplied and unequal to the active `config_revision`, hardware is not touched and the daemon returns `409 Conflict` (`HardwareErrorCode::ConfigRevisionMismatch`).

### 3.4 `Observe` / `Manual` Lease Arbitration
- Default mode is `observe`: browser control rail is read-only; agent captures pause preview cleanly, capture a block, and resume preview.
- Acquiring `manual` via `POST /api/v1/lock` (`action: "acquire"`) grants exclusive write control to `holder_id` (optionally tied to `ws_client_id`).
- While `manual` is active, foreign mutating `PUT /api/v1/config` or `POST /api/v1/capture` requests fail fast with `409 Conflict` (`HardwareErrorCode::ManualLockActive`).
- `POST /api/v1/hardware/release` and `/hardware/acquire` are refused the same way. `HardwareLifecycleRequest` takes an optional `holder_id`, with the same rules as in the config request. There is no exception for the Unix socket; an admin ends the lock first (`scope-cli lock release-admin`).
- The three `POST /api/v1/settings-profiles/*` routes as well, also for a profile that is not active.
- Automatic expiry reverts `manual` → `observe` after `manual_lock_idle_timeout_s` (`300 s`, CI `5 s`) of inactivity, or `ws_disconnect_grace_s` (`15 s`, CI `2 s`) after the lock-holding WS client disconnects.
- `lease.changed` is also sent when the holder renews the lease (`reason: "renewed"`), directly or through a change or capture. A renewal is announced only if it moves the end by at least `1 s`, so there is at most one per second.
- `LeaseStatus.acquired_at_ns` and `expires_at_ns` are Unix time in nanoseconds; use `remaining_s` when the client clock may differ from the daemon's.
- `POST /api/v1/lock/force-release` allows admin recovery over UDS or with a valid `SCOPED_API_TOKEN`.

### 3.5 Request Source and Temporary Captures
- `CaptureRequest` and `AnalyzeRequest` take an optional `source`: `ui` or `agent`. It is a label that the client declares, never used for access control. Other values are a `400 BadRequest`. `scope-cli` always sends `agent`.
- A capture keeps its `source` in the JSON sidecar. `CaptureListResponse` items, `CaptureMetadataResponse`, `CaptureRawSidecar` and `capture.ready` return it; it is absent when unknown. A `request_id` retry keeps the first request's `source`.
- `temporary: true` (in list items, metadata and `capture.ready`) means that the capture is only in memory and will not be saved: `persist: false`, persistence switched off, a failed write, or files deleted by the storage limit. It is `false` while a capture is still being written. Temporary captures are listed like the others.
- `save_failed: true` (in list items and metadata, only sent when true) means that the capture should have been saved, but writing it failed or the storage limit deleted its files. It separates these from captures that were never to be saved. `capture.ready` never carries it, because it is sent before the write ends; a failed write follows as `capture.failed` with a `capture_id`.

### 3.6 Settings Profiles
A settings profile is a named `AcquisitionConfig` that `scoped` keeps on disk for all clients. It has nothing to do with the device profile (`profile_id`) or the connection profiles of `scope-cli`.

- **`Default`** is built in and comes first in the list: channel A on, DC, 1x, ±10 V, trigger mode `auto`. It cannot be changed or deleted.
- **`use`** applies a profile and makes it the active one.
- **`save`** applies `config`, stores what the oscilloscope accepted, and makes that profile active. `create: true` refuses an existing name, `create: false` a missing one.
- **`delete`** of the active profile applies `Default` first. If that fails, the profile stays.
- All three answer with the new list and the active `config` and `config_revision`. Errors of the oscilloscope come back unchanged, with `field_path`.
- **`PUT /api/v1/config` changes no profile and not the active name.** Compare the `config` of the active profile with `GET /api/v1/config` to see whether they still match.
- **Names:** 1 to 64 characters, without control characters, line breaks or characters that change the text direction (`U+2028`–`U+202E`, `U+2066`–`U+2069`); blanks around them are cut off. Names that differ only in the case of ASCII letters are the same. At most 100 profiles besides `Default` can be created; a file that already holds more is loaded in full.
- **Start:** `scoped` applies the profile that was active last before it accepts requests. If the oscilloscope refuses it, `Default` is active and `GET /api/v1/status` reports `config` as `degraded` with the reason, until a change of the profiles is saved. The stored profiles stay. If nothing of the profile file could be used, the status also has `settings_profiles_unread` (`message`, and `read_at_ns` to tell one start from another) until the next change of the profiles.
- **File:** `settings_profiles_path` in `config/systems/config.json` (default `var/settings_profiles.json`), or `settings/settings_profiles.json` below `SCOPED_DATA_DIR`; mode `0600`. A damaged file, or one from a newer `scoped`, is renamed to `settings_profiles.json.broken-1` (then `-2`, ...) and reported in the same way; the profiles in it that can be read are kept.

---

## 4. WebSocket `/ws/stream` Protocol

### 4.1 Connection Lifecycle & Backpressure
- **Snapshot-then-stream:** Clients fetch `/api/v1/ui-config`, `/api/v1/status`, `/api/v1/capabilities`, and `/api/v1/config` on initial load and after every reconnect, then apply `/ws/stream` updates.
- **Restart needed:** `restart_required` in the status and `fields` of `config.requires_restart` are the same list: every setting (`system.field`) that needs a restart and differs between the files and what runs. The event is sent when the list changes; empty means that no restart is needed any more. A refused file leaves its part of the list as it was. The status leaves the list out only if the config system did not answer; clients then keep what they had.
- **Heartbeats:** Server sends RFC 6455 Ping frames at least every `ws_heartbeat_interval_s` (`15 s`, CI `2 s`) and disconnects silent peers after `ws_heartbeat_timeout_s` (`30 s`, CI `5 s`), emitting `TransportClientDisconnected` on the internal bus.
- **Preview subscription:** Preview is off after connecting. Send `{"type":"subscribe","preview_enabled":true}` to receive binary preview frames and `false` to stop them. The oscilloscope previews only while at least one client is subscribed, at `acquisition.preview_target_fps` (default `30`). With trigger mode `auto` and `auto_trigger_ms` above `0`, a picture comes without a trigger after `auto_trigger_ms`. Otherwise a picture that waits for its trigger gives up after `5 s`, and the next one starts. When the last client unsubscribes, a waiting picture ends at once and `hardware_state` goes back to `idle`.
- **Preview mailbox:** Each WS client owns a strict **1-slot drop-oldest** binary preview mailbox so slow SSH/LAN clients never back-pressure `HardwareSystem` or `AcquisitionSystem`.
- **Preview flow control:** After each preview the server sends a Ping frame with the number of that preview as its payload. The Pong, which every WebSocket client sends by itself, confirms all previews up to that number. The server allows between 1 and 8 unconfirmed previews: more while Pongs return within `400 ms`, fewer when they are late (so a round trip above `400 ms` gets one preview at a time). Until then the newest preview waits in the mailbox, so pictures stay current even when a tunnel buffers megabytes. Text events never wait for a Pong. A client that does not answer Pings gets one preview and no more.
- **No send delay:** `scoped` sets `TCP_NODELAY` on every TCP connection, so frames leave one by one instead of in clumps.
- **Application ping:** Send `{"type":"ping","client_ts_ms":N}` (`N` is a non-negative integer) to measure the round trip. Only that client gets a `pong` event with the same `client_ts_ms`. It waits in the client's bounded text queue with the other events, so the oldest are dropped when a client does not read.

### 4.2 JSON Text Event Envelope (`schemas/ws_events.schema.json`)
Every server-to-client text frame conforms to `WsServerEvent`:

```json
{
  "type": "agent.inspection_recorded",
  "source": "acquisition",
  "timestamp_ns": 1733900000000000000,
  "correlation_id": "corr-0192...",
  "payload": {
    "capture_id": "cap-20261211-0001",
    "t_start_ns": -50000,
    "t_end_ns": 50000,
    "channels": ["A", "PORT0"],
    "bins": 1200,
    "source_tool": "scope-cli slice"
  }
}
```

`capture.failed` has two meanings:
- Without `capture_id`: the capture did not happen.
- With `capture_id` and the error `PersistenceFailed`: the capture succeeded, `capture.ready` was sent before, but it could not be saved. It stays in memory only, until newer captures replace it. `request_id` is present if the request had one. Do not treat the capture request as failed.

`analysis.completed` also carries:
- `t_start_ns`, `t_end_ns`: the window that was analysed (the whole capture when the request gave none).
- `channels`: the channels, pins (`D3`) or ports (`PORT0`) the plugin was asked to use, from its `channel`, `reference_channel` and `pins` parameters, or the default `channel`. Absent when the parameters name none.
- `source`: the request's `source`, when it had one.

| Stream Topic (`type`) | Projected Bus Event(s) | Payload Definition (`ws_events.schema.json`) |
|---|---|---|
| `hello` | Connection established (`TransportSystem`) | `WsHelloPayload` |
| `hardware.status_changed` | `HardwareStatusChanged` | `WsHardwareStatusChangedPayload` |
| `hardware.config_applied` | `HardwareConfigApplied` | `WsHardwareConfigAppliedPayload` |
| `hardware.released` | `HardwareReleased` | `WsHardwareReleasedPayload` |
| `hardware.acquired` | `HardwareAcquired` | `WsHardwareAcquiredPayload` |
| `lease.changed` | `LeaseChanged` | `WsLeaseChangedPayload` |
| `capture.ready` | `CaptureReady` | `WsCaptureReadyPayload` |
| `capture.persisted` | `CapturePersisted` | `WsCapturePersistedPayload` |
| `capture.failed` | `CaptureFailed` / `BlockCaptureFailed` | `WsCaptureFailedPayload` |
| `agent.inspection_recorded` | `AgentInspectionRecorded` | `WsAgentInspectionRecordedPayload` |
| `analysis.completed` | `AnalysisCompleted` | `WsAnalysisCompletedPayload` |
| `config.changed` | `ConfigChanged` / `UiConfigUpdated` | `WsConfigChangedPayload` |
| `config.requires_restart` | `ConfigRequiresRestart` | `WsConfigRequiresRestartPayload` |
| `config.rejected` | `ConfigRejected` | `WsConfigRejectedPayload` |
| `settings_profiles.changed` | `SettingsProfilesChanged`: read `GET /api/v1/settings-profiles` again | `WsSettingsProfilesChangedPayload` |
| `pong` | Client `ping` (`TransportSystem`, to that client only) | `WsPongPayload` |
| `error` | Stream-scoped `ApiError` | `WsErrorPayload` |

### 4.3 Binary `int16_t` Envelope Frame Layout (Little-Endian)
Binary WS frames deliver live preview (`frame_kind = 1`) and capture (`frame_kind = 2`) envelopes without JSON serialization overhead, structured for direct `DataView` / `Int16Array` / `Uint16Array` zero-copy decoding.

#### Fixed Header (`40` bytes, offsets `0..39`)

| Offset | Size (B) | Type (LE) | Field | Description |
|---|---|---|---|---|
| `0` | `4` | `uint32_t` | `magic` | ASCII `"SCPF"` (`[0x53, 0x43, 0x50, 0x46]`, uint32 LE `0x46504353`) |
| `4` | `2` | `uint16_t` | `version` | Wire frame format version (`1`) |
| `6` | `1` | `uint8_t` | `frame_kind` | `1` = `preview_envelope`, `2` = `capture_envelope` |
| `7` | `1` | `uint8_t` | `analog_mask` | Enabled analog bitmask: bit 0 = `A`, bit 1 = `B`, bit 2 = `C`, bit 3 = `D` (`N_a = popcount(analog_mask) <= 4`) |
| `8` | `2` | `uint16_t` | `digital_mask` | Enabled MSO digital pin bitmask (`D0..D15`). If `!= 0`, digital envelope payload follows analog payload. |
| `10` | `2` | `uint16_t` | `flags` | Bit 0 = `clipped_any`, Bit 1 = `trigger_fired`, Bits 2..15 = `0` (reserved) |
| `12` | `4` | `uint32_t` | `bin_count` | Number of bins `B` per enabled channel (`B >= 1`) |
| `16` | `8` | `uint64_t` | `capture_id_hash` | FNV-1a 64-bit hash of `capture_id`, or `0` for live preview frames |
| `24` | `8` | `int64_t` | `t_start_ns` | Window start timestamp in nanoseconds relative to trigger (`t = 0`) |
| `32` | `8` | `int64_t` | `t_end_ns` | Window end timestamp in nanoseconds relative to trigger (`t = 0`) |

#### Per-Channel Scale Table (`16 * N_a` bytes, starting at offset `40`)
Emitted in ascending bit order of `analog_mask`. Each `ChannelScaleRecord` is `16` bytes (8-byte aligned):

| Rel. Offset | Size (B) | Type (LE) | Field | Description |
|---|---|---|---|---|
| `+0` | `4` | `float32` | `volts_per_count` | Volts per ADC count (already multiplied by `probe_attenuation`) |
| `+4` | `4` | `float32` | `offset_volts` | DC offset in volts (after attenuation) |
| `+8` | `2` | `int16_t` | `clip_low` | Lower ADC clip threshold (e.g. `-32512`) |
| `+10` | `2` | `int16_t` | `clip_high` | Upper ADC clip threshold (e.g. `32512`). `volts_per_count * clip_high` is the range at the probe tip (`range_mv / 1000 * probe_attenuation`): the browser UI draws the scale from it, so every driver must keep this |
| `+12` | `1` | `uint8_t` | `channel_index` | `0 = A`, `1 = B`, `2 = C`, `3 = D` |
| `+13` | `1` | `uint8_t` | `probe_attenuation` | `1`, `10`, or `100` (echoed for UI attenuation badge) |
| `+14` | `1` | `uint8_t` | `channel_flags` | Bit 0 = `clipped`, Bit 1 = `ac_coupled`, Bits 2..7 = `0` |
| `+15` | `1` | `uint8_t` | `reserved` | `0` |

#### Analog Min/Max Payload (`4 * N_a * B` bytes, starting at offset `40 + 16 * N_a`)
- Guaranteed 4-byte aligned for direct `new Int16Array(buffer, offset, 2 * B)` slicing.
- Channels appear sequentially in ascending `analog_mask` bit order.
- Each channel contains `B` interleaved `(min_raw: int16_t, max_raw: int16_t)` pairs (`2 * B` `int16_t` values).
- Conversion to volts: `v = raw * volts_per_count + offset_volts`.

#### Digital Envelope Payload (`6 * B` bytes when `digital_mask != 0`, starting at offset `40 + 16 * N_a + 4 * N_a * B`)
- Guaranteed 2-byte aligned for direct `new Uint16Array(buffer, offset, 3 * B)` slicing.
- Contains `B` consecutive triples `(low_mask: uint16_t, high_mask: uint16_t, toggle_mask: uint16_t)`.
  - Bit `k` (`0..15`) corresponds to digital pin `Dk`.
  - `low_mask` bit `k` = `1` if `Dk` sampled `0` in that bin; `high_mask` bit `k` = `1` if `Dk` sampled `1`; `toggle_mask` bit `k` = `1` if `Dk` transitioned at least once in that bin.

#### Exact Total Byte Length Validation
Decoders MUST reject frames whose byte length does not equal:

```text
expected_bytes = 40 + (16 * N_a) + (4 * N_a * B) + (digital_mask != 0 ? 6 * B : 0)
```

---

## 5. Error Payload & Catalog

All non-2xx REST responses and WS `error` events return `ApiError` (`schemas/common.schema.json#/definitions/ApiError`), with `severity` set to `"recoverable" | "degraded" | "fatal"` matching the `Recoverable` / `Degraded` / `Fatal` Severity column in §5.1–§5.5:

```json
{
  "code": "ManualLockActive",
  "message": "Browser holds exclusive Manual write lease (holder: browser-1)",
  "source": "hardware",
  "correlation_id": "corr-0192...",
  "severity": "recoverable"
}
```

- **`field_path` (optional):** the field of an `AcquisitionConfig` that was refused, as a path below `config`: `channels[1].range_mv`, `trigger.threshold_v`, `num_samples`. The index is the position in the request. It comes with `ConfigInvalid`, with `BadRequest` for a malformed config, and with refused captures. It is left out when no single field is to blame, for example when too many channels are on for the resolution, when nothing is enabled, or when the trigger source is switched off. Only the first problem is reported.

- **Log:** `scoped` writes one line on stderr for each answer with status `400` or higher, with the method, path, status, code and `correlation_id`: `[transport] refused PUT /api/v1/config: 409 ManualLockActive (corr-12)`. Query strings, bodies and tokens are never written. At most 20 lines in 10 s; a further line then counts the others. A `401` is left out when the request had no `Authorization` header, because every page asks that way before the user enters the token.

### 5.1 App, System & Config Errors
| Code | HTTP | Severity | Meaning | Typical Recovery |
|---|---|---|---|---|
| `ConfigNotFound` | — | Fatal | `config/app.config.json` missing | Fix `--config` path or restore default config |
| `ConfigInvalid` (`app`) | — | Fatal | Top-level app config malformed | Fix JSON syntax/schema and restart `scoped` |
| `SystemInitFailed` | — | Fatal | One or more systems failed `initialize()` | Inspect startup log `message`/`source`; fix offending system config |
| `InvalidArgument` | — | Fatal | Unknown, repeated, or incomplete command-line flag | See `scoped --help` |
| `SystemStartFailed` / `SystemStopFailed` | — | Fatal | A system failed `start()` or `stop()` (for example, port or socket in use) | Inspect the named system in `message` |
| `AlreadyRunning` / `NotRunning` | — | Fatal | Invalid app lifecycle transition | Caller lifecycle check |
| `InitFailed` / `StartFailed` / `StopFailed` / `InvalidState` | — | Fatal | Universal `ISystem` lifecycle failure | Inspect `source` and daemon log |
| `FileNotFound` / `ParseError` / `InvalidSchema` / `UnknownKey` / `NotWhitelisted` / `TypeMismatch` / `ValidationFailed` / `IoError` / `MissingRequired` / `EnumViolation` | — | Recoverable / Fatal | `ws-config-cpp23` validation or Tier-2 whitelist failure, at startup (fatal) or on hot reload (`config.rejected` event) | Fix offending field named in `message`/`source` |

#### `SettingsProfileErrorCode` (`source: "config"`)
| Code | HTTP | Severity | Meaning | Typical Recovery |
|---|---|---|---|---|
| `SettingsProfileNotFound` | `404` | Recoverable | No profile has this name | Query `GET /api/v1/settings-profiles`; to create one, send `create: true` |
| `SettingsProfileExists` | `409` | Recoverable | `create: true` with a name that is taken | Choose another name, or send `create: false` to change that profile |
| `SettingsProfileBuiltIn` | `409` | Recoverable | `Default` cannot be changed or deleted | Save under another name |
| `SettingsProfileNameInvalid` | `400` | Recoverable | Empty or too long name, control characters (see [above](#36-settings-profiles)), or invalid UTF-8 | Choose another name |
| `SettingsProfileLimitReached` | `409` | Recoverable | There are already 100 profiles | Delete one |
| `SettingsProfileNotSaved` | `500` | Degraded | The disk refused the change. The stored profiles are as before, but the settings may already be active on the oscilloscope: `message` says which | Check disk space and permissions, then repeat |

### 5.2 `HardwareErrorCode` (`source: "hardware"`, lock errors `"hardware.lease_lock"`)
| Code | HTTP | Severity | Meaning | Typical Recovery |
|---|---|---|---|---|
| `DeviceNotFound` | `503` | Degraded | No matching USB oscilloscope detected | Connect PicoScope 5444D MSO or start with `--driver mock` |
| `DeviceBusy` | `503` | Degraded | USB handle owned by another process (e.g., PicoScope 7) | Close PicoScope 7, then call `POST /api/v1/hardware/acquire` |
| `HardwareReleased` | `409` | Degraded | USB hardware intentionally released for external tool | Call `POST /api/v1/hardware/acquire` when ready |
| `DriverError` | `502` | Degraded | Underlying SDK (`libps5000a`) returned an unexpected error | Inspect SDK code in `message`; re-acquire hardware if persistent |
| `ManualLockActive` | `409` | Recoverable | Browser holds exclusive `Manual` write lease | Wait for `Observe` switch or idle timeout, or use `POST /api/v1/lock/force-release` |
| `LeaseNotOwned` | `403` | Recoverable | Caller tried to release/renew another session's lease | Refresh `GET /api/v1/status`; do not mutate foreign lease |
| `ConfigInvalid` | `400` | Recoverable | Requested channel/timebase/trigger exceeds device capabilities | Check `GET /api/v1/capabilities` or `PUT /api/v1/config?dry_run=true` |
| `ConfigRevisionMismatch` | `409` | Recoverable | `expected_config_revision` does not match active revision | Re-read `GET /api/v1/config` and retry with updated revision |
| `CaptureTimeout` | `504` | Recoverable | Trigger did not fire within `timeout_ms`; watchdog aborted. Not `408`, which browsers answer by sending the request again | Check trigger source/threshold/auto-trigger or raise `timeout_ms` |
| `CaptureAborted` | `499` | Recoverable | Capture cancelled by shutdown, `release`, or caller cancel | Re-issue capture once hardware is idle |
| `ProfileLoadFailed` | `500` | Degraded | Static device profile JSON malformed or unreadable | Fix `config/profiles/*.json`; live hardware falls back with `profile_matched: false` |
| `QueueFull` | `503` | Recoverable | Hardware command queue saturated | Back off and retry with a fresh correlation ID |

### 5.3 `AcquisitionErrorCode` (`source: "acquisition"`)
| Code | HTTP | Severity | Meaning | Typical Recovery |
|---|---|---|---|---|
| `SampleLimitExceeded` | `400` | Recoverable | Requested samples exceed `max_samples_per_capture` | Reduce sample count/duration or raise configured ceiling |
| `TimeoutOutOfRange` | `400` | Recoverable | `timeout_ms <= 0` or `> capture_timeout_max_ms` | Supply `timeout_ms` in `(0, capture_timeout_max_ms]` |
| `NoFreeSlab` | `503` | Recoverable | All capture slabs currently pinned by in-flight operations | Retry shortly once active analysis/persistence completes |
| `CaptureNotFound` | `404` | Recoverable | `capture_id` not in RAM ring buffer or `data_dir` | Query `GET /api/v1/captures` or trigger a new capture |
| `InvalidCaptureId` | `400` | Recoverable | `capture_id` contains disallowed characters (`/`, `\`, `..`, NUL) | Pass a valid daemon-issued `capture_id` |
| `InvalidViewport` | `400` | Recoverable | `t_start_ns >= t_end_ns` or invalid `bins` count | Fix viewport bounds and retry |
| `InvalidChannel` | `400` | Recoverable | Referenced analog/digital channel is disabled or out of range | Check capture metadata for enabled channels |
| `PersistenceFailed` | `500` | Degraded | Disk write to `data_dir` failed (RAM copy remains valid) | Check disk space/permissions on `data_dir` |
| `QueueFull` | `503` | Recoverable | Acquisition command queue saturated, or the capture could not start within `5 s` because another was running (it was withdrawn) | Back off and retry |

### 5.4 `AnalysisErrorCode` (`source: "analysis"`)
| Code | HTTP | Severity | Meaning | Typical Recovery |
|---|---|---|---|---|
| `PluginNotFound` | `404` | Recoverable | Requested plugin ID is not compiled into `scoped` | Query `GET /api/v1/capabilities` or rebuild with `-DSCOPED_PLUGIN_<NAME>=ON` |
| `PluginDisabled` | `403` | Recoverable | Plugin compiled in but excluded by runtime `enabled_plugins` | Enable plugin in `config/systems/analysis.json` or `config/user.config.json` |
| `InvalidPluginParams` | `400` | Recoverable | Plugin parameter object missing required fields or out of range | Match plugin `params_schema` from `GET /api/v1/capabilities` |
| `MissingInputChannel` | `400` | Recoverable | Required analog/digital channel absent from target capture | Re-capture with required channels enabled |
| `PluginExecutionFailed` | `500` | Recoverable | Plugin returned an internal computation failure | Inspect `message`/`source`; verify capture data validity |
| `QueueFull` | `503` | Recoverable | Analysis worker queue saturated | Back off and retry |

### 5.5 `TransportErrorCode` (`source: "transport"`)
| Code | HTTP | Severity | Meaning | Typical Recovery |
|---|---|---|---|---|
| `PortmapCollision` | — | Fatal | Requested port owned by another active `portmap` entry | Stop conflicting service or change `transport.http_port` |
| `InvalidTransportConfig` | — | Fatal | `lan` mode missing `SCOPED_API_TOKEN`, TLS/`behind_tls_proxy`, or valid CIDR/cert | Fix `config/systems/transport.json` / env and restart |
| `UnsupportedTransportMode` | — | Fatal | `relay_client` selected before post-MVP relay exists | Set `transport.mode` to `"local"` or `"lan"` |
| `BindFailed` | — | Fatal | Failed to bind HTTP/HTTPS listener or UDS path | Check permissions/existing socket and restart |
| `Unauthorized` | `401` | Recoverable | Missing or invalid `Authorization: Bearer` token | Set `SCOPED_TOKEN` / `--token` or sign in via browser auth modal |
| `InvalidWsTicket` | `401` | Recoverable | Missing, expired, or already-consumed `/ws/stream` ticket | Request fresh ticket via `POST /api/v1/auth/ws-ticket` and reconnect |
| `ForbiddenCidr` | `403` | Recoverable | Peer IP outside configured `allowed_cidrs` (only on a connection opened before the list changed; new ones are closed at once) | Connect from allowed subnet or update `allowed_cidrs` |
| `ForbiddenOrigin` | `403` | Recoverable | Disallowed `Host` or `Origin` header | Access via configured loopback/LAN origin |
| `BadRequest` | `400` / `405` | Recoverable | Malformed JSON body, missing query param, or body too large (`400`); HTTP method not allowed for the route (`405`) | Fix request payload per `schemas/api.schema.json` |
| `RequestTimeout` | `504` | Recoverable | Backend system did not respond within HTTP request deadline | Retry with fresh correlation ID (or same `request_id` for capture) |
| `NotFound` | `404` | Recoverable | Unknown API route | Check REST table in Section 2 |

---

## 6. UI Runtime Configuration (`config/ui.json`)

- **Serving & watching:** `TransportSystem` serves `config/ui.json` at `GET /api/v1/ui-config`. `ConfigSystem` watches `config/ui.json` and publishes field-level `config.changed` events (`target: "ui"`) bridged onto `/ws/stream`.
- **Unknown keys:** `UiConfigResponse.unknown_keys` lists the keys in `config/ui.json` that `scoped` does not know and ignores; it is empty when the file is fine. When an edit changes only this list, `config.changed` (`target: "ui"`) has empty `diffs`; fetch `/api/v1/ui-config` again.
- **Refused file:** after a `config.rejected` with `target: "ui"`, `scoped` keeps the settings it had, and `GET /api/v1/ui-config` does not say that the file is refused. The next accepted reload always sends `config.changed` (`target: "ui"`), with empty `diffs` if the file is as before.
- **Tier-1 defaults:** `theme: "dark"`, `default_view_mode: "full"`, `activity_log_limit: 1000`, `stream_max_fps: 60`, `ruler_units: "auto"`, `activity_log_collapsed: false`.
- **Tier-2 `localStorage` whitelist:** Only `theme`, `default_view_mode`, `ruler_units`, and `activity_log_collapsed` may be overridden by the browser user; unknown Tier-2 keys reject loudly and surface an error, and unknown Tier-1 keys display a persistent degraded-config banner while falling back to defaults.
