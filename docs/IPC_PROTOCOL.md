# Plugin worker IPC protocol (version 1.0)

The host and `plugin_worker.exe` communicate over a duplex named pipe created
with a DACL that admits only the current user and system/admin. Remote clients
are rejected (`PIPE_REJECT_REMOTE_CLIENTS`). The worker opens the pipe by name;
no unrelated handles are inherited.

## Frame header (24 bytes, little-endian)

| Offset | Field | Type | Notes |
|---:|---|---|---|
| 0 | magic | uint32 | `0x57444754` ("WDGT") |
| 4 | major | uint16 | 1 |
| 6 | minor | uint16 | 0 |
| 8 | message_type | uint32 | see below |
| 12 | payload_bytes | uint32 | at most 1 MiB |
| 16 | sequence | uint64 | strictly increasing per sender/session |

Fields are serialized explicitly. A C struct is never written directly.

## Message types

`HELLO(1)`, `HELLO_ACK(2)`, `READY(3)`, `CREATE(4)`, `CREATE_RESULT(5)`,
`RESIZE(6)`, `RENDER(7)`, `SCENE(8)`, `UPDATE_DATA(9)`, `EVENT(10)`,
`CONFIGURE(11)`, `DESTROY(12)`, `HEARTBEAT(13)`, `ERROR(14)`, `SHUTDOWN(15)`,
`PING(16)`, `PONG(17)`, `RESULT(18)`.

Every JSON payload has `"session"` (uint32). The handshake is:

```text
worker  HELLO      {session, version, pid, abi_major, abi_minor, sandboxed}
host    HELLO_ACK  {session, host_minor, max_payload}
worker  READY      {session, plugin_id, abi_major, abi_minor, entry}
```

The worker loads the DLL after `HELLO_ACK`, so a blocking/crashing `DllMain`
becomes a handshake timeout rather than an unexplained hang.

## Commands and responses

- `CREATE`: `{session, instance, generation, width, height, dpi, settings}`
  → `CREATE_RESULT` or `ERROR`.
- `RENDER`: `{session, instance, generation}` → `SCENE`.
- `RESIZE`: `{session, instance, generation, width, height, dpi}`.
- `UPDATE_DATA`: `{session, instance, kind, valid, value, time_ms, unit}`.
- `EVENT`: `{session, instance, type, button, x, y}`.
- `CONFIGURE`: `{session, instance, settings}`.
- `DESTROY`: `{session, instance}` → `RESULT {action:"destroy"}`.
- `SHUTDOWN` → `RESULT {action:"shutdown"}` then process exit.
- `PING`/`PONG` heartbeat every 5 seconds; `ERROR` carries
  `{session, stage, code, message}`.

`SCENE` is a `scene::Envelope`:

```json
{
  "session": 123,
  "instance": "clock",
  "generation": 7,
  "scene": {
    "clear": [0, 0, 0, 0],
    "commands": [
      {"op":"round_rect","x":0,"y":0,"w":240,"h":120,"radius":10,
       "color":[0.09,0.11,0.13,0.85]},
      {"op":"text","x":12,"y":12,"w":216,"h":96,"text":"hello",
       "font":"Segoe UI","size":16,"weight":400,"align":"left",
       "color":[1,1,1,1]}
    ]
  }
}
```

## Limits and validation

- Payload ≤ 1 MiB; frame header 24 bytes; short headers/payloads are errors.
- Scene commands ≤ 4096; text ≤ 64 KiB per string; image paths are safe
  relative paths (no drive, `..`, ADS, reserved names or control characters).
- Coordinates must be finite and within ±1,000,000 DIP; colors within 0..1;
  font sizes 1..512; opacity 0..1; unknown operations/fields are rejected.
- Sequence must strictly increase; a stale or duplicate sequence is rejected.
- `session` must match the connection. Scene generation must match the live
  instance generation; a stale generation is dropped.
- The host re-validates every command. Worker-side validation is defense in
  depth, not trust.
- A malformed scene is dropped; the last valid scene remains. Protocol-level
  corruption terminates the worker and triggers the restart/backoff path.
- Create/render timeouts kill the worker; the supervisor keeps the last valid
  scene and marks the instance stale/error. Repeated failures open a circuit
  breaker after `max_restarts` failures inside the circuit window.

## Frame example

```text
magic=0x57444754 major=1 minor=0 type=8 payload=437 sequence=19
{"session":123,"instance":"clock","generation":7,"scene":{...}}
```
