/**
 * hc_cmd.h — transport-independent text command interface (SPEC §7 M5).
 *
 * One ASCII line in, one text block out.  The same interpreter backs the UDP
 * command server, the Web UI form and (optionally) the NMEA0183 UART RX, so the
 * command grammar is documented in exactly one place: PROTOCOL.md.
 *
 * Replies are plain text lines terminated with "\r\n":
 *   OK <what changed>          /  ERR <reason>  /  data lines for queries.
 */
#pragma once

#include <stdbool.h>
#include <stddef.h>

/* Keep one reply inside a single UDP datagram with room to spare. */
#define HC_CMD_REPLY_MAX 1200

/** Execute one command line. Returns the number of bytes written to out
 *  (always >= 1 unless cap == 0). Never fails: a bad command answers ERR. */
int hc_cmd_exec(const char *line, char *out, size_t cap);

/** True if the line starts with a known verb, so a transport can decide whether
 *  to feed it here or hand it to the NMEA parser instead. */
bool hc_cmd_looks_like_command(const char *line);

/** Short one-line identity used by 'ID' and the Web header. */
const char *hc_cmd_version_string(void);
