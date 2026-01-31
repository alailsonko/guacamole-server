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

#include "common/io.h"
#include "terminal/socket-hook.h"

#include <guacamole/mem.h>
#include <guacamole/client.h>

#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <fcntl.h>

/**
 * Attempts to connect to the Unix socket at the specified path.
 *
 * @param socket_path
 *     The path to the Unix domain socket.
 *
 * @return
 *     The file descriptor on success, or -1 on failure.
 */
static int connect_to_socket(const char* socket_path) {

    int fd = socket(AF_UNIX, SOCK_STREAM, 0);
    if (fd == -1)
        return -1;

    /* Set socket to non-blocking to avoid hanging on write */
    int flags = fcntl(fd, F_GETFL, 0);
    if (flags != -1)
        fcntl(fd, F_SETFL, flags | O_NONBLOCK);

    struct sockaddr_un addr;
    memset(&addr, 0, sizeof(addr));
    addr.sun_family = AF_UNIX;
    strncpy(addr.sun_path, socket_path, sizeof(addr.sun_path) - 1);

    if (connect(fd, (struct sockaddr*)&addr, sizeof(addr)) == -1) {
        close(fd);
        return -1;
    }

    return fd;
}

/**
 * Writes data to the socket, handling partial writes.
 *
 * @param fd
 *     The socket file descriptor.
 *
 * @param data
 *     The data to write.
 *
 * @param length
 *     The length of the data.
 *
 * @return
 *     Zero on success, non-zero on failure.
 */
static int write_to_socket(int fd, const char* data, int length) {

    int total_written = 0;

    while (total_written < length) {
        int written = write(fd, data + total_written, length - total_written);

        if (written < 0) {
            if (errno == EAGAIN || errno == EWOULDBLOCK) {
                /* Socket buffer is full, try again briefly */
                usleep(1000);
                continue;
            }
            return -1;
        }

        if (written == 0)
            return -1;

        total_written += written;
    }

    return 0;
}

guac_terminal_socket_hook* guac_terminal_socket_hook_alloc(
        const char* input_socket_path,
        const char* output_socket_path) {

    /* Validate parameters - need at least one socket */
    if ((input_socket_path == NULL || strlen(input_socket_path) == 0) &&
        (output_socket_path == NULL || strlen(output_socket_path) == 0))
        return NULL;

    /* Allocate hook structure */
    guac_terminal_socket_hook* hook = guac_mem_alloc(sizeof(guac_terminal_socket_hook));
    if (hook == NULL)
        return NULL;

    /* Initialize structure */
    memset(hook, 0, sizeof(guac_terminal_socket_hook));
    hook->input_socket_fd = -1;
    hook->output_socket_fd = -1;
    hook->active = false;

    /* Copy input socket path and connect */
    if (input_socket_path != NULL && strlen(input_socket_path) > 0) {
        strncpy(hook->input_socket_path, input_socket_path, GUAC_TERMINAL_SOCKET_HOOK_MAX_PATH - 1);
        hook->input_socket_path[GUAC_TERMINAL_SOCKET_HOOK_MAX_PATH - 1] = '\0';
        hook->input_socket_fd = connect_to_socket(input_socket_path);
    }

    /* Copy output socket path and connect */
    if (output_socket_path != NULL && strlen(output_socket_path) > 0) {
        strncpy(hook->output_socket_path, output_socket_path, GUAC_TERMINAL_SOCKET_HOOK_MAX_PATH - 1);
        hook->output_socket_path[GUAC_TERMINAL_SOCKET_HOOK_MAX_PATH - 1] = '\0';
        hook->output_socket_fd = connect_to_socket(output_socket_path);
    }

    /* Mark as active if at least one socket is connected */
    if (hook->input_socket_fd != -1 || hook->output_socket_fd != -1) {
        hook->active = true;
    }

    return hook;
}

int guac_terminal_socket_hook_flush(guac_terminal_socket_hook* hook) {
    /* Nothing to flush with direct writes */
    return 0;
}

int guac_terminal_socket_hook_write_input(guac_terminal_socket_hook* hook,
        const char* data, int length) {

    /* Do nothing if hook is NULL or no input socket */
    if (hook == NULL || hook->input_socket_fd == -1)
        return 0;

    /* Attempt to reconnect if needed */
    if (hook->input_socket_fd == -1 && hook->input_socket_path[0] != '\0') {
        hook->input_socket_fd = connect_to_socket(hook->input_socket_path);
        if (hook->input_socket_fd == -1)
            return -1;
    }

    /* Write directly to input socket (raw data, no header) */
    if (write_to_socket(hook->input_socket_fd, data, length) != 0) {
        close(hook->input_socket_fd);
        hook->input_socket_fd = -1;
        return -1;
    }

    return 0;
}

int guac_terminal_socket_hook_write_output(guac_terminal_socket_hook* hook,
        const char* data, int length) {

    /* Do nothing if hook is NULL or no output socket */
    if (hook == NULL || hook->output_socket_fd == -1)
        return 0;

    /* Log output for debugging */
    fprintf(stderr, "SOCKET_HOOK_OUTPUT: len=%d data='", length);
    for (int i = 0; i < length && i < 32; i++) {
        unsigned char c = data[i];
        if (c >= 32 && c < 127)
            fprintf(stderr, "%c", c);
        else
            fprintf(stderr, "\\x%02x", c);
    }
    fprintf(stderr, "'\n");

    /* Write directly to output socket (raw data, no header) */
    if (write_to_socket(hook->output_socket_fd, data, length) != 0) {
        close(hook->output_socket_fd);
        hook->output_socket_fd = -1;
        return -1;
    }

    return 0;
}

int guac_terminal_socket_hook_session_start(guac_terminal_socket_hook* hook,
        const char* session_id) {
    /* Not needed with raw sockets */
    return 0;
}

int guac_terminal_socket_hook_session_end(guac_terminal_socket_hook* hook) {
    /* Not needed with raw sockets */
    return 0;
}

void guac_terminal_socket_hook_free(guac_terminal_socket_hook* hook) {

    if (hook == NULL)
        return;

    /* Close input socket */
    if (hook->input_socket_fd != -1) {
        close(hook->input_socket_fd);
    }

    /* Close output socket */
    if (hook->output_socket_fd != -1) {
        close(hook->output_socket_fd);
    }

    guac_mem_free(hook);
}
