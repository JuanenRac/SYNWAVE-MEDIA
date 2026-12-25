# Local interface

Both services can answer on a TCP port of the computer itself (`api_listen = 127.0.0.1:PORT`; any other address is refused). It is off unless set. One connection, one line of JSON asked (512 bytes at most with its line feed) and one line answered. There is no authentication: whoever can run a program on the computer can use it, so SYNWAVE-SERVER, which authenticates people, is what faces the network.

A request is one flat object with `"v":1`; no nesting and no escapes. A refusal is `{"v":1,"status":"rejected","reason":"..."}`; reasons are short English texts for a log.

## synwave-mediad

| Request | Answer |
|---|---|
| `{"v":1,"type":"status.get"}` | The status line (`docs/RUNNING.md`, `docs/FAILOVER.md`). |
| `{"v":1,"type":"events.get"}` | `events`: the last 32 events of this run, newest last. |
| `{"v":1,"action":"select","source":"auto"}` | `auto`, `primary` or `backup`; `completed` or `rejected`. |
| `{"v":1,"action":"sap","value":"on"}` | Switches the SAP announcement of a multicast `output_rtp` `on` or `off` while running; `off` takes it back. `rejected` without a multicast output. The status line reports it as `sap`. With `sap_file` the choice is kept across restarts and wins over `output_sap`. |

## synwave-recordd

Times are Unix milliseconds; `from_ms` defaults to 0 and `to_ms` to now.

| Request | Answer |
|---|---|
| `{"v":1,"type":"status.get"}` | `bytes`, `dropped_bytes`, `errors`, `stopped_no_space`, `marks`, `audio_codec` (`opus`, `flac` or `wav`, the one in use), `audio_fallback`. |
| `{"v":1,"type":"list.get","from_ms":N,"to_ms":N,"stream":"eti"}` | `items`: `file` (inside the directory), `stream`, `start_ms`, `end_ms`, `bytes`, `complete`, `marked`. At most 200; `next_from_ms` is where the next page starts, or null. |
| `{"v":1,"type":"marks.get","from_ms":N,"to_ms":N}` | `items`: `t_ms`, `source`, `text`; paged the same way. |
| `{"v":1,"action":"mark","t_ms":N,"text":"..."}` | Adds an alarm mark (`t_ms` defaults to now). |
| `{"v":1,"action":"export","from_ms":N,"to_ms":N,"stream":"audio","name":"case-1"}` | Copies the closed segments and a `manifest.json` to `directory/export/<name>`; `name` is letters, digits, `-`, `_`. Refused when it would pass the quota or the free-space floor. An export is the first thing removed when room is needed, so download it soon. |

A server downloads the files from the directory; the interface does not send them.
