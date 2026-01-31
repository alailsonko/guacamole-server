# Guacamole Session Plugin API

## Table of Contents

- [Introduction](#introduction)
- [What Can You Build?](#what-can-you-build)
- [Architecture](#architecture)
- [Quick Start](#quick-start)
- [API Reference](#api-reference)
- [Complete Plugin Examples](#complete-plugin-examples)
- [Building Plugins](#building-plugins)
- [Deployment](#deployment)
- [Configuration](#configuration)
- [Best Practices](#best-practices)
- [Debugging](#debugging)
- [API Versioning](#api-versioning)

---

## Introduction

The Guacamole Session Plugin API is a powerful extension mechanism that allows developers to intercept, monitor, and process all data flowing through Guacamole remote desktop connections. Plugins are loaded as shared libraries (`.so` files) and receive callbacks for every byte of data exchanged between users and remote systems.

### Why Use Session Plugins?

Traditional logging captures only connection metadata (who connected, when, for how long). Session plugins give you access to the **actual content** of sessions:

| Traditional Logging | Session Plugins |
|---------------------|-----------------|
| "User X connected to server Y" | Every keystroke the user typed |
| "Session lasted 45 minutes" | Every command executed and its output |
| "Connection closed normally" | Screen content, file transfers, clipboard data |

### Key Features

- **Zero-copy data access**: Callbacks receive pointers to actual data buffers
- **Protocol-aware**: Separate callbacks for SSH/Telnet terminals vs RDP graphics
- **Non-blocking**: Plugin errors don't crash the session
- **Hot-loadable**: Deploy plugins without recompiling guacd
- **Session metadata**: Access to username, hostname, connection IDs

---

## What Can You Build?

### 1. Session Recording (Asciinema Format)

Record terminal sessions as playable videos. Users can replay exactly what happened, including timing.

```
┌─────────────────────────────────────────────────────────────┐
│ $ ls -la                                                    │
│ total 48                                                    │
│ drwxr-xr-x  5 admin admin  4096 Jan 31 10:23 .              │
│ -rw-r--r--  1 admin admin  1234 Jan 31 10:23 config.yaml    │
│ $ cat config.yaml                                           │
│ database:                                                   │
│   host: localhost                                           │
│   port: 5432                                                │
│ $ █                                                         │
│                                     ▶ 0:42 / 2:15  ━━━━━━━━ │
└─────────────────────────────────────────────────────────────┘
```

**Use cases:**
- Security audits ("What did the contractor do on our servers?")
- Training materials ("Watch how an expert debugs this issue")
- Incident investigation ("Replay the session when the outage started")
- Compliance requirements (PCI-DSS, HIPAA, SOX)

**Example**: See [asciinema-plugin](../examples/asciinema-plugin/) - a complete implementation.

---

### 2. Command Logging & Audit Trail

Extract and log every command executed in terminal sessions:

```json
{
  "timestamp": "2026-01-31T10:23:45Z",
  "connection_id": "abc-123",
  "username": "alice",
  "hostname": "prod-server-01",
  "command": "sudo rm -rf /var/log/audit/*",
  "alert": "CRITICAL: Audit log deletion attempt"
}
```

**Implementation sketch:**

```c
static int audit_on_ssh_input(guac_session_plugin_context* ctx,
        const char* data, int length) {
    
    audit_state* state = (audit_state*)ctx->data;
    
    /* Accumulate keystrokes into command buffer */
    for (int i = 0; i < length; i++) {
        if (data[i] == '\r' || data[i] == '\n') {
            /* User pressed Enter - log the command */
            log_command(ctx, state->command_buffer);
            clear_buffer(state->command_buffer);
        } else {
            append_char(state->command_buffer, data[i]);
        }
    }
    return 0;
}
```

---

### 3. Data Loss Prevention (DLP)

Scan session data for sensitive patterns and alert in real-time:

```c
/* Patterns to detect */
static const char* DLP_PATTERNS[] = {
    "\\b\\d{3}-\\d{2}-\\d{4}\\b",           /* SSN */
    "\\b\\d{16}\\b",                         /* Credit card */
    "\\bpassword\\s*[:=]\\s*\\S+",          /* Password exposure */
    "\\b[A-Za-z0-9+/]{40,}={0,2}\\b",       /* Base64 secrets */
    NULL
};

static int dlp_on_ssh_output(guac_session_plugin_context* ctx,
        const char* data, int length) {
    
    /* Check for sensitive data patterns */
    for (int i = 0; DLP_PATTERNS[i]; i++) {
        if (regex_match(DLP_PATTERNS[i], data, length)) {
            send_alert(ctx, "DLP_VIOLATION", DLP_PATTERNS[i]);
            /* Optionally: block the data, terminate session */
        }
    }
    return 0;
}
```

**Alert example:**
```
🚨 DLP Alert: Credit card number detected
   Session: alice@prod-db-01
   Pattern: 4532-XXXX-XXXX-7891
   Action: Session terminated, security team notified
```

---

### 4. Real-time Session Analytics

Build dashboards showing live session activity:

```c
static int analytics_on_ssh_output(guac_session_plugin_context* ctx,
        const char* data, int length) {
    
    analytics_state* state = (analytics_state*)ctx->data;
    
    /* Update metrics */
    state->bytes_received += length;
    state->last_activity = time(NULL);
    
    /* Detect patterns */
    if (contains_error_pattern(data, length)) {
        state->error_count++;
    }
    
    /* Push to metrics system */
    push_metric("guac.session.bytes", state->bytes_received, ctx->connection_id);
    push_metric("guac.session.errors", state->error_count, ctx->connection_id);
    
    return 0;
}
```

**Dashboard example:**
```
┌─────────────────────────────────────────────────────────────┐
│ Active Sessions: 23        Bytes/sec: 45.2 KB               │
│                                                             │
│ Session                    Activity    Errors   Duration    │
│ ───────────────────────────────────────────────────────────│
│ alice@prod-web-01          ████████░   0        00:45:23    │
│ bob@staging-db-02          ██░░░░░░░   3        01:12:05    │
│ charlie@dev-server         ████░░░░░   0        00:05:12    │
└─────────────────────────────────────────────────────────────┘
```

---

### 5. Session Replay for Support

Record sessions so support teams can see exactly what users experienced:

```c
typedef struct {
    FILE* recording_file;
    struct timeval start_time;
} support_state;

static int support_on_ssh_output(guac_session_plugin_context* ctx,
        const char* data, int length) {
    
    support_state* state = (support_state*)ctx->data;
    
    /* Calculate timestamp since start */
    struct timeval now;
    gettimeofday(&now, NULL);
    double elapsed = (now.tv_sec - state->start_time.tv_sec) +
                     (now.tv_usec - state->start_time.tv_usec) / 1000000.0;
    
    /* Write timestamped data */
    fprintf(state->recording_file, "[%f] ", elapsed);
    fwrite(data, 1, length, state->recording_file);
    
    return 0;
}
```

---

### 6. Webhook Integration

Send session events to external systems (Slack, SIEM, etc.):

```c
static int webhook_on_init(guac_session_plugin_context* ctx) {
    /* Notify when session starts */
    send_webhook("https://hooks.slack.com/services/xxx", (json_t){
        .event = "session_start",
        .user = ctx->username,
        .host = ctx->hostname,
        .connection_id = ctx->connection_id
    });
    return 0;
}

static void webhook_on_destroy(guac_session_plugin_context* ctx) {
    /* Notify when session ends */
    send_webhook("https://hooks.slack.com/services/xxx", (json_t){
        .event = "session_end",
        .user = ctx->username,
        .host = ctx->hostname,
        .duration = calculate_duration(ctx)
    });
}
```

**Slack notification:**
```
🔐 Session Started
User: alice
Host: prod-server-01
Time: 2026-01-31 10:23:45 UTC
```

---

### 7. Keystroke Timing Analysis

Detect anomalies in typing patterns (possible account compromise):

```c
typedef struct {
    struct timeval last_keystroke;
    double typing_intervals[100];
    int interval_count;
} biometric_state;

static int biometric_on_ssh_input(guac_session_plugin_context* ctx,
        const char* data, int length) {
    
    biometric_state* state = (biometric_state*)ctx->data;
    struct timeval now;
    gettimeofday(&now, NULL);
    
    /* Calculate interval since last keystroke */
    double interval = (now.tv_sec - state->last_keystroke.tv_sec) * 1000.0 +
                      (now.tv_usec - state->last_keystroke.tv_usec) / 1000.0;
    
    /* Store for analysis */
    if (state->interval_count < 100) {
        state->typing_intervals[state->interval_count++] = interval;
    }
    
    /* Check for anomalies (e.g., bot-like consistent timing) */
    if (state->interval_count >= 20) {
        double variance = calculate_variance(state->typing_intervals, 20);
        if (variance < 5.0) {  /* Suspiciously consistent */
            send_alert(ctx, "POSSIBLE_BOT_DETECTED", variance);
        }
    }
    
    state->last_keystroke = now;
    return 0;
}
```

---

## Architecture

### System Overview

```
┌─────────────────────────────────────────────────────────────────────────────┐
│                              guacd daemon                                   │
│                                                                             │
│  ┌───────────────────────────────────────────────────────────────────────┐  │
│  │                     Session Plugin Manager                             │  │
│  │                                                                        │  │
│  │   dlopen("/tmp/guacd-plugin")                                          │  │
│  │          │                                                             │  │
│  │          ▼                                                             │  │
│  │   ┌─────────────────────────────────────────────────────────────────┐  │  │
│  │   │                    Your Plugin (.so)                            │  │  │
│  │   │                                                                 │  │  │
│  │   │   guac_session_plugin_entry()  ──▶  Returns plugin definition   │  │  │
│  │   │                                                                 │  │  │
│  │   │   Callbacks:                                                    │  │  │
│  │   │   • init(ctx)          ──▶  Session start, allocate resources   │  │  │
│  │   │   • on_ssh_input(ctx)  ──▶  User keystrokes                     │  │  │
│  │   │   • on_ssh_output(ctx) ──▶  Server responses                    │  │  │
│  │   │   • on_rdp_input(ctx)  ──▶  RDP client data                     │  │  │
│  │   │   • on_rdp_output(ctx) ──▶  RDP server data                     │  │  │
│  │   │   • destroy(ctx)       ──▶  Session end, cleanup                │  │  │
│  │   │                                                                 │  │  │
│  │   └─────────────────────────────────────────────────────────────────┘  │  │
│  └───────────────────────────────────────────────────────────────────────┘  │
│                                     │                                       │
│                                     ▼                                       │
│  ┌───────────────────────────────────────────────────────────────────────┐  │
│  │                        Protocol Handlers                               │  │
│  │                                                                        │  │
│  │  ┌──────────────┐  ┌──────────────┐  ┌──────────────┐  ┌────────────┐  │  │
│  │  │     SSH      │  │    Telnet    │  │     RDP      │  │    VNC     │  │  │
│  │  │              │  │              │  │              │  │            │  │  │
│  │  │ on_ssh_input │  │ on_ssh_input │  │ on_rdp_input │  │  (future)  │  │  │
│  │  │ on_ssh_output│  │ on_ssh_output│  │ on_rdp_output│  │            │  │  │
│  │  └──────────────┘  └──────────────┘  └──────────────┘  └────────────┘  │  │
│  └───────────────────────────────────────────────────────────────────────┘  │
└─────────────────────────────────────────────────────────────────────────────┘
```

### Data Flow: SSH/Telnet Session

```
┌──────────────┐                                              ┌──────────────┐
│   Browser    │                                              │  SSH Server  │
│  (User)      │                                              │  (Target)    │
└──────┬───────┘                                              └──────┬───────┘
       │                                                              │
       │  1. User types "ls -la"                                      │
       │                                                              │
       ▼                                                              │
┌──────────────────────────────────────────────────────────────────────────────┐
│                              guacd                                           │
│                                                                              │
│   ┌────────────────┐      ┌─────────────────┐      ┌────────────────────┐   │
│   │ Guacamole      │      │  Plugin Manager │      │   SSH Protocol     │   │
│   │ Protocol       │─────▶│                 │─────▶│   Handler          │   │
│   │ (from browser) │      │  on_ssh_input() │      │                    │   │
│   └────────────────┘      │  ┌───────────┐  │      └─────────┬──────────┘   │
│                           │  │ "ls -la"  │  │                │              │
│                           │  │ + timing  │  │                │              │
│                           │  │ + user    │  │                │              │
│                           │  └───────────┘  │                │              │
│                           └─────────────────┘                │              │
│                                                              │              │
└──────────────────────────────────────────────────────────────┼──────────────┘
                                                               │
       2. SSH sends to server ─────────────────────────────────┘
                                                               │
                                                               ▼
                                                    ┌────────────────────┐
                                                    │  Server executes   │
                                                    │  "ls -la"          │
                                                    └─────────┬──────────┘
                                                              │
       3. Server responds with directory listing ─────────────┘
                                                              │
┌─────────────────────────────────────────────────────────────┼──────────────┐
│                              guacd                          ▼              │
│                                                                            │
│   ┌────────────────┐      ┌─────────────────┐      ┌────────────────────┐ │
│   │ Guacamole      │◀─────│  Plugin Manager │◀─────│   SSH Protocol     │ │
│   │ Protocol       │      │                 │      │   Handler          │ │
│   │ (to browser)   │      │ on_ssh_output() │      │                    │ │
│   └────────────────┘      │  ┌───────────┐  │      └────────────────────┘ │
│                           │  │"drwxr..." │  │                              │
│                           │  │(raw data) │  │                              │
│                           │  └───────────┘  │                              │
│                           └─────────────────┘                              │
└────────────────────────────────────────────────────────────────────────────┘
       │
       │  4. Browser renders directory listing
       ▼
┌──────────────┐
│   Browser    │
│  displays:   │
│  drwxr-xr-x  │
│  -rw-r--r--  │
│  ...         │
└──────────────┘
```

### Plugin Lifecycle

```
┌─────────────────────────────────────────────────────────────────────────┐
│                         Plugin Lifecycle                                │
├─────────────────────────────────────────────────────────────────────────┤
│                                                                         │
│  1. LOAD (guacd startup)                                                │
│     ┌──────────────────────────────────────────────────────┐            │
│     │ dlopen("/tmp/guacd-plugin")                          │            │
│     │ guac_session_plugin_entry() → returns plugin struct  │            │
│     │ Validate api_version                                 │            │
│     │ Log: "Plugin registered: my-plugin v1.0.0"           │            │
│     └──────────────────────────────────────────────────────┘            │
│                              │                                          │
│                              ▼                                          │
│  2. INIT (each new session)                                             │
│     ┌──────────────────────────────────────────────────────┐            │
│     │ plugin->init(ctx)                                    │            │
│     │   ctx->connection_id = "abc-123"                     │            │
│     │   ctx->username = "alice"                            │            │
│     │   ctx->hostname = "prod-server"                      │            │
│     │   ctx->recording_path = "/var/recordings"            │            │
│     │                                                      │            │
│     │ Your code: allocate state, open files, etc.          │            │
│     │ Store in ctx->data                                   │            │
│     └──────────────────────────────────────────────────────┘            │
│                              │                                          │
│                              ▼                                          │
│  3. DATA CALLBACKS (during session - many times)                        │
│     ┌──────────────────────────────────────────────────────┐            │
│     │ on_ssh_input(ctx, "ls -la\r", 7)    ← user typed     │◀──┐       │
│     │ on_ssh_output(ctx, "drwx...", 1024) ← server output  │   │       │
│     │                                                      │   │ Loop  │
│     │ Your code: record, analyze, forward to external      │   │       │
│     └──────────────────────────────────────────────────────┘───┘       │
│                              │                                          │
│                              ▼                                          │
│  4. DESTROY (session ends)                                              │
│     ┌──────────────────────────────────────────────────────┐            │
│     │ plugin->destroy(ctx)                                 │            │
│     │                                                      │            │
│     │ Your code: flush buffers, close files, free memory   │            │
│     │ ctx->data = NULL                                     │            │
│     └──────────────────────────────────────────────────────┘            │
│                                                                         │
└─────────────────────────────────────────────────────────────────────────┘
```

---

## Quick Start

### 5-Minute Example: Hello World Plugin

This plugin logs a message when sessions start and end.

**Step 1: Create the plugin (hello-plugin.c)**

```c
/*
 * Hello World Plugin - Logs session start/end
 * Build: gcc -shared -fPIC -o hello-plugin.so hello-plugin.c
 */

#include <stdio.h>
#include <time.h>

/* ========== Plugin API Definitions ========== */

#define GUAC_SESSION_PLUGIN_API_VERSION 1

typedef enum {
    GUAC_PROTOCOL_UNKNOWN = 0,
    GUAC_PROTOCOL_SSH = 1,
    GUAC_PROTOCOL_TELNET = 2,
    GUAC_PROTOCOL_RDP = 3
} guac_session_protocol;

typedef struct guac_session_plugin_context {
    void* data;
    guac_session_protocol protocol;
    const char* connection_id;
    const char* recording_path;
    const char* recording_name;
    const char* username;
    const char* hostname;
    int port;
    int active;
    void* _dl_handle;
    void* _plugin;
} guac_session_plugin_context;

typedef int (*guac_session_plugin_init_fn)(guac_session_plugin_context*);
typedef void (*guac_session_plugin_destroy_fn)(guac_session_plugin_context*);
typedef int (*guac_session_plugin_data_fn)(guac_session_plugin_context*, const char*, int);

typedef struct guac_session_plugin {
    const char* name;
    const char* version;
    int api_version;
    guac_session_plugin_init_fn init;
    guac_session_plugin_destroy_fn destroy;
    guac_session_plugin_data_fn on_ssh_input;
    guac_session_plugin_data_fn on_ssh_output;
    guac_session_plugin_data_fn on_rdp_input;
    guac_session_plugin_data_fn on_rdp_output;
    void* _reserved[8];
} guac_session_plugin;

/* ========== Plugin Implementation ========== */

static int hello_init(guac_session_plugin_context* ctx) {
    time_t now = time(NULL);
    fprintf(stderr, "[%s] 🟢 Session started: %s@%s (connection: %s)\n",
            ctime(&now), ctx->username, ctx->hostname, ctx->connection_id);
    return 0;
}

static void hello_destroy(guac_session_plugin_context* ctx) {
    time_t now = time(NULL);
    fprintf(stderr, "[%s] 🔴 Session ended: %s@%s\n",
            ctime(&now), ctx->username, ctx->hostname);
}

static const guac_session_plugin hello_plugin = {
    .name = "hello-plugin",
    .version = "1.0.0",
    .api_version = GUAC_SESSION_PLUGIN_API_VERSION,
    .init = hello_init,
    .destroy = hello_destroy,
    .on_ssh_input = NULL,
    .on_ssh_output = NULL,
    .on_rdp_input = NULL,
    .on_rdp_output = NULL,
    ._reserved = {NULL}
};

/* Entry point */
__attribute__((visibility("default")))
const guac_session_plugin* guac_session_plugin_entry(void) {
    fprintf(stderr, "hello-plugin: Loaded!\n");
    return &hello_plugin;
}
```

**Step 2: Build for Alpine (Docker-based guacd)**

```bash
docker run --rm -v $(pwd):/src alpine:3.18 sh -c '
    apk add --no-cache gcc musl-dev
    cd /src
    gcc -shared -fPIC -O2 -o hello-plugin.so hello-plugin.c
'
```

**Step 3: Deploy**

```bash
# Run guacd with your plugin
docker run -d \
    -v $(pwd)/hello-plugin.so:/tmp/guacd-plugin:ro \
    -p 4822:4822 \
    guacd
```

**Step 4: Test**

```bash
# Check logs when a session starts
docker logs -f <container_id>

# You should see:
# hello-plugin: Loaded!
# [Fri Jan 31 10:23:45 2026] 🟢 Session started: alice@prod-server (connection: abc-123)
```

---

## API Reference

### Header File

For standalone plugins, define the API inline (as shown in examples). For plugins built against guacd source:

```c
#include <guacamole/session-plugin.h>
```

### Constants

| Constant | Value | Description |
|----------|-------|-------------|
| `GUAC_SESSION_PLUGIN_API_VERSION` | `1` | Current API version - must match |
| `GUAC_SESSION_PLUGIN_MAX_LOADED` | `16` | Maximum plugins (future multi-plugin support) |

### Protocol Types

```c
typedef enum guac_session_protocol {
    GUAC_PROTOCOL_UNKNOWN    = 0,  /* Unknown/unsupported protocol */
    GUAC_PROTOCOL_SSH        = 1,  /* SSH terminal */
    GUAC_PROTOCOL_TELNET     = 2,  /* Telnet terminal */
    GUAC_PROTOCOL_RDP        = 3,  /* Remote Desktop Protocol */
    GUAC_PROTOCOL_VNC        = 4,  /* Virtual Network Computing */
    GUAC_PROTOCOL_KUBERNETES = 5   /* Kubernetes exec */
} guac_session_protocol;
```

### Plugin Context Structure

The context is passed to all callbacks and contains session information:

```c
typedef struct guac_session_plugin_context {
    
    /* === Your Plugin Data === */
    void* data;                     /* Store your state here */
    
    /* === Session Information (read-only) === */
    guac_session_protocol protocol; /* SSH, Telnet, RDP, etc. */
    const char* connection_id;      /* Unique ID for this session */
    const char* recording_path;     /* Directory for recordings */
    const char* recording_name;     /* Filename base for recordings */
    const char* username;           /* User connecting */
    const char* hostname;           /* Target server */
    int port;                       /* Target port */
    int active;                     /* Is session active? */
    
    /* === Internal (do not use) === */
    void* _dl_handle;               /* dlopen handle */
    const guac_session_plugin* _plugin;
    
} guac_session_plugin_context;
```

**Field Details:**

| Field | Example | Description |
|-------|---------|-------------|
| `data` | (your struct*) | Pointer to your plugin's state. Set in `init()`, use in callbacks, free in `destroy()`. |
| `protocol` | `GUAC_PROTOCOL_SSH` | Which protocol this session uses |
| `connection_id` | `"abc-123-def"` | Unique identifier for this session |
| `recording_path` | `"/var/recordings"` | From connection settings - where to save files |
| `recording_name` | `"session-2026-01-31"` | From connection settings - base filename |
| `username` | `"alice"` | Username from connection parameters |
| `hostname` | `"prod-server-01"` | Target hostname |
| `port` | `22` | Target port |

### Plugin Structure

```c
struct guac_session_plugin {

    /* === Identification === */
    const char* name;        /* e.g., "my-plugin" */
    const char* version;     /* e.g., "1.0.0" */
    int api_version;         /* MUST be GUAC_SESSION_PLUGIN_API_VERSION */

    /* === Lifecycle Callbacks === */
    guac_session_plugin_init_fn* init;       /* Session start */
    guac_session_plugin_destroy_fn* destroy; /* Session end */

    /* === Terminal Data (SSH/Telnet/Kubernetes) === */
    guac_session_plugin_data_fn* on_ssh_input;   /* Keystrokes: User → Server */
    guac_session_plugin_data_fn* on_ssh_output;  /* Output: Server → User */

    /* === RDP Data === */
    guac_session_plugin_data_fn* on_rdp_input;   /* Client → Server */
    guac_session_plugin_data_fn* on_rdp_output;  /* Server → Client */

    /* === Reserved (set to NULL) === */
    void* _reserved[8];

};
```

### Callback Signatures

#### Init Callback

```c
typedef int guac_session_plugin_init_fn(guac_session_plugin_context* ctx);
```

**When called:** Once when a session starts, before any data flows.

**What to do:**
- Allocate your state structure
- Store it in `ctx->data`
- Open files, connections, initialize resources
- Return `0` on success

**Example:**
```c
typedef struct {
    FILE* log_file;
    int event_count;
    pthread_mutex_t lock;
} my_state;

static int my_init(guac_session_plugin_context* ctx) {
    my_state* state = calloc(1, sizeof(my_state));
    if (!state) return -1;
    
    /* Open log file using recording path */
    char path[256];
    snprintf(path, sizeof(path), "%s/%s.log",
             ctx->recording_path, ctx->recording_name);
    state->log_file = fopen(path, "w");
    
    pthread_mutex_init(&state->lock, NULL);
    
    ctx->data = state;
    return 0;
}
```

#### Destroy Callback

```c
typedef void guac_session_plugin_destroy_fn(guac_session_plugin_context* ctx);
```

**When called:** Once when the session ends (user disconnects or timeout).

**What to do:**
- Flush any buffered data
- Close files and connections
- Free your state structure
- Set `ctx->data = NULL`

**Example:**
```c
static void my_destroy(guac_session_plugin_context* ctx) {
    my_state* state = (my_state*)ctx->data;
    if (!state) return;
    
    pthread_mutex_lock(&state->lock);
    
    if (state->log_file) {
        fprintf(state->log_file, "Total events: %d\n", state->event_count);
        fclose(state->log_file);
    }
    
    pthread_mutex_unlock(&state->lock);
    pthread_mutex_destroy(&state->lock);
    
    free(state);
    ctx->data = NULL;
}
```

#### Data Callbacks

```c
typedef int guac_session_plugin_data_fn(
    guac_session_plugin_context* ctx,
    const char* data,
    int length
);
```

**Parameters:**

| Parameter | Description |
|-----------|-------------|
| `ctx` | Plugin context with session info and your `data` pointer |
| `data` | Raw bytes (NOT null-terminated!) |
| `length` | Number of bytes in `data` |

**Return value:** `0` on success, non-zero on error (logged but session continues)

**Which callback for which protocol:**

| Protocol | Input Callback | Output Callback |
|----------|----------------|-----------------|
| SSH | `on_ssh_input` | `on_ssh_output` |
| Telnet | `on_ssh_input` | `on_ssh_output` |
| Kubernetes | `on_ssh_input` | `on_ssh_output` |
| RDP | `on_rdp_input` | `on_rdp_output` |

**Example:**
```c
static int my_on_output(guac_session_plugin_context* ctx,
        const char* data, int length) {
    
    my_state* state = (my_state*)ctx->data;
    if (!state || !state->log_file) return 0;
    
    pthread_mutex_lock(&state->lock);
    
    /* Write raw data to log file */
    fwrite(data, 1, length, state->log_file);
    state->event_count++;
    
    pthread_mutex_unlock(&state->lock);
    
    return 0;
}
```

### Entry Point Function

Every plugin must export this function:

```c
const guac_session_plugin* guac_session_plugin_entry(void);
```

**Must:**
- Return a pointer to your plugin definition (static recommended)
- Be exported (visible symbol)
- Use exactly this name

**Example:**
```c
/* Make symbol visible */
#define GUAC_SESSION_PLUGIN_ENTRY \
    __attribute__((visibility("default"))) \
    const guac_session_plugin* guac_session_plugin_entry(void)

/* Plugin definition */
static const guac_session_plugin my_plugin = {
    .name = "my-plugin",
    .version = "1.0.0",
    .api_version = GUAC_SESSION_PLUGIN_API_VERSION,
    /* ... callbacks ... */
};

/* Entry point */
GUAC_SESSION_PLUGIN_ENTRY {
    fprintf(stderr, "my-plugin: Loaded!\n");
    return &my_plugin;
}
```

---

## Complete Plugin Examples

### Example 1: Simple Logger

Logs all session activity to a file with timestamps.

```c
/*
 * Simple Logger Plugin
 * Logs all terminal I/O with timestamps to a file.
 *
 * Build: gcc -shared -fPIC -o logger-plugin.so logger-plugin.c -lpthread
 */

#include <errno.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/time.h>
#include <time.h>

#define GUAC_SESSION_PLUGIN_API_VERSION 1

/* API definitions (abbreviated - see full examples) */
typedef enum { GUAC_PROTOCOL_SSH = 1 } guac_session_protocol;
typedef struct guac_session_plugin_context {
    void* data;
    guac_session_protocol protocol;
    const char* connection_id;
    const char* recording_path;
    const char* recording_name;
    const char* username;
    const char* hostname;
    int port;
    int active;
    void* _dl_handle;
    void* _plugin;
} guac_session_plugin_context;

typedef int (*guac_session_plugin_init_fn)(guac_session_plugin_context*);
typedef void (*guac_session_plugin_destroy_fn)(guac_session_plugin_context*);
typedef int (*guac_session_plugin_data_fn)(guac_session_plugin_context*, const char*, int);

typedef struct guac_session_plugin {
    const char* name;
    const char* version;
    int api_version;
    guac_session_plugin_init_fn init;
    guac_session_plugin_destroy_fn destroy;
    guac_session_plugin_data_fn on_ssh_input;
    guac_session_plugin_data_fn on_ssh_output;
    guac_session_plugin_data_fn on_rdp_input;
    guac_session_plugin_data_fn on_rdp_output;
    void* _reserved[8];
} guac_session_plugin;

/* Plugin state */
typedef struct {
    FILE* log_file;
    pthread_mutex_t lock;
    struct timeval start_time;
    size_t input_bytes;
    size_t output_bytes;
} logger_state;

/* Get elapsed time in seconds */
static double get_elapsed(logger_state* state) {
    struct timeval now;
    gettimeofday(&now, NULL);
    return (now.tv_sec - state->start_time.tv_sec) +
           (now.tv_usec - state->start_time.tv_usec) / 1000000.0;
}

/* Escape non-printable characters for logging */
static void write_escaped(FILE* f, const char* data, int length) {
    for (int i = 0; i < length; i++) {
        unsigned char c = data[i];
        if (c >= 32 && c < 127) {
            fputc(c, f);
        } else if (c == '\n') {
            fprintf(f, "\\n");
        } else if (c == '\r') {
            fprintf(f, "\\r");
        } else if (c == '\t') {
            fprintf(f, "\\t");
        } else if (c == '\x1b') {
            fprintf(f, "\\e");
        } else {
            fprintf(f, "\\x%02x", c);
        }
    }
}

static int logger_init(guac_session_plugin_context* ctx) {
    logger_state* state = calloc(1, sizeof(logger_state));
    if (!state) {
        fprintf(stderr, "logger-plugin: Failed to allocate state\n");
        return -1;
    }

    pthread_mutex_init(&state->lock, NULL);
    gettimeofday(&state->start_time, NULL);

    /* Create log file path */
    if (ctx->recording_path && ctx->recording_name) {
        char path[512];
        snprintf(path, sizeof(path), "%s/%s.log",
                 ctx->recording_path, ctx->recording_name);
        
        state->log_file = fopen(path, "w");
        if (!state->log_file) {
            fprintf(stderr, "logger-plugin: Cannot open %s: %s\n",
                    path, strerror(errno));
        } else {
            /* Write header */
            time_t now = time(NULL);
            fprintf(state->log_file,
                    "=== Session Log ===\n"
                    "Time: %s"
                    "User: %s\n"
                    "Host: %s:%d\n"
                    "Connection ID: %s\n"
                    "===================\n\n",
                    ctime(&now),
                    ctx->username ? ctx->username : "(unknown)",
                    ctx->hostname ? ctx->hostname : "(unknown)",
                    ctx->port,
                    ctx->connection_id ? ctx->connection_id : "(unknown)");
            fflush(state->log_file);
            fprintf(stderr, "logger-plugin: Logging to %s\n", path);
        }
    } else {
        fprintf(stderr, "logger-plugin: No recording path configured\n");
    }

    ctx->data = state;
    return 0;
}

static int logger_on_input(guac_session_plugin_context* ctx,
        const char* data, int length) {
    
    logger_state* state = (logger_state*)ctx->data;
    if (!state || !state->log_file) return 0;

    pthread_mutex_lock(&state->lock);
    
    fprintf(state->log_file, "[%8.3f] INPUT (%d bytes): ",
            get_elapsed(state), length);
    write_escaped(state->log_file, data, length);
    fprintf(state->log_file, "\n");
    fflush(state->log_file);
    
    state->input_bytes += length;
    
    pthread_mutex_unlock(&state->lock);
    return 0;
}

static int logger_on_output(guac_session_plugin_context* ctx,
        const char* data, int length) {
    
    logger_state* state = (logger_state*)ctx->data;
    if (!state || !state->log_file) return 0;

    pthread_mutex_lock(&state->lock);
    
    fprintf(state->log_file, "[%8.3f] OUTPUT (%d bytes): ",
            get_elapsed(state), length);
    write_escaped(state->log_file, data, length);
    fprintf(state->log_file, "\n");
    fflush(state->log_file);
    
    state->output_bytes += length;
    
    pthread_mutex_unlock(&state->lock);
    return 0;
}

static void logger_destroy(guac_session_plugin_context* ctx) {
    logger_state* state = (logger_state*)ctx->data;
    if (!state) return;

    pthread_mutex_lock(&state->lock);
    
    if (state->log_file) {
        fprintf(state->log_file,
                "\n=== Session Summary ===\n"
                "Duration: %.2f seconds\n"
                "Input bytes: %zu\n"
                "Output bytes: %zu\n"
                "=======================\n",
                get_elapsed(state),
                state->input_bytes,
                state->output_bytes);
        fclose(state->log_file);
    }
    
    pthread_mutex_unlock(&state->lock);
    pthread_mutex_destroy(&state->lock);
    
    free(state);
    ctx->data = NULL;
    
    fprintf(stderr, "logger-plugin: Session ended\n");
}

static const guac_session_plugin logger_plugin = {
    .name = "logger-plugin",
    .version = "1.0.0",
    .api_version = GUAC_SESSION_PLUGIN_API_VERSION,
    .init = logger_init,
    .destroy = logger_destroy,
    .on_ssh_input = logger_on_input,
    .on_ssh_output = logger_on_output,
    .on_rdp_input = NULL,
    .on_rdp_output = NULL,
    ._reserved = {NULL}
};

__attribute__((visibility("default")))
const guac_session_plugin* guac_session_plugin_entry(void) {
    fprintf(stderr, "logger-plugin: Loaded\n");
    return &logger_plugin;
}
```

**Sample output (session.log):**
```
=== Session Log ===
Time: Fri Jan 31 10:23:45 2026
User: alice
Host: prod-server:22
Connection ID: abc-123-def
===================

[   0.152] OUTPUT (38 bytes): Welcome to Ubuntu 22.04.3 LTS\r\n
[   0.153] OUTPUT (15 bytes): alice@prod:~$ 
[   2.387] INPUT (1 bytes): l
[   2.388] OUTPUT (1 bytes): l
[   2.563] INPUT (1 bytes): s
[   2.564] OUTPUT (1 bytes): s
[   2.720] INPUT (1 bytes): \r
[   2.721] OUTPUT (2 bytes): \r\n
[   2.723] OUTPUT (45 bytes): Documents  Downloads  Pictures  config.yaml\r\n
[   2.724] OUTPUT (15 bytes): alice@prod:~$ 

=== Session Summary ===
Duration: 45.23 seconds
Input bytes: 234
Output bytes: 15678
=======================
```

---

### Example 2: Asciinema Recording Plugin

See the complete implementation at [examples/asciinema-plugin/asciinema-plugin.c](../examples/asciinema-plugin/asciinema-plugin.c).

This plugin records sessions using the asciinema CLI, producing `.cast` files that can be:
- Played back with `asciinema play`
- Embedded in web pages
- Uploaded to asciinema.org
- Converted to GIF/video

**Key architecture:**
```
                    ┌─────────────────────────────┐
 on_ssh_input()────▶│      PTY Master             │────▶ asciinema stdin ──▶ "i" events
                    │  (pseudo-terminal)          │
                    └─────────────────────────────┘

                    ┌─────────────────────────────┐
 on_ssh_output()───▶│      FIFO                   │────▶ cat reads ──▶ stdout ──▶ "o" events
                    │  (named pipe)               │
                    └─────────────────────────────┘
                                                              │
                                                              ▼
                                                      ┌───────────────┐
                                                      │ session.cast  │
                                                      └───────────────┘
```

---

## Building Plugins

### Compilation Requirements

| Requirement | Description |
|-------------|-------------|
| C compiler | GCC, Clang, or compatible |
| Position-independent code | `-fPIC` flag required |
| Shared library output | `-shared` flag |
| Alpine compatibility | Use musl libc (via Docker) for Alpine-based guacd |

### Build Script Template

```bash
#!/bin/bash
# build-plugin.sh - Build a plugin for Alpine-based guacd

PLUGIN_NAME="${1:-my-plugin}"
PLUGIN_SRC="${PLUGIN_NAME}.c"
PLUGIN_OUT="${PLUGIN_NAME}.so"

# Ensure we build for Alpine (musl libc)
docker run --rm -v "$(pwd):/src" alpine:3.18 sh -c "
    apk add --no-cache gcc musl-dev linux-headers
    cd /src
    gcc -shared -fPIC -O2 -Wall \
        -o ${PLUGIN_OUT} ${PLUGIN_SRC} \
        -lpthread -lutil
    echo 'Built: ${PLUGIN_OUT}'
"

# Verify
if [ -f "${PLUGIN_OUT}" ]; then
    echo "✅ Build successful: ${PLUGIN_OUT}"
    file "${PLUGIN_OUT}"
else
    echo "❌ Build failed"
    exit 1
fi
```

### Dockerfile.plugin Template

```dockerfile
# Build stage
FROM alpine:3.18 AS builder

RUN apk add --no-cache gcc musl-dev linux-headers

WORKDIR /build
COPY *.c *.h ./

# Build with optimization and all warnings
RUN gcc -shared -fPIC -O2 -Wall -Wextra \
        -o plugin.so *.c \
        -lpthread -lutil

# Output stage
FROM alpine:3.18
COPY --from=builder /build/plugin.so /plugin.so

# Copy to mounted volume
CMD ["cp", "/plugin.so", "/out/"]
```

**Usage:**
```bash
docker build -f Dockerfile.plugin -t my-plugin-builder .
docker run --rm -v $(pwd)/build:/out my-plugin-builder
```

### Common Linker Flags

| Flag | When to use |
|------|-------------|
| `-lpthread` | Using mutexes, threads |
| `-lutil` | Using `forkpty()`, `openpty()` |
| `-lm` | Using math functions |
| `-lcurl` | HTTP requests (if available) |

---

## Deployment

### Docker Compose (Recommended)

```yaml
version: '3.8'

services:
  guacd:
    image: guacamole/guacd:latest
    # Or build from source:
    # build:
    #   context: ./guacamole-server
    
    volumes:
      # Mount your plugin (REQUIRED)
      - ./plugins/my-plugin.so:/tmp/guacd-plugin:ro
      
      # Recording output directory (if needed)
      - recordings:/var/recordings
      
    ports:
      - "4822:4822"
    
    environment:
      # Enable debug logging (optional)
      GUACD_LOG_LEVEL: debug

  guacamole:
    image: guacamole/guacamole:latest
    depends_on:
      - guacd
    ports:
      - "8080:8080"
    environment:
      GUACD_HOSTNAME: guacd
      GUACD_PORT: 4822

volumes:
  recordings:
```

### Docker Run

```bash
# Basic plugin deployment
docker run -d \
    --name guacd \
    -v /path/to/my-plugin.so:/tmp/guacd-plugin:ro \
    -p 4822:4822 \
    guacamole/guacd

# With recordings directory
docker run -d \
    --name guacd \
    -v /path/to/my-plugin.so:/tmp/guacd-plugin:ro \
    -v /var/guac-recordings:/var/recordings \
    -p 4822:4822 \
    guacamole/guacd

# With debug logging
docker run -d \
    --name guacd \
    -e GUACD_LOG_LEVEL=debug \
    -v /path/to/my-plugin.so:/tmp/guacd-plugin:ro \
    -p 4822:4822 \
    guacamole/guacd
```

### Asciinema Plugin Deployment

The asciinema plugin requires Python and the asciinema package:

```yaml
services:
  guacd:
    build:
      context: ./guacamole-server
    volumes:
      # Plugin
      - ./asciinema-plugin/build/asciinema-plugin.so:/tmp/guacd-plugin:ro
      
      # Asciinema + Python bundle (extracted from Alpine)
      - ./asciinema-plugin/asciinema-bundle/asciinema:/usr/bin/asciinema:ro
      - ./asciinema-plugin/asciinema-bundle/python3:/usr/bin/python3:ro
      - ./asciinema-plugin/asciinema-bundle/libpython3.11.so.1.0:/usr/lib/libpython3.11.so.1.0:ro
      - ./asciinema-plugin/asciinema-bundle/lib/python3.11:/usr/lib/python3.11:ro
      
      # Recording output
      - recordings:/var/recordings
```

### Verify Deployment

```bash
# Check plugin loaded
docker logs guacd 2>&1 | grep -i plugin

# Expected output:
# INFO: Loading session plugin from "/tmp/guacd-plugin"...
# INFO: Plugin registered: my-plugin v1.0.0 (API v1)

# Check plugin file
docker exec guacd ls -la /tmp/guacd-plugin
docker exec guacd file /tmp/guacd-plugin

# Check for missing libraries
docker exec guacd ldd /tmp/guacd-plugin
```

---

## Configuration

### Connection Parameters

Plugins receive configuration through the `guac_session_plugin_context`. Set these in your Guacamole connection settings:

| Parameter | Context Field | Example |
|-----------|---------------|---------|
| `typescript-path` | `ctx->recording_path` | `/var/recordings` |
| `typescript-name` | `ctx->recording_name` | `session-2026-01-31` |
| `recording-path` | `ctx->recording_path` (fallback) | `/var/recordings` |
| `recording-name` | `ctx->recording_name` (fallback) | `session-2026-01-31` |
| `hostname` | `ctx->hostname` | `prod-server-01` |
| `username` | `ctx->username` | `alice` |
| `port` | `ctx->port` | `22` |

### Environment Variables

Plugins can use standard environment variables:

```c
static int my_init(guac_session_plugin_context* ctx) {
    /* Read custom configuration from environment */
    const char* webhook_url = getenv("PLUGIN_WEBHOOK_URL");
    const char* log_level = getenv("PLUGIN_LOG_LEVEL");
    
    /* Use defaults if not set */
    if (!webhook_url) webhook_url = "http://localhost:8080/webhook";
    if (!log_level) log_level = "info";
    
    /* ... */
}
```

**Docker:**
```yaml
services:
  guacd:
    environment:
      PLUGIN_WEBHOOK_URL: "https://hooks.slack.com/xxx"
      PLUGIN_LOG_LEVEL: "debug"
```

---

## Best Practices

### Memory Management

```c
/* ✅ GOOD: Proper allocation and cleanup */
static int my_init(guac_session_plugin_context* ctx) {
    my_state* state = calloc(1, sizeof(my_state));  /* Zero-initialized */
    if (!state) {
        fprintf(stderr, "my-plugin: Memory allocation failed\n");
        return -1;  /* Signal failure */
    }
    
    /* Initialize all fields */
    state->file = NULL;
    pthread_mutex_init(&state->lock, NULL);
    
    ctx->data = state;
    return 0;
}

static void my_destroy(guac_session_plugin_context* ctx) {
    my_state* state = (my_state*)ctx->data;
    if (!state) return;  /* Already cleaned up */
    
    /* Clean up in reverse order of allocation */
    pthread_mutex_lock(&state->lock);
    if (state->file) {
        fclose(state->file);
        state->file = NULL;
    }
    pthread_mutex_unlock(&state->lock);
    
    pthread_mutex_destroy(&state->lock);
    
    free(state);
    ctx->data = NULL;  /* Prevent double-free */
}

/* ❌ BAD: Memory leaks */
static int bad_init(guac_session_plugin_context* ctx) {
    my_state* state = malloc(sizeof(my_state));  /* Not zeroed */
    state->buffer = malloc(1024);                 /* Leaked if init fails */
    
    if (some_condition_fails()) {
        return -1;  /* Leaks state and buffer! */
    }
    /* ... */
}
```

### Thread Safety

Data callbacks can be called from different threads:

```c
/* ✅ GOOD: Mutex-protected writes */
static int my_on_output(guac_session_plugin_context* ctx,
        const char* data, int length) {
    
    my_state* state = (my_state*)ctx->data;
    
    pthread_mutex_lock(&state->lock);
    fwrite(data, 1, length, state->file);
    pthread_mutex_unlock(&state->lock);
    
    return 0;
}

/* ❌ BAD: Race condition */
static int bad_on_output(guac_session_plugin_context* ctx,
        const char* data, int length) {
    
    my_state* state = (my_state*)ctx->data;
    fwrite(data, 1, length, state->file);  /* Not thread-safe! */
    return 0;
}
```

### Binary Data Handling

Data is raw bytes, NOT null-terminated strings:

```c
/* ✅ GOOD: Respect length parameter */
static int my_on_output(guac_session_plugin_context* ctx,
        const char* data, int length) {
    
    /* Write exactly 'length' bytes */
    fwrite(data, 1, length, file);
    
    /* Or copy to null-terminated buffer */
    char* str = malloc(length + 1);
    memcpy(str, data, length);
    str[length] = '\0';
    printf("Data: %s\n", str);
    free(str);
    
    return 0;
}

/* ❌ BAD: Assumes null-termination */
static int bad_on_output(guac_session_plugin_context* ctx,
        const char* data, int length) {
    
    printf("Data: %s\n", data);    /* WRONG: data may not be null-terminated */
    strlen(data);                   /* WRONG: reads past buffer */
    strcpy(buffer, data);          /* WRONG: buffer overflow */
    
    return 0;
}
```

### Error Handling

```c
/* ✅ GOOD: Graceful error handling */
static int my_on_output(guac_session_plugin_context* ctx,
        const char* data, int length) {
    
    my_state* state = (my_state*)ctx->data;
    
    /* Check state validity */
    if (!state || !state->file) {
        return 0;  /* Silently skip if not initialized */
    }
    
    pthread_mutex_lock(&state->lock);
    
    ssize_t written = fwrite(data, 1, length, state->file);
    if (written < length) {
        /* Log error but don't crash */
        fprintf(stderr, "my-plugin: Write failed: %s\n", strerror(errno));
        pthread_mutex_unlock(&state->lock);
        return -1;  /* Signal error (logged, session continues) */
    }
    
    pthread_mutex_unlock(&state->lock);
    return 0;
}
```

### Logging

```c
/* ✅ GOOD: Prefixed, useful logging */
#define LOG_PREFIX "my-plugin: "

#define LOG_INFO(fmt, ...) \
    fprintf(stderr, LOG_PREFIX fmt "\n", ##__VA_ARGS__)

#define LOG_ERROR(fmt, ...) \
    fprintf(stderr, LOG_PREFIX "ERROR: " fmt "\n", ##__VA_ARGS__)

static int my_init(guac_session_plugin_context* ctx) {
    LOG_INFO("Initializing for %s@%s", ctx->username, ctx->hostname);
    
    if (some_error) {
        LOG_ERROR("Failed to initialize: %s", strerror(errno));
        return -1;
    }
    
    return 0;
}
```

---

## Debugging

### Enable Debug Logging

```bash
# Docker
docker run -e GUACD_LOG_LEVEL=debug ...

# Native
guacd -f -L debug
```

### View Logs

```bash
# Docker - follow logs
docker logs -f guacd 2>&1 | grep my-plugin

# Docker - last 100 lines
docker logs --tail 100 guacd

# Filter for plugin messages
docker logs guacd 2>&1 | grep -E "(plugin|my-plugin)"
```

### Common Issues and Solutions

| Issue | Symptom | Solution |
|-------|---------|----------|
| Plugin not loading | No "Plugin registered" message | Check path, permissions, ldd |
| Undefined symbols | Error on load | Link missing libraries (-lpthread, -lutil) |
| Segfault in callback | Crash during session | Check null pointers, buffer sizes |
| No callbacks called | Plugin loads but no data | Verify correct callback names (ssh vs rdp) |
| musl/glibc mismatch | "not found" errors | Rebuild with Docker for Alpine |

### Debug Checklist

```bash
# 1. Check plugin file exists
docker exec guacd ls -la /tmp/guacd-plugin

# 2. Check file type (should be ELF shared object)
docker exec guacd file /tmp/guacd-plugin

# 3. Check for missing dependencies
docker exec guacd ldd /tmp/guacd-plugin

# 4. Check symbol is exported
docker exec guacd sh -c 'readelf -s /tmp/guacd-plugin | grep plugin_entry'

# 5. Check logs for errors
docker logs guacd 2>&1 | tail -50
```

### Add Debug Output to Plugin

```c
static int debug_init(guac_session_plugin_context* ctx) {
    fprintf(stderr, "=== DEBUG: Plugin Init ===\n");
    fprintf(stderr, "  protocol: %d\n", ctx->protocol);
    fprintf(stderr, "  connection_id: %s\n", ctx->connection_id);
    fprintf(stderr, "  username: %s\n", ctx->username);
    fprintf(stderr, "  hostname: %s\n", ctx->hostname);
    fprintf(stderr, "  port: %d\n", ctx->port);
    fprintf(stderr, "  recording_path: %s\n", ctx->recording_path);
    fprintf(stderr, "  recording_name: %s\n", ctx->recording_name);
    fprintf(stderr, "==========================\n");
    return 0;
}

static int debug_on_output(guac_session_plugin_context* ctx,
        const char* data, int length) {
    fprintf(stderr, "DEBUG: on_ssh_output called, %d bytes\n", length);
    /* Hex dump first 32 bytes */
    for (int i = 0; i < length && i < 32; i++) {
        fprintf(stderr, "%02x ", (unsigned char)data[i]);
    }
    fprintf(stderr, "\n");
    return 0;
}
```

---

## API Versioning

### Version Compatibility

| API Version | guacd Version | Changes |
|-------------|---------------|---------|
| 1 | 1.6.0+ | Initial release: SSH, RDP callbacks |

### Checking Version

```c
static int my_init(guac_session_plugin_context* ctx) {
    /* This check is done by guacd, but you can add your own */
    #if GUAC_SESSION_PLUGIN_API_VERSION < 1
    #error "Plugin requires API version 1 or higher"
    #endif
    
    return 0;
}
```

### Future Expansion

The `_reserved` array allows future additions without breaking binary compatibility:

```c
typedef struct guac_session_plugin {
    /* ... existing fields ... */
    
    void* _reserved[8];  /* Reserved for future use */
    
} guac_session_plugin;
```

Potential future additions:
- VNC data callbacks
- Clipboard events
- File transfer hooks
- Resize notifications
- Authentication hooks

---

## License

The Session Plugin API is part of Apache Guacamole and is licensed under the Apache License, Version 2.0.

## See Also

- [Asciinema Plugin Example](../examples/asciinema-plugin/)
- [Apache Guacamole Documentation](https://guacamole.apache.org/doc/)
- [Asciinema Documentation](https://docs.asciinema.org/)
