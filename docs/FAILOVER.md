# Silence and the reserve source

`synwave-mediad` can change to a reserve input or to an emergency file when the primary input goes silent. **Off** unless `failover = on`. It only chooses audio; it changes nothing of the transmitter. Tried with files and a simulated clock, not with broadcast equipment.

| Setting | Meaning |
|---|---|
| `failover = on` | Needs `backup_input` or `emergency_file`. |
| `backup_input` | Same forms as `input`. It shares `input_format`, `channels`, the sample rate and the `rtp_*`, `srt_*` and `icecast_*` settings. |
| `emergency_file` | Raw PCM in `input_format`, looped. |
| `failover_after_ms` | A source at or below `silence_dbfs` this long is lost (2000). |
| `emergency_after_ms` | Neither source good this long: the emergency file, or silence without one (10000). |
| `return_after_ms` | The primary good this long: back to it (30000). |
| `events_file`, `events_max_kb` | The log, one JSON line per event; past its size it becomes `*.1` (1024). |
| `selection_file` | Keeps a choice made by hand across restarts. |

A lost backup goes back to a good primary at once. An event is `{"t":SECONDS,"event":"switch","from":"primary","to":"backup","reason":"primary lost"}`; the sources are `primary`, `backup`, `emergency` and `silence`. The state adds `source`, `selection`, `switches` and `event_errors`, and `alarms` counts a chain that is not on its primary.
