#ifndef _EVENTS_H_
#define _EVENTS_H_

#include <stdbool.h>
#include <stdint.h>

/**
 * @brief The event log: the last 100 events in RAM, each with a tag, a
 * text and its age. The product logs what an operator would want to trace:
 * mode changes, faults, warnings, STOP, settings saved, set commands from
 * the network. Nothing is sent unasked; EVENT? reads it. Empty after a
 * restart.
 */
// Adds an event: a tag up to 5 characters ("CFG", "NET", "F-1") and a
// printf-style text up to 89.
void events_add(const char *tag, const char *fmt, ...);
// i = 0 is the newest, below events_count() (up to 100).
int events_count(void);
uint32_t events_total(void);   // since power-up
bool events_get(int i, uint64_t *age_ms, const char **tag, const char **text);

/*
 * EVENT? <n> (textport.c): "EVENT <count>" at once, then the newest count
 * events, newest first, as "<age s>,<tag>,<text>", a few lines a main loop
 * pass as the link has room (events_task), so a slow reader does not hold
 * up the main loop. A reader that stops for 2 s loses the rest; a line
 * written over meanwhile is "0.0,LOST,written over".
 */
void events_send(int n);
bool events_sending(void);
void events_stop(void);   // a new client: it does not get the last one's lines
void events_task(void);   // every main loop pass (textport_task calls it)

#endif // _EVENTS_H_
