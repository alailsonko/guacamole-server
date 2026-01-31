/*
 * Asciinema Recording Plugin for Guacamole
 *
 * Records SSH/Telnet terminal sessions using the asciinema CLI.
 * The plugin spawns an asciinema process with a PTY and pipes terminal
 * output through it to create authentic recordings.
 *
 * Build:
 *   gcc -shared -fPIC -o asciinema-plugin.so asciinema-plugin.c -lpthread -lutil
 *
 * Usage:
 *   Mount the plugin to /tmp/guacd-plugin in the guacd container.
 *   Mount asciinema binary: -v /usr/bin/asciinema:/usr/bin/asciinema:ro
 *   Or set ASCIINEMA_PATH env var to a custom location.
 *   Set recording-path and recording-name connection parameters.
 *
 * Output:
 *   {recording-path}/{recording-name}.cast
 *
 * Licensed under the Apache License, Version 2.0.
 */

#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <pty.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/time.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>
#include <stdint.h>

/* Plugin API version - must match guacd */
#define GUAC_SESSION_PLUGIN_API_VERSION 1

/* Macro to define the plugin entry point */
#define GUAC_SESSION_PLUGIN_ENTRY \
    __attribute__((visibility("default"))) \
    const guac_session_plugin* guac_session_plugin_entry(void)

/* Protocol types */
typedef enum guac_session_protocol {
    GUAC_PROTOCOL_UNKNOWN    = 0,
    GUAC_PROTOCOL_SSH        = 1,
    GUAC_PROTOCOL_TELNET     = 2,
    GUAC_PROTOCOL_RDP        = 3,
    GUAC_PROTOCOL_VNC        = 4,
    GUAC_PROTOCOL_KUBERNETES = 5
} guac_session_protocol;

/* Forward declarations */
typedef struct guac_session_plugin guac_session_plugin;
typedef struct guac_session_plugin_context guac_session_plugin_context;

/**
 * Context passed to plugin callbacks.
 */
struct guac_session_plugin_context {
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
    const guac_session_plugin* _plugin;
};

/* Callback type definitions */
typedef int guac_session_plugin_init_fn(guac_session_plugin_context* ctx);
typedef void guac_session_plugin_destroy_fn(guac_session_plugin_context* ctx);
typedef int guac_session_plugin_data_fn(guac_session_plugin_context* ctx,
        const char* data, int length);

/**
 * Plugin definition structure.
 */
struct guac_session_plugin {
    const char* name;
    const char* version;
    int api_version;
    guac_session_plugin_init_fn* init;
    guac_session_plugin_destroy_fn* destroy;
    guac_session_plugin_data_fn* on_ssh_input;
    guac_session_plugin_data_fn* on_ssh_output;
    guac_session_plugin_data_fn* on_rdp_input;
    guac_session_plugin_data_fn* on_rdp_output;
    void* _reserved[8];
};

/* ============================================================================
 * Asciinema Plugin Implementation
 * ============================================================================ */

/* Path to asciinema binary - can be overridden with ASCIINEMA_PATH env var */
#define DEFAULT_ASCIINEMA_PATH "/usr/bin/asciinema"

/**
 * Plugin-specific data for asciinema recording.
 */
typedef struct asciinema_plugin_data {

    /** Master side of PTY connected to asciinema */
    int pty_master;

    /** File descriptor for writing to the output FIFO */
    int fifo_fd;

    /** Path to the output FIFO */
    char* fifo_path;

    /** PID of the asciinema process */
    pid_t asciinema_pid;

    /** Full path to the .cast file */
    char* cast_path;

    /** Mutex for thread-safe writes */
    pthread_mutex_t lock;

    /** Whether recording has started */
    int recording_active;

    /** Terminal width (default 80) */
    int width;

    /** Terminal height (default 24) */
    int height;

} asciinema_plugin_data;

/**
 * Creates the directory path if it doesn't exist.
 */
static int create_path(const char* path) {
    char* path_copy = strdup(path);
    if (path_copy == NULL)
        return -1;

    char* p = path_copy;
    
    /* Skip leading slash */
    if (*p == '/')
        p++;

    while (*p) {
        if (*p == '/') {
            *p = '\0';
            if (mkdir(path_copy, 0755) != 0 && errno != EEXIST) {
                free(path_copy);
                return -1;
            }
            *p = '/';
        }
        p++;
    }

    free(path_copy);
    return 0;
}

/**
 * Gets the path to the asciinema binary.
 */
static const char* get_asciinema_path(void) {
    const char* path = getenv("ASCIINEMA_PATH");
    return path ? path : DEFAULT_ASCIINEMA_PATH;
}

/**
 * Plugin initialization callback.
 * Spawns asciinema process with a PTY.
 */
static int asciinema_plugin_init(guac_session_plugin_context* ctx) {
    
    fprintf(stderr, "asciinema-plugin: Initializing for protocol %d...\n", ctx->protocol);

    /* Allocate plugin data */
    asciinema_plugin_data* data = calloc(1, sizeof(asciinema_plugin_data));
    if (data == NULL) {
        fprintf(stderr, "asciinema-plugin: Failed to allocate memory\n");
        return -1;
    }

    data->pty_master = -1;
    data->fifo_fd = -1;
    data->fifo_path = NULL;
    data->asciinema_pid = -1;
    data->cast_path = NULL;
    data->recording_active = 0;
    data->width = 80;
    data->height = 24;
    pthread_mutex_init(&data->lock, NULL);

    ctx->data = data;

    /* Check if recording is configured */
    const char* recording_path = ctx->recording_path;
    const char* recording_name = ctx->recording_name;

    if (recording_path == NULL || recording_name == NULL) {
        fprintf(stderr, "asciinema-plugin: Recording disabled - "
                "recording-path=%s, recording-name=%s\n",
                recording_path ? recording_path : "(not set)",
                recording_name ? recording_name : "(not set)");
        return 0;
    }

    /* Create directory if needed */
    create_path(recording_path);

    /* Build the .cast file path */
    size_t path_len = strlen(recording_path) + strlen(recording_name) + 16;
    data->cast_path = malloc(path_len);
    if (data->cast_path == NULL) {
        fprintf(stderr, "asciinema-plugin: Failed to allocate path\n");
        return 0;
    }
    snprintf(data->cast_path, path_len, "%s/%s.cast",
            recording_path, recording_name);

    /* Create FIFO path for output */
    size_t fifo_len = strlen(recording_path) + strlen(recording_name) + 32;
    data->fifo_path = malloc(fifo_len);
    if (data->fifo_path == NULL) {
        fprintf(stderr, "asciinema-plugin: Failed to allocate FIFO path\n");
        free(data->cast_path);
        data->cast_path = NULL;
        return 0;
    }
    snprintf(data->fifo_path, fifo_len, "%s/.%s_output.fifo",
            recording_path, recording_name);

    /* Remove existing FIFO if any */
    unlink(data->fifo_path);

    /* Create the FIFO for output */
    if (mkfifo(data->fifo_path, 0600) != 0) {
        fprintf(stderr, "asciinema-plugin: Failed to create FIFO %s: %s\n",
                data->fifo_path, strerror(errno));
        free(data->cast_path);
        free(data->fifo_path);
        data->cast_path = NULL;
        data->fifo_path = NULL;
        return 0;
    }

    /* Check if asciinema exists */
    const char* asciinema_path = get_asciinema_path();
    if (access(asciinema_path, X_OK) != 0) {
        fprintf(stderr, "asciinema-plugin: asciinema not found at %s. "
                "Mount it to the container or set ASCIINEMA_PATH.\n", asciinema_path);
        return 0;
    }

    /* Set up terminal size for PTY */
    struct winsize ws = {
        .ws_row = data->height,
        .ws_col = data->width,
        .ws_xpixel = 0,
        .ws_ypixel = 0
    };

    /* Fork with PTY */
    pid_t pid = forkpty(&data->pty_master, NULL, NULL, &ws);
    
    if (pid < 0) {
        fprintf(stderr, "asciinema-plugin: forkpty failed: %s\n", strerror(errno));
        return 0;
    }

    if (pid == 0) {
        /* Child process - exec asciinema */
        
        /* Build title from username@hostname */
        char title[256];
        snprintf(title, sizeof(title), "%s@%s",
                ctx->username ? ctx->username : "user",
                ctx->hostname ? ctx->hostname : "localhost");

        /* Build command string with stty -echo -isig to prevent:
         * - echo: PTY echoing stdin back (would cause duplicate output)
         * - isig: Ctrl+C being interpreted as SIGINT (would kill recording)
         *
         * Using "cat < fifo" to read output from the FIFO:
         * - What we write to asciinema's stdin → "i" (input) events
         * - What cat reads from FIFO and outputs → "o" (output) events
         */
        char cmd[1024];
        snprintf(cmd, sizeof(cmd),
                "exec %s rec --stdin --overwrite -c 'stty -echo -isig; cat < \"%s\"' -t '%s' '%s'",
                asciinema_path, data->fifo_path, title, data->cast_path);

        /* Execute via shell */
        execlp("/bin/sh", "sh", "-c", cmd, (char*)NULL);

        /* If exec fails */
        fprintf(stderr, "asciinema-plugin: exec failed: %s\n", strerror(errno));
        _exit(1);
    }

    /* Parent process */
    data->asciinema_pid = pid;

    /* Open FIFO for writing (this will block until asciinema opens it for reading) */
    data->fifo_fd = open(data->fifo_path, O_WRONLY);
    if (data->fifo_fd < 0) {
        fprintf(stderr, "asciinema-plugin: Failed to open FIFO for writing: %s\n",
                strerror(errno));
        /* Kill the child and clean up */
        kill(pid, SIGTERM);
        waitpid(pid, NULL, 0);
        data->asciinema_pid = -1;
        unlink(data->fifo_path);
        return 0;
    }

    data->recording_active = 1;

    /* Set PTY master to non-blocking */
    int flags = fcntl(data->pty_master, F_GETFL, 0);
    fcntl(data->pty_master, F_SETFL, flags | O_NONBLOCK);

    fprintf(stderr, "asciinema-plugin: Recording to %s (asciinema PID %d)\n", 
            data->cast_path, pid);

    return 0;
}

/**
 * SSH output callback - writes terminal output to asciinema's PTY.
 */
static int asciinema_plugin_on_ssh_output(guac_session_plugin_context* ctx,
        const char* io_data, int length) {

    asciinema_plugin_data* data = (asciinema_plugin_data*) ctx->data;

    if (data == NULL || !data->recording_active || data->fifo_fd < 0)
        return 0;

    pthread_mutex_lock(&data->lock);
    
    /* Write to FIFO - cat will read it and asciinema records as "o" (output) events */
    ssize_t written = write(data->fifo_fd, io_data, length);
    
    pthread_mutex_unlock(&data->lock);

    if (written < 0 && errno != EAGAIN && errno != EWOULDBLOCK) {
        fprintf(stderr, "asciinema-plugin: Write to FIFO failed: %s\n", strerror(errno));
        return -1;
    }

    return 0;
}

/**
 * SSH input callback - writes user input to asciinema's stdin for "i" events.
 */
static int asciinema_plugin_on_ssh_input(guac_session_plugin_context* ctx,
        const char* io_data, int length) {

    asciinema_plugin_data* data = (asciinema_plugin_data*) ctx->data;

    if (data == NULL || !data->recording_active || data->pty_master < 0)
        return 0;

    pthread_mutex_lock(&data->lock);
    
    /* Write to PTY master (asciinema's stdin) - recorded as "i" (input) events */
    ssize_t written = write(data->pty_master, io_data, length);
    
    pthread_mutex_unlock(&data->lock);

    if (written < 0 && errno != EAGAIN && errno != EWOULDBLOCK) {
        fprintf(stderr, "asciinema-plugin: Write to PTY (input) failed: %s\n", strerror(errno));
        return -1;
    }

    return 0;
}

/**
 * Plugin destruction callback - cleanup resources and stop asciinema.
 */
static void asciinema_plugin_destroy(guac_session_plugin_context* ctx) {

    fprintf(stderr, "asciinema-plugin: Destroying...\n");

    asciinema_plugin_data* data = (asciinema_plugin_data*) ctx->data;

    if (data == NULL)
        return;

    pthread_mutex_lock(&data->lock);
    data->recording_active = 0;

    /* Close PTY master - this sends EOF to asciinema's stdin */
    if (data->pty_master >= 0) {
        close(data->pty_master);
        data->pty_master = -1;
    }

    /* Close FIFO - this sends EOF to cat */
    if (data->fifo_fd >= 0) {
        close(data->fifo_fd);
        data->fifo_fd = -1;
    }

    pthread_mutex_unlock(&data->lock);

    /* Wait for asciinema to finish writing the recording */
    if (data->asciinema_pid > 0) {
        fprintf(stderr, "asciinema-plugin: Waiting for asciinema (PID %d) to finish...\n",
                data->asciinema_pid);
        
        int status;
        int wait_result = waitpid(data->asciinema_pid, &status, 0);
        
        if (wait_result > 0) {
            if (WIFEXITED(status)) {
                fprintf(stderr, "asciinema-plugin: asciinema exited with code %d\n",
                        WEXITSTATUS(status));
            } else if (WIFSIGNALED(status)) {
                fprintf(stderr, "asciinema-plugin: asciinema killed by signal %d\n",
                        WTERMSIG(status));
            }
        }
        
        data->asciinema_pid = -1;
    }

    pthread_mutex_destroy(&data->lock);

    /* Report recording location */
    if (data->cast_path != NULL) {
        fprintf(stderr, "asciinema-plugin: Recording saved to %s\n", data->cast_path);
        free(data->cast_path);
    }

    /* Clean up FIFO */
    if (data->fifo_path != NULL) {
        unlink(data->fifo_path);
        free(data->fifo_path);
    }

    free(data);
    ctx->data = NULL;

    fprintf(stderr, "asciinema-plugin: Destroyed successfully\n");
}

/**
 * Plugin definition.
 * Records SSH/Telnet terminal sessions in asciinema format.
 */
static const guac_session_plugin asciinema_plugin = {
    .name = "asciinema-plugin",
    .version = "2.0.0",
    .api_version = GUAC_SESSION_PLUGIN_API_VERSION,
    .init = asciinema_plugin_init,
    .destroy = asciinema_plugin_destroy,
    .on_ssh_input = asciinema_plugin_on_ssh_input,
    .on_ssh_output = asciinema_plugin_on_ssh_output,
    .on_rdp_input = NULL,
    .on_rdp_output = NULL,
    ._reserved = {NULL}
};

/**
 * Plugin entry point.
 */
GUAC_SESSION_PLUGIN_ENTRY {
    fprintf(stderr, "asciinema-plugin: Entry point called\n");
    return &asciinema_plugin;
}
