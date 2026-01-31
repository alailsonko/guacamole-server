# Asciinema Recording Plugin for Apache Guacamole

A session plugin for Apache Guacamole that records SSH/Telnet terminal sessions in [asciinema v2 cast format](https://docs.asciinema.org/manual/asciicast/v2/). The recordings capture both user input and terminal output with precise timing, enabling authentic playback of terminal sessions.

## Table of Contents

- [Overview](#overview)
- [Architecture](#architecture)
- [Data Flow](#data-flow)
- [Building the Plugin](#building-the-plugin)
- [Deployment](#deployment)
- [Configuration](#configuration)
- [Recording Format](#recording-format)
- [Playback](#playback)
- [Troubleshooting](#troubleshooting)
- [Plugin API Reference](#plugin-api-reference)

---

## Overview

This plugin integrates with guacd's session plugin API to intercept terminal I/O and record it using the asciinema CLI. Unlike simple text logging, asciinema recordings preserve:

- **Timing information**: Exact delays between events for authentic playback
- **Input/Output separation**: User keystrokes ("i" events) vs server responses ("o" events)
- **ANSI escape sequences**: Colors, cursor movements, screen clears, etc.
- **Terminal dimensions**: Width and height metadata

### Features

- Records SSH and Telnet sessions
- Uses official asciinema CLI for maximum compatibility
- Proper separation of input ("i") and output ("o") events
- Thread-safe operation with mutex protection
- Automatic cleanup on session end
- Configurable recording path and filename
- PTY + FIFO architecture for accurate I/O capture

---

## Architecture

```
┌─────────────────────────────────────────────────────────────────────────────┐
│                              guacd Process                                  │
│                                                                             │
│  ┌──────────────┐    ┌─────────────────┐    ┌─────────────────────────────┐ │
│  │   SSH/Telnet │    │  Plugin Manager │    │    asciinema-plugin.so      │ │
│  │   Protocol   │───▶│  (libguac)      │───▶│                             │ │
│  │   Handler    │    │                 │    │  ┌─────────┐  ┌──────────┐  │ │
│  └──────────────┘    └─────────────────┘    │  │on_ssh_  │  │on_ssh_   │  │ │
│                                             │  │input()  │  │output()  │  │ │
│                                             │  └────┬────┘  └────┬─────┘  │ │
│                                             │       │            │        │ │
│                                             └───────┼────────────┼────────┘ │
└─────────────────────────────────────────────────────┼────────────┼──────────┘
                                                      │            │
                                          ┌───────────┘            └───────────┐
                                          │                                    │
                                          ▼                                    ▼
                               ┌──────────────────┐              ┌──────────────────┐
                               │   PTY Master     │              │   Output FIFO    │
                               │  (stdin pipe)    │              │  (named pipe)    │
                               └────────┬─────────┘              └────────┬─────────┘
                                        │                                 │
                                        │         ┌───────────────────────┘
                                        │         │
                                        ▼         ▼
                               ┌─────────────────────────────────────────────────┐
                               │                asciinema rec                    │
                               │                                                 │
                               │  Command: asciinema rec --stdin --overwrite     │
                               │           -c 'stty -echo -isig; cat < fifo'     │
                               │           -t 'user@host' /path/to/session.cast  │
                               │                                                 │
                               │  ┌─────────────┐        ┌─────────────────────┐ │
                               │  │ stdin       │        │ cat < fifo          │ │
                               │  │ (--stdin)   │        │ (stdout capture)    │ │
                               │  │      │      │        │         │           │ │
                               │  │      ▼      │        │         ▼           │ │
                               │  │ "i" events  │        │    "o" events       │ │
                               │  └─────────────┘        └─────────────────────┘ │
                               │                    │                            │
                               │                    ▼                            │
                               │           ┌───────────────┐                     │
                               │           │ session.cast  │                     │
                               │           │ (NDJSON file) │                     │
                               │           └───────────────┘                     │
                               └─────────────────────────────────────────────────┘
```

### Component Overview

| Component | Description |
|-----------|-------------|
| **Plugin Manager** | guacd loads the plugin via `dlopen()` and invokes callbacks |
| **PTY Master** | Pseudo-terminal for communicating with asciinema's stdin |
| **Output FIFO** | Named pipe for injecting output data into asciinema |
| **asciinema rec** | CLI tool that records terminal sessions to .cast files |

---

## Data Flow

### Input Path (User Keystrokes → "i" Events)

```
User types → Guacamole client → guacd → on_ssh_input() → PTY master → asciinema stdin → "i" events
```

1. User types in Guacamole web client
2. guacd receives keystrokes and sends to SSH/Telnet server
3. `on_ssh_input()` callback intercepts the keystrokes
4. Plugin writes keystrokes to PTY master (asciinema's stdin)
5. asciinema records them as "i" (input) events with timestamps

### Output Path (Server Response → "o" Events)

```
SSH server → guacd → on_ssh_output() → FIFO → cat reads → asciinema stdout capture → "o" events
```

1. SSH/Telnet server sends response (command output, prompts, etc.)
2. guacd receives data and displays in terminal
3. `on_ssh_output()` callback intercepts the output
4. Plugin writes output to FIFO (named pipe)
5. `cat < fifo` reads from FIFO and outputs to its stdout
6. asciinema captures cat's stdout as "o" (output) events

### Design Decisions

**Why separate PTY and FIFO?**
- asciinema's `--stdin` flag records stdin as "i" events
- asciinema captures its command's stdout as "o" events
- Using a FIFO allows us to inject output data into cat's stdout
- This gives us proper separation of input and output

**Why `stty -echo -isig`?**
- `-echo`: Prevents the PTY from echoing stdin back to stdout (would cause duplicate "o" events)
- `-isig`: Prevents control characters (Ctrl+C, Ctrl+Z) from being interpreted as signals (would kill the recording)

**Why `cat < fifo` instead of `cat fifo`?**
- Shell redirection `< fifo` makes cat read ONLY from the FIFO
- Without redirection, cat would also try to read from stdin (which asciinema forwards)
- This would cause conflicts and unexpected behavior

---

## Building the Plugin

### Prerequisites

- Docker (for containerized build)
- GCC with C99 support
- pthread and util libraries (`-lpthread -lutil`)

### Build with Docker (Recommended)

This ensures compatibility with Alpine-based guacd containers:

```bash
cd examples/asciinema-plugin

# Build the plugin
docker build -f Dockerfile.plugin -t asciinema-plugin-builder .
docker run --rm -v "$(pwd)/build:/out" asciinema-plugin-builder

# Output: build/asciinema-plugin.so
```

### Dockerfile.plugin

```dockerfile
FROM alpine:3.18 AS builder

RUN apk add --no-cache gcc musl-dev linux-headers

WORKDIR /build
COPY asciinema-plugin.c .

RUN gcc -shared -fPIC -O2 -o asciinema-plugin.so asciinema-plugin.c -lpthread -lutil

FROM alpine:3.18
COPY --from=builder /build/asciinema-plugin.so /asciinema-plugin.so
CMD ["cp", "/asciinema-plugin.so", "/out/"]
```

### Build Manually (Native)

```bash
gcc -shared -fPIC -O2 -o asciinema-plugin.so asciinema-plugin.c -lpthread -lutil
```

> **Warning**: Native builds may not work in Alpine containers due to glibc/musl differences.

### Extract Asciinema Bundle

The guacd container doesn't include Python or asciinema. Extract them from Alpine:

```bash
# Create extraction container
docker run --rm -v $(pwd)/asciinema-bundle:/out alpine:3.18 sh -c '
  apk add --no-cache asciinema python3 &&
  cp /usr/bin/asciinema /out/ &&
  cp /usr/bin/python3 /out/ &&
  cp /usr/lib/libpython3.11.so.1.0 /out/ &&
  mkdir -p /out/lib &&
  cp -r /usr/lib/python3.11 /out/lib/
'
```

This creates `asciinema-bundle/` with:
```
asciinema-bundle/
├── asciinema              # The asciinema script
├── python3                # Python interpreter
├── libpython3.11.so.1.0   # Python shared library
└── lib/
    └── python3.11/        # Python standard library
```

---

## Deployment

### Docker Compose

Add volumes to your guacd service:

```yaml
services:
  guacd:
    build:
      context: ./guacamole-server
    volumes:
      # Recording storage (persistent)
      - recordings:/var/recordings
      
      # Session plugin (loaded at /tmp/guacd-plugin)
      - ./asciinema-plugin/build/asciinema-plugin.so:/tmp/guacd-plugin:ro
      
      # Asciinema + Python bundle
      - ./asciinema-plugin/asciinema-bundle/asciinema:/usr/bin/asciinema:ro
      - ./asciinema-plugin/asciinema-bundle/python3:/usr/bin/python3:ro
      - ./asciinema-plugin/asciinema-bundle/libpython3.11.so.1.0:/usr/lib/libpython3.11.so.1.0:ro
      - ./asciinema-plugin/asciinema-bundle/lib/python3.11:/usr/lib/python3.11:ro

volumes:
  recordings:
```

### Docker Run

```bash
docker run -d \
  --name guacd \
  -v ./recordings:/var/recordings \
  -v ./asciinema-plugin.so:/tmp/guacd-plugin:ro \
  -v ./asciinema-bundle/asciinema:/usr/bin/asciinema:ro \
  -v ./asciinema-bundle/python3:/usr/bin/python3:ro \
  -v ./asciinema-bundle/libpython3.11.so.1.0:/usr/lib/libpython3.11.so.1.0:ro \
  -v ./asciinema-bundle/lib/python3.11:/usr/lib/python3.11:ro \
  -p 4822:4822 \
  guacd
```

### Verify Plugin Loading

```bash
docker logs guacd 2>&1 | grep -i plugin
# Expected output:
# guacd[1]: INFO: Loading session plugin from "/tmp/guacd-plugin"...
# guacd[1]: INFO: Plugin registered: asciinema-plugin v2.0.0 (API v1)
```

---

## Configuration

### Connection Parameters

Configure these in your Guacamole connection settings:

| Parameter | Description | Required |
|-----------|-------------|----------|
| `typescript-path` | Directory where recordings are saved | Yes* |
| `typescript-name` | Base name for the recording file | Yes* |
| `recording-path` | Alternative to typescript-path | Yes* |
| `recording-name` | Alternative to typescript-name | Yes* |

> *The plugin requires either `typescript-path`/`typescript-name` OR `recording-path`/`recording-name` to be set. If `recording-*` parameters are not set, the plugin falls back to `typescript-*` parameters.

### Example Configuration (guacamole-client)

In your connection configuration:
```
hostname: example.com
port: 22
username: admin
typescript-path: /var/recordings
typescript-name: session-2024-01-31
```

### Output Files

```
{recording-path}/
├── {recording-name}.cast         # Asciinema v2 recording
└── .{recording-name}_output.fifo # Temporary FIFO (cleaned up after session)
```

### Environment Variables

| Variable | Default | Description |
|----------|---------|-------------|
| `ASCIINEMA_PATH` | `/usr/bin/asciinema` | Path to asciinema binary |

---

## Recording Format

The plugin generates [asciinema v2 cast files](https://docs.asciinema.org/manual/asciicast/v2/) (NDJSON format).

### Header (Line 1)

```json
{
  "version": 2,
  "width": 80,
  "height": 24,
  "timestamp": 1769900654,
  "env": {"SHELL": null, "TERM": null},
  "title": "user@hostname"
}
```

| Field | Description |
|-------|-------------|
| `version` | Always `2` for asciinema v2 format |
| `width` | Terminal width in columns (default: 80) |
| `height` | Terminal height in rows (default: 24) |
| `timestamp` | Unix timestamp when recording started |
| `title` | Set to `username@hostname` from connection |

### Events (Lines 2+)

Each line is a JSON array: `[timestamp, event_type, data]`

```json
[0.152347, "o", "Welcome to OpenSSH Server\r\r\n"]
[2.38776, "i", "l"]
[2.388181, "o", "l"]
[2.563354, "i", "s"]
[2.563688, "o", "s"]
[2.720266, "i", "\r"]
[2.7208, "o", "\r\r\n"]
[2.722539, "o", "logs  ssh_host_keys  sshd\r\n"]
[3.127891, "o", "$ "]
```

### Event Types

| Type | Description | Source |
|------|-------------|--------|
| `"i"` | Input events | User keystrokes (what the user typed) |
| `"o"` | Output events | Server responses (what appeared on screen) |

### Timestamps

- Floating-point seconds since recording start
- Microsecond precision (e.g., `2.388181`)
- Used for authentic playback timing

### Example Analysis

```json
[2.38776, "i", "l"]      // User typed 'l' at 2.38s
[2.388181, "o", "l"]     // Server echoed 'l' 0.4ms later
[2.563354, "i", "s"]     // User typed 's' 175ms later
[2.563688, "o", "s"]     // Server echoed 's'
[2.720266, "i", "\r"]    // User pressed Enter
[2.722539, "o", "logs  ssh_host_keys  sshd\r\n"]  // Command output
```

---

## Playback

### Using asciinema CLI

```bash
# Play at normal speed
asciinema play /path/to/session.cast

# Play at 2x speed
asciinema play -s 2 /path/to/session.cast

# Play with max idle time of 2 seconds
asciinema play -i 2 /path/to/session.cast

# Print only (no timing, just content)
asciinema cat /path/to/session.cast
```

### Using asciinema Web Player

Include in your HTML:

```html
<!DOCTYPE html>
<html>
<head>
  <link rel="stylesheet" href="https://cdn.jsdelivr.net/npm/asciinema-player@3.6.3/dist/bundle/asciinema-player.css">
</head>
<body>
  <div id="player"></div>
  
  <script src="https://cdn.jsdelivr.net/npm/asciinema-player@3.6.3/dist/bundle/asciinema-player.min.js"></script>
  <script>
    AsciinemaPlayer.create('/recordings/session.cast', document.getElementById('player'), {
      // Optional configuration
      cols: 80,
      rows: 24,
      autoPlay: false,
      loop: false,
      speed: 1,
      idleTimeLimit: 2,
      theme: 'asciinema',
      fit: 'width',
      terminalFontFamily: "'JetBrains Mono', monospace"
    });
  </script>
</body>
</html>
```

### Upload to asciinema.org

```bash
# Upload and get shareable link
asciinema upload /path/to/session.cast

# Or authenticate first for account association
asciinema auth
asciinema upload /path/to/session.cast
```

### Convert to Other Formats

```bash
# Convert to GIF (requires agg)
agg /path/to/session.cast output.gif

# Convert to SVG animation
svg-term --in session.cast --out session.svg
```

---

## Troubleshooting

### Plugin Not Loading

**Symptom**: No plugin messages in logs

**Check**:
```bash
docker logs guacd 2>&1 | grep -i plugin
```

**Solutions**:
- Verify `/tmp/guacd-plugin` exists: `docker exec guacd ls -la /tmp/guacd-plugin`
- Check file permissions: plugin must be readable
- Ensure plugin is compiled for correct architecture (musl for Alpine)
- Check for missing libraries: `docker exec guacd ldd /tmp/guacd-plugin`

### Recording Not Created

**Symptom**: Plugin loads but no .cast file appears

**Log message**:
```
asciinema-plugin: Recording disabled - recording-path=(not set), recording-name=(not set)
```

**Solution**: Set `typescript-path` and `typescript-name` (or `recording-path`/`recording-name`) in your connection configuration.

### asciinema Not Found

**Log message**:
```
asciinema-plugin: asciinema not found at /usr/bin/asciinema
```

**Solutions**:
- Mount the asciinema bundle correctly (see [Deployment](#deployment))
- Set `ASCIINEMA_PATH` environment variable to custom location
- Verify: `docker exec guacd ls -la /usr/bin/asciinema`

### Python Not Found / Import Errors

**Symptom**: asciinema fails with Python errors

**Solutions**:
- Mount Python bundle correctly
- Check library path: `docker exec guacd ls -la /usr/lib/libpython3.11.so.1.0`
- Check Python stdlib: `docker exec guacd ls /usr/lib/python3.11/`

### FIFO Creation Failed

**Log message**:
```
asciinema-plugin: Failed to create FIFO: Permission denied
```

**Solutions**:
- Ensure recording directory is writable: `chmod 755 /var/recordings`
- Check guacd user has write access
- Verify parent directory exists

### Recording Has No Input Events

**Symptom**: Only "o" events in .cast file, no "i" events

**Possible causes**:
- SSH connection not invoking `on_ssh_input()` callback
- Input not being captured by guacd

**Check**: Enable debug logging in guacd and verify input callbacks are triggered.

### Debug Logging

View plugin output in guacd logs:

```bash
# Follow logs
docker logs -f guacd 2>&1 | grep asciinema-plugin

# Example output:
# asciinema-plugin: Initializing for protocol 1...
# asciinema-plugin: Recording to /var/recordings/session.cast (asciinema PID 1234)
# asciinema-plugin: Destroying...
# asciinema-plugin: Waiting for asciinema (PID 1234) to finish...
# asciinema-plugin: asciinema exited with code 0
# asciinema-plugin: Recording saved to /var/recordings/session.cast
# asciinema-plugin: Destroyed successfully
```

### Verify Recording Contents

```bash
# Check header
head -1 /var/recordings/session.cast | jq .

# Count events
wc -l /var/recordings/session.cast

# Show first 10 events
tail -n +2 /var/recordings/session.cast | head -10

# Count input vs output events
grep -c '"i"' /var/recordings/session.cast
grep -c '"o"' /var/recordings/session.cast
```

---

## Plugin API Reference

### Plugin Entry Point

```c
#define GUAC_SESSION_PLUGIN_ENTRY \
    __attribute__((visibility("default"))) \
    const guac_session_plugin* guac_session_plugin_entry(void)

GUAC_SESSION_PLUGIN_ENTRY {
    return &my_plugin;
}
```

### Plugin Structure

```c
struct guac_session_plugin {
    const char* name;              // Plugin name (e.g., "asciinema-plugin")
    const char* version;           // Plugin version (e.g., "2.0.0")
    int api_version;               // Must be GUAC_SESSION_PLUGIN_API_VERSION (1)
    
    // Callbacks
    guac_session_plugin_init_fn* init;         // Session start
    guac_session_plugin_destroy_fn* destroy;   // Session end
    guac_session_plugin_data_fn* on_ssh_input;  // SSH user input
    guac_session_plugin_data_fn* on_ssh_output; // SSH server output
    guac_session_plugin_data_fn* on_rdp_input;  // RDP input (unused)
    guac_session_plugin_data_fn* on_rdp_output; // RDP output (unused)
    void* _reserved[8];            // Reserved for future use
};
```

### Context Structure

```c
struct guac_session_plugin_context {
    void* data;                      // Plugin-specific data pointer
    guac_session_protocol protocol;  // GUAC_PROTOCOL_SSH, GUAC_PROTOCOL_TELNET, etc.
    const char* connection_id;       // Guacamole connection ID
    const char* recording_path;      // Directory for recordings
    const char* recording_name;      // Base filename for recording
    const char* username;            // SSH/Telnet username
    const char* hostname;            // Target hostname
    int port;                        // Target port
    int active;                      // Whether plugin is active
    void* _dl_handle;                // Internal: dlopen handle
    const guac_session_plugin* _plugin; // Internal: plugin reference
};
```

### Callback Signatures

```c
// Called when session starts - return 0 on success, -1 on error
typedef int guac_session_plugin_init_fn(guac_session_plugin_context* ctx);

// Called when session ends
typedef void guac_session_plugin_destroy_fn(guac_session_plugin_context* ctx);

// Called for I/O data - return 0 on success, -1 on error
typedef int guac_session_plugin_data_fn(guac_session_plugin_context* ctx,
        const char* data, int length);
```

### Protocol Types

```c
typedef enum guac_session_protocol {
    GUAC_PROTOCOL_UNKNOWN    = 0,
    GUAC_PROTOCOL_SSH        = 1,
    GUAC_PROTOCOL_TELNET     = 2,
    GUAC_PROTOCOL_RDP        = 3,
    GUAC_PROTOCOL_VNC        = 4,
    GUAC_PROTOCOL_KUBERNETES = 5
} guac_session_protocol;
```

---

## License

Licensed under the Apache License, Version 2.0. See [LICENSE](../../LICENSE) for details.

---

## Contributing

See [CONTRIBUTING](../../CONTRIBUTING) for guidelines on submitting patches and contributions.

## Related Links

- [asciinema Documentation](https://docs.asciinema.org/)
- [asciinema v2 Format Specification](https://docs.asciinema.org/manual/asciicast/v2/)
- [asciinema Web Player](https://github.com/asciinema/asciinema-player)
- [Apache Guacamole](https://guacamole.apache.org/)
