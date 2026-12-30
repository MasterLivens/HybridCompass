/**
 * jig_cmd.h — transport-independent text command interpreter for the jig.
 * Same grammar over HTTP /cmd?c=..., serial console, or future UDP.
 */
#pragma once

#include <stddef.h>

#define JIG_CMD_REPLY_MAX 2048

/** Execute one line; returns bytes written (NUL-terminated) in out. */
int jig_cmd_exec(const char *line, char *out, size_t cap);
