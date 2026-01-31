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

#include "config.h"
#include "guacamole/session-plugin.h"
#include "guacamole/mem.h"

#include <dlfcn.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

guac_session_plugin_manager* guac_session_plugin_manager_alloc(guac_session_protocol protocol) {

    guac_session_plugin_manager* manager = 
        guac_mem_zalloc(sizeof(guac_session_plugin_manager));

    if (manager == NULL)
        return NULL;

    manager->count = 0;
    manager->active = true;
    manager->protocol = protocol;

    return manager;

}

int guac_session_plugin_load(guac_session_plugin_manager* manager,
        const char* plugin_path,
        const char* recording_path,
        const char* recording_name,
        const char* username,
        const char* hostname,
        int port) {

    if (manager == NULL || plugin_path == NULL) {
        fprintf(stderr, "session-plugin: Invalid arguments\n");
        return -1;
    }

    if (manager->count >= GUAC_SESSION_PLUGIN_MAX_LOADED) {
        fprintf(stderr, "session-plugin: Maximum plugins loaded\n");
        return -1;
    }

    /* Clear any existing error */
    dlerror();

    /* Load the shared library */
    void* handle = dlopen(plugin_path, RTLD_NOW | RTLD_LOCAL);
    if (handle == NULL) {
        fprintf(stderr, "session-plugin: Failed to load '%s': %s\n",
                plugin_path, dlerror());
        return -1;
    }

    /* Find the entry point function - use union to avoid pedantic warning
     * about casting between object and function pointer types */
    union {
        void* sym;
        guac_session_plugin_entry_fn* fn;
    } entry;
    
    entry.sym = dlsym(handle, "guac_session_plugin_entry");
    guac_session_plugin_entry_fn* entry_fn = entry.fn;
    
    if (entry_fn == NULL) {
        fprintf(stderr, "session-plugin: No entry point in '%s': %s\n",
                plugin_path, dlerror());
        dlclose(handle);
        return -1;
    }

    /* Call the entry point to get plugin definition */
    const guac_session_plugin* plugin = entry_fn();
    if (plugin == NULL) {
        fprintf(stderr, "session-plugin: Entry point returned NULL\n");
        dlclose(handle);
        return -1;
    }

    /* Verify API version compatibility */
    if (plugin->api_version != GUAC_SESSION_PLUGIN_API_VERSION) {
        fprintf(stderr, "session-plugin: API version mismatch "
                "(plugin: %d, expected: %d)\n", 
                plugin->api_version, GUAC_SESSION_PLUGIN_API_VERSION);
        dlclose(handle);
        return -1;
    }

    /* Initialize the context */
    guac_session_plugin_context* ctx = &manager->plugins[manager->count];
    memset(ctx, 0, sizeof(guac_session_plugin_context));

    ctx->data = NULL;
    ctx->protocol = manager->protocol;
    ctx->connection_id = NULL;  /* Set later if needed */
    ctx->recording_path = recording_path;
    ctx->recording_name = recording_name;
    ctx->username = username;
    ctx->hostname = hostname;
    ctx->port = port;
    ctx->active = true;
    ctx->_dl_handle = handle;
    ctx->_plugin = plugin;

    /* Call plugin init if provided */
    if (plugin->init != NULL) {
        int result = plugin->init(ctx);
        if (result != 0) {
            fprintf(stderr, "session-plugin: Plugin '%s' init failed\n",
                    plugin->name ? plugin->name : "unknown");
            dlclose(handle);
            return -1;
        }
    }

    manager->count++;

    fprintf(stderr, "session-plugin: Loaded '%s' v%s (API v%d) from '%s'\n",
            plugin->name ? plugin->name : "unknown",
            plugin->version ? plugin->version : "unknown",
            plugin->api_version,
            plugin_path);

    return 0;

}

/* Helper macro to generate notify functions */
#define DEFINE_NOTIFY_FN(fn_suffix, callback_field) \
int guac_session_plugin_notify_##fn_suffix(guac_session_plugin_manager* manager, \
        const char* data, int length) { \
    if (manager == NULL || !manager->active || data == NULL || length <= 0) \
        return 0; \
    int errors = 0; \
    for (int i = 0; i < manager->count; i++) { \
        guac_session_plugin_context* ctx = &manager->plugins[i]; \
        if (!ctx->active || ctx->_plugin == NULL) \
            continue; \
        if (ctx->_plugin->callback_field != NULL) { \
            int result = ctx->_plugin->callback_field(ctx, data, length); \
            if (result != 0) { \
                const char* plugin_name = ctx->_plugin->name; \
                fprintf(stderr, "session-plugin: '%s' " #callback_field " error\n", \
                        plugin_name ? plugin_name : "unknown"); \
                errors++; \
            } \
        } \
    } \
    return errors; \
}

DEFINE_NOTIFY_FN(ssh_input, on_ssh_input)
DEFINE_NOTIFY_FN(ssh_output, on_ssh_output)
DEFINE_NOTIFY_FN(rdp_input, on_rdp_input)
DEFINE_NOTIFY_FN(rdp_output, on_rdp_output)

void guac_session_plugin_manager_free(guac_session_plugin_manager* manager) {

    if (manager == NULL)
        return;

    manager->active = false;

    /* Destroy and unload all plugins */
    for (int i = 0; i < manager->count; i++) {
        guac_session_plugin_context* ctx = &manager->plugins[i];
        
        if (!ctx->active)
            continue;

        ctx->active = false;

        /* Call plugin destroy if provided */
        if (ctx->_plugin != NULL && ctx->_plugin->destroy != NULL) {
            ctx->_plugin->destroy(ctx);
        }

        /* Close the shared library */
        if (ctx->_dl_handle != NULL) {
            dlclose(ctx->_dl_handle);
            ctx->_dl_handle = NULL;
        }
    }

    guac_mem_free(manager);

}
