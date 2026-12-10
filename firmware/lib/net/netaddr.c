#include "lvgl.h"   // lv_snprintf, lv_strlcpy
#include "lib_config.h"
#include "netaddr.h"

bool netaddr_parse(const char *s, uint32_t *v)
{
    uint32_t a = 0;
    for (int i = 0; i < 4; i++) {
        if (*s < '0' || *s > '9')
            return false;
        uint32_t o = 0;
        for (int d = 0; *s >= '0' && *s <= '9'; d++, s++) {
            if (d == 3)
                return false;
            o = o * 10 + (uint32_t)(*s - '0');
        }
        if (o > 255 || (i < 3 && *s++ != '.'))
            return false;
        a = a << 8 | o;
    }
    *v = a;
    return *s == '\0';
}

const char *netaddr_why(uint32_t ip, uint32_t mask)
{
    if (ip == 0 && mask == 0)
        return NULL;   // the build default
    uint32_t inv = ~mask;
    if ((inv & (inv + 1)) != 0 || mask < 0xFF000000UL || mask > 0xFFFFFFFCUL)
        return "mask must be 255.0.0.0 to 255.255.255.252, ones then zeros";
    uint32_t top = ip >> 24;
    if (top == 0 || top == 127 || top >= 224)
        return "not a device address";
    if ((ip & inv) == 0 || (ip & inv) == inv)
        return "that is the network or broadcast address of the mask";
    return NULL;
}

const char *netaddr_fmt(char *buf, size_t n, uint32_t a)
{
    lv_snprintf(buf, n, "%lu.%lu.%lu.%lu", (unsigned long)(a >> 24), (unsigned long)(a >> 16 & 255),
                (unsigned long)(a >> 8 & 255), (unsigned long)(a & 255));
    return buf;
}

const char *netaddr_text(char *buf, size_t n, uint32_t ip, uint32_t mask)
{
    char a[16], m[16];
    if (ip == 0 && mask == 0) {
        lv_snprintf(buf, n, "%s %s (build default)", LIB_IP, LIB_MASK);
        return buf;
    }
    lv_snprintf(buf, n, "%s %s", netaddr_fmt(a, sizeof a, ip), netaddr_fmt(m, sizeof m, mask));
    return buf;
}

void netaddr_boot(char ip_text[16], char mask_text[16], uint32_t ip, uint32_t mask)
{
    if (ip == 0 && mask == 0) {
        lv_strlcpy(ip_text, LIB_IP, 16);
        lv_strlcpy(mask_text, LIB_MASK, 16);
    } else {
        netaddr_fmt(ip_text, 16, ip);
        netaddr_fmt(mask_text, 16, mask);
    }
}
