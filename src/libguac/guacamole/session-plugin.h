/*
 * Licensed to the Apache Software Foundation (ASF) under one
 * or more contributor license agreements.  See the NOTICE file
 * distributed with this work for additional information
 * regarding copyright ownership.  The ASF licenses this file
 * to you under the Apache License, Version 2.0 (the
 * "License"); you may not use this file except in compliance
 * with the License.  You may obtain a copy of the License at
 *
 *   http://www.apache.org/licenses/LICENSE-2.0
 *
 * Unless required by applicable law or agreed to in writing,
 * software distributed under the License is distributed on an
 * "AS IS" BASIS, WITHOUT WARRANTIES OR CONDITIONS OF ANY
 * KIND, either express or implied.  See the License for the
 * specific language governing permissions and limitations
 * under the License.
 */

#ifndef GUAC_SESSION_PLUGIN_H
#define GUAC_SESSION_PLUGIN_H

/**
 * Generic session plugin interface for guacamole-server.
 * 
 * Plugins are loaded as shared libraries (.so files) at runtime using dlopen.
 * This allows users to create custom plugins for recording, auditing, or
 * processing raw session data across different protocols.
 *
 * The plugin intercepts RAW protocol data:
 * 
 * - SSH/Telnet/Kubernetes: Terminal I/O bytes (stdin/stdout)
 * - RDP: Raw RDP protocol data (inbound/outbound network bytes)
 * - VNC: Raw VNC/RFB protocol data (inbound/outbound network bytes)
 *
 * This enables session recording and replay at the protocol level.
 *
 * To create a plugin:
 * 1. Implement the desired callback functions
 * 2. Export the entry point: guac_session_plugin_entry()
 * 3. Compile as a shared library: gcc -shared -fPIC -o myplugin.so myplugin.c
 * 4. Mount/specify the plugin path at /tmp/guacd-plugin (default)
 *
 * @file session-plugin.h
 */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/**
 * Plugin API version. Bump this when making breaking changes.
 * Plugins compiled against a different version won't load.
 */
#define GUAC_SESSION_PLUGIN_API_VERSION 1

/**
 * Maximum number of plugins that can be loaded simultaneously.
 */
#define GUAC_SESSION_PLUGIN_MAX_LOADED 8

/**
 * Macro to define the plugin entry point function.
 */
#define GUAC_SESSION_PLUGIN_ENTRY \
    __attribute__((visibility("default"))) \
    const guac_session_plugin* guac_session_plugin_entry(void)

/**
 * Protocol types that a plugin can handle.
 */
typedef enum guac_session_protocol {
    GUAC_PROTOCOL_UNKNOWN    = 0,
    GUAC_PROTOCOL_SSH        = 1,
    GUAC_PROTOCOL_TELNET     = 2,
    GUAC_PROTOCOL_RDP        = 3,
    GUAC_PROTOCOL_VNC        = 4,
    GUAC_PROTOCOL_KUBERNETES = 5
} guac_session_protocol;

/**
 * Forward declarations.
 */
typedef struct guac_session_plugin guac_session_plugin;
typedef struct guac_session_plugin_context guac_session_plugin_context;
typedef struct guac_session_plugin_manager guac_session_plugin_manager;

/**
 * Context passed to all plugin callbacks. Contains session information
 * and allows plugins to store their own state.
 */
struct guac_session_plugin_context {

    /**
     * Plugin-specific private data. Plugins can allocate and store
     * any state they need here during init.
     */
    void* data;

    /**
     * The protocol type for this session.
     */
    guac_session_protocol protocol;

    /**
     * Unique connection identifier.
     */
    const char* connection_id;

    /**
     * Recording path from connection settings, or NULL if not set.
     */
    const char* recording_path;

    /**
     * Recording name from connection settings, or NULL if not set.
     */
    const char* recording_name;

    /**
     * Username for the connection, or NULL if not set.
     */
    const char* username;

    /**
     * Target hostname, or NULL if not set.
     */
    const char* hostname;

    /**
     * Target port, or 0 if not set.
     */
    int port;

    /**
     * Whether the plugin context is currently active.
     */
    bool active;

    /* Internal fields - do not use in plugins */
    void* _dl_handle;
    const guac_session_plugin* _plugin;

};

/*
 * =============================================================================
 * CALLBACK TYPE DEFINITIONS
 * =============================================================================
 */

/**
 * Called when the session starts. Initialize plugin state here.
 *
 * @param ctx
 *     The plugin context. Store your state in ctx->data.
 *
 * @return
 *     Zero on success, non-zero to abort loading.
 */
typedef int guac_session_plugin_init_fn(guac_session_plugin_context* ctx);

/**
 * Called when the session ends. Cleanup plugin state here.
 *
 * @param ctx
 *     The plugin context. Free any resources in ctx->data.
 */
typedef void guac_session_plugin_destroy_fn(guac_session_plugin_context* ctx);

/**
 * Callback for raw data interception.
 *
 * @param ctx
 *     The plugin context.
 *
 * @param data
 *     The raw data bytes.
 *
 * @param length
 *     Length of the data in bytes.
 *
 * @return
 *     Zero on success, non-zero on error (logged but doesn't stop session).
 */
typedef int guac_session_plugin_data_fn(guac_session_plugin_context* ctx,
        const char* data, int length);

/*
 * =============================================================================
 * PLUGIN STRUCTURE
 * =============================================================================
 */

/**
 * Plugin definition structure. Plugins return a pointer to this
 * (typically a static instance) from their entry point function.
 * 
 * All callbacks are optional - set to NULL if not needed.
 */
struct guac_session_plugin {

    /**
     * Human-readable name of the plugin.
     */
    const char* name;

    /**
     * Version string (e.g., "1.0.0").
     */
    const char* version;

    /**
     * API version this plugin was compiled against.
     * Must equal GUAC_SESSION_PLUGIN_API_VERSION.
     */
    int api_version;

    /* Lifecycle callbacks */
    guac_session_plugin_init_fn* init;
    guac_session_plugin_destroy_fn* destroy;

    /* SSH/Telnet/Kubernetes terminal data callbacks */
    guac_session_plugin_data_fn* on_ssh_input;   /* User keystrokes → server */
    guac_session_plugin_data_fn* on_ssh_output;  /* Server output → user */

    /* RDP raw protocol data callbacks */
    guac_session_plugin_data_fn* on_rdp_input;   /* Client → RDP server */
    guac_session_plugin_data_fn* on_rdp_output;  /* RDP server → client */

    /* Reserved for future expansion (VNC, etc.) - set to NULL */
    void* _reserved[8];

};

/**
 * Entry point function signature.
 */
typedef const guac_session_plugin* guac_session_plugin_entry_fn(void);

/*
 * =============================================================================
 * PLUGIN MANAGER API
 * =============================================================================
 */

/**
 * Plugin manager that handles loading and dispatching to plugins.
 */
struct guac_session_plugin_manager {

    /**
     * Array of loaded plugin contexts.
     */
    guac_session_plugin_context plugins[GUAC_SESSION_PLUGIN_MAX_LOADED];

    /**
     * Number of loaded plugins.
     */
    int count;

    /**
     * Whether the manager is active.
     */
    bool active;

    /**
     * Protocol type for this manager.
     */
    guac_session_protocol protocol;

};

/**
 * Allocates a new plugin manager.
 *
 * @param protocol
 *     The protocol type for sessions managed by this manager.
 *
 * @return
 *     A newly allocated plugin manager, or NULL on failure.
 */
guac_session_plugin_manager* guac_session_plugin_manager_alloc(guac_session_protocol protocol);

/**
 * Loads a plugin from the specified shared library path.
 *
 * @param manager
 *     The plugin manager.
 *
 * @param plugin_path
 *     Path to the .so file.
 *
 * @param recording_path
 *     Recording path to pass to the plugin, or NULL.
 *
 * @param recording_name
 *     Recording name to pass to the plugin, or NULL.
 *
 * @param username
 *     Username to pass to the plugin, or NULL.
 *
 * @param hostname
 *     Hostname to pass to the plugin, or NULL.
 *
 * @param port
 *     Port number, or 0 if not applicable.
 *
 * @return
 *     Zero on success, non-zero on failure.
 */
int guac_session_plugin_load(guac_session_plugin_manager* manager,
        const char* plugin_path,
        const char* recording_path,
        const char* recording_name,
        const char* username,
        const char* hostname,
        int port);

/**
 * Notify plugins of SSH/terminal input (user keystrokes → server).
 */
int guac_session_plugin_notify_ssh_input(guac_session_plugin_manager* manager,
        const char* data, int length);

/**
 * Notify plugins of SSH/terminal output (server → user display).
 */
int guac_session_plugin_notify_ssh_output(guac_session_plugin_manager* manager,
        const char* data, int length);

/**
 * Notify plugins of RDP input (raw protocol data → RDP server).
 */
int guac_session_plugin_notify_rdp_input(guac_session_plugin_manager* manager,
        const char* data, int length);

/**
 * Notify plugins of RDP output (RDP server → raw protocol data).
 */
int guac_session_plugin_notify_rdp_output(guac_session_plugin_manager* manager,
        const char* data, int length);

/**
 * Frees the plugin manager and unloads all plugins.
 */
void guac_session_plugin_manager_free(guac_session_plugin_manager* manager);

#endif /* GUAC_SESSION_PLUGIN_H */
