# RustyScript time and uptime APIs

Available in client scripts, server scripts, and the client Script Console
(`Scripts → Debugger`). Functions take no arguments and return signed
64-bit integers.

| Expression | Units | Meaning |
| --- | --- | --- |
| `time.now()` | milliseconds | Unix wall-clock time; may jump after time synchronization or manual changes. |
| `time.monotonic()` | milliseconds | GLib monotonic clock; use for measuring intervals and detecting stalls. Epoch is implementation-defined, so do not save it as a wall-clock timestamp. |
| `system.uptime()` | seconds | Time since this RustyScript host was created, i.e. the current client/server script service lifetime. **Not the operating-system uptime or exact process creation time.** |
| `script.uptime()` | seconds | Time since the currently executing script VM was created; resets when reloaded. In the Script Console it measures the console VM, created on first evaluation. |
| `time.stamp()` | formatted string | Local date/time as `YYYYMMDD-HHMMSS`. |

Example (RustyScript):

```javascript
int started = time.monotonic();
// ... later
int elapsed_ms = time.monotonic() - started;
log.info("Elapsed milliseconds: " + string.str(elapsed_ms));
```

The debugger toolbar shows host and console VM uptimes without executing a
script on the GTK refresh timer. Its readout updates every second, with a
tooltip explaining that neither value measures the operating system uptime.

For performance measurements, prefer differences of `time.monotonic()`
over `time.now()`. For machine boot uptime use an OS-specific interface,
not `system.uptime()`. The host's `system.uptime()` clock starts on
`rrscript_host_open_full()`, so it may be slightly shorter than the full
client/server process lifetime. Closing and reopening the scripting host
resets it.
