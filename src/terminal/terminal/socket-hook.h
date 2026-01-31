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

#ifndef GUAC_TERMINAL_SOCKET_HOOK_H
#define GUAC_TERMINAL_SOCKET_HOOK_H

/**
 * Constants, structures, and function definitions related to terminal
 * I/O hooks that write to Unix sockets.
 *
 * @file socket-hook.h
 */

#include <stdbool.h>
#include <stdint.h>

/**
 * The maximum length of the Unix socket path.
 */
#define GUAC_TERMINAL_SOCKET_HOOK_MAX_PATH 256

/**
 * The default buffer size for the socket hook.
 */
#define GUAC_TERMINAL_SOCKET_HOOK_BUFFER_SIZE 4096

/**
 * Message type identifier for input data (user -> terminal).
 */
#define GUAC_TERMINAL_SOCKET_HOOK_MSG_INPUT  'I'

/**
 * Message type identifier for output data (terminal -> user).
 */
#define GUAC_TERMINAL_SOCKET_HOOK_MSG_OUTPUT 'O'

/**
 * Message type identifier for session start.
 */
#define GUAC_TERMINAL_SOCKET_HOOK_MSG_START  'S'

/**
 * Message type identifier for session end.
 */
#define GUAC_TERMINAL_SOCKET_HOOK_MSG_END    'E'

/**
 * Header structure for socket hook messages.
 * All messages sent through the socket hook follow this format.
 */
typedef struct guac_terminal_socket_hook_header {

    /**
     * The type of message (I=input, O=output, S=start, E=end).
     */
    char type;

    /**
     * The length of the data following this header.
     */
    uint32_t length;

} __attribute__((packed)) guac_terminal_socket_hook_header;

/**
 * An active socket hook that captures terminal I/O and writes it to
 * separate Unix domain sockets for input and output.
 */
typedef struct guac_terminal_socket_hook {

    /**
     * The file descriptor of the connected Unix socket for input, or -1 if not connected.
     */
    int input_socket_fd;

    /**
     * The file descriptor of the connected Unix socket for output, or -1 if not connected.
     */
    int output_socket_fd;

    /**
     * The path to the Unix socket for input.
     */
    char input_socket_path[GUAC_TERMINAL_SOCKET_HOOK_MAX_PATH];

    /**
     * The path to the Unix socket for output.
     */
    char output_socket_path[GUAC_TERMINAL_SOCKET_HOOK_MAX_PATH];

    /**
     * Whether the hook is currently active and connected.
     */
    bool active;

} guac_terminal_socket_hook;

/**
 * Allocates a new socket hook that will write terminal I/O to
 * separate Unix sockets for input and output.
 *
 * @param input_socket_path
 *     The path to the Unix domain socket for input capture, or NULL to disable.
 *
 * @param output_socket_path
 *     The path to the Unix domain socket for output capture, or NULL to disable.
 *
 * @return
 *     A newly-allocated socket hook, or NULL if allocation or connection fails.
 */
guac_terminal_socket_hook* guac_terminal_socket_hook_alloc(
        const char* input_socket_path,
        const char* output_socket_path);

/**
 * Writes input data (user -> terminal) to the socket hook.
 *
 * @param hook
 *     The socket hook to write to.
 *
 * @param data
 *     The input data to write.
 *
 * @param length
 *     The length of the input data.
 *
 * @return
 *     Zero on success, non-zero on failure.
 */
int guac_terminal_socket_hook_write_input(guac_terminal_socket_hook* hook,
        const char* data, int length);

/**
 * Writes output data (terminal -> user) to the socket hook.
 *
 * @param hook
 *     The socket hook to write to.
 *
 * @param data
 *     The output data to write.
 *
 * @param length
 *     The length of the output data.
 *
 * @return
 *     Zero on success, non-zero on failure.
 */
int guac_terminal_socket_hook_write_output(guac_terminal_socket_hook* hook,
        const char* data, int length);

/**
 * Sends a session start message to the socket hook.
 *
 * @param hook
 *     The socket hook to notify.
 *
 * @param session_id
 *     Optional session identifier string, or NULL.
 *
 * @return
 *     Zero on success, non-zero on failure.
 */
int guac_terminal_socket_hook_session_start(guac_terminal_socket_hook* hook,
        const char* session_id);

/**
 * Sends a session end message to the socket hook.
 *
 * @param hook
 *     The socket hook to notify.
 *
 * @return
 *     Zero on success, non-zero on failure.
 */
int guac_terminal_socket_hook_session_end(guac_terminal_socket_hook* hook);

/**
 * Flushes any buffered data to the socket.
 *
 * @param hook
 *     The socket hook to flush.
 *
 * @return
 *     Zero on success, non-zero on failure.
 */
int guac_terminal_socket_hook_flush(guac_terminal_socket_hook* hook);

/**
 * Frees all resources associated with the given socket hook.
 *
 * @param hook
 *     The socket hook to free.
 */
void guac_terminal_socket_hook_free(guac_terminal_socket_hook* hook);

#endif /* GUAC_TERMINAL_SOCKET_HOOK_H */
