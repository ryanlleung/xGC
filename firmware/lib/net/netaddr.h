#ifndef _NETADDR_H_
#define _NETADDR_H_

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/**
 * @brief IPv4 address and mask as the screens and the settings record hold
 * them: a.b.c.d as a << 24 | b << 16 | c << 8 | d. Address 0 with mask 0
 * means the build's LIB_IP and LIB_MASK (lib_config.h). Plain C, no stack
 * calls.
 */

// "a.b.c.d" into v; false if it is not four numbers 0 to 255.
bool netaddr_parse(const char *s, uint32_t *v);
// NULL if the controller can use the pair, else why not. 0 0 is usable.
const char *netaddr_why(uint32_t ip, uint32_t mask);
// "a.b.c.d" into buf (16 bytes hold any address). Returns buf.
const char *netaddr_fmt(char *buf, size_t n, uint32_t a);
// "a.b.c.d m.m.m.m", with " (build default)" after LIB_IP and LIB_MASK for 0 0.
const char *netaddr_text(char *buf, size_t n, uint32_t ip, uint32_t mask);
// The pair as two texts for the stack; LIB_IP and LIB_MASK for 0 0.
void netaddr_boot(char ip_text[16], char mask_text[16], uint32_t ip, uint32_t mask);

#endif // _NETADDR_H_
