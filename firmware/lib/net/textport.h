#ifndef _TEXTPORT_H_
#define _TEXTPORT_H_

#include <stdbool.h>
#include <stdint.h>

/**
 * @brief The text port: command lines in from the link (link.h), one reply
 * line out. This file holds the rules every controller shares; the product
 * supplies its own commands through the three functions at the end.
 *
 * Reply rules: no echo; nothing sent unasked; a query replies one line
 * starting with its own words ("MODE IDLE"); a set command replies nothing
 * unless refused; a refusal is "ERR <code> <text>". Commands can share a
 * line with ';': they run in order, the query replies come back on one line
 * joined by ';', and the first refusal ends the line. EVENT? is the only
 * multi-line reply ("EVENT <count>", then that many lines) and must be on a
 * line of its own. Queries always work; set commands need
 * textport_writes() (ERR 211).
 *
 * Commands answered here, the same on every controller:
 *   *IDN?         "<LIB_IDN>,<chip id>,<LIB_FW_VERSION>" (lib_config.h)
 *   TIME?         "TIME <YYYY-MM-DD HH:MM:SS>" or "TIME NONE"
 *   TIME SET <YYYY-MM-DD> <HH:MM:SS>
 *   EVENT? [n]    the newest n events, 1 to 100, 1 if not given (events.h)
 *
 * Error codes used here (a product adds its own from 200):
 *   100 unknown command           103 line too long
 *   101 expected: <the form>      104 EVENT? on its own line
 *   102 outside <low> to <high>   211 read only over the network
 *                                 212 the clock is not running
 */

// Every main loop pass, after link_task: a new client does not get the last
// one's EVENT? lines, the EVENT? lines go out as the link has room, and the
// next command line is run. While EVENT? lines are going out the next line
// waits, for 0.5 s at most, so its reply does not land among them.
void textport_task(void);

// One command line (no CR or LF), as textport_task runs it. LINK_LINE_LONG
// is a line that was cut at the buffer (ERR 103).
void textport_line(const char *line);

/*
 * For the product's commands.
 */
// A query's reply: one part of the reply line.
void textport_reply(const char *fmt, ...);
// A refusal: "ERR <err> <text>", first letter made a capital, and the rest
// of the line is not run.
void textport_refuse(int err, const char *fmt, ...);
// What follows the command words (a space and the value, or ""), or NULL if
// c does not start with them as whole words.
const char *textport_after(const char *c, const char *words);
// "<number>" and nothing after it, dec decimals kept (more are cut).
bool textport_number(const char *s, int dec, int64_t *v);

/*
 * The product supplies these three.
 */
// One query (c has no spaces at either end): replies with textport_reply
// and returns true, or false if it is not one of the product's.
bool textport_query(const char *c);
// One set command, called only while textport_writes(): acts or refuses,
// and returns true; false if it is not one of the product's (ERR 100).
bool textport_set(const char *c);
// Set commands are allowed now (Network control On).
bool textport_writes(void);

#endif // _TEXTPORT_H_
