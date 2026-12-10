#ifndef _XGC_CONFIG_H_
#define _XGC_CONFIG_H_

/**
 * @brief Build options for the exchange gas controller (xGC).
 *
 * XGC_LINK_ETHERNET
 *   1: the board. The text port runs over Ethernet (TCP port XGC_TCP_PORT)
 *      and SYSCLK runs at 150 MHz for the 50 MHz RMII clock.
 *   0: a host build (the simulator): no Ethernet driver; the host supplies
 *      the link itself (link.h).
 * Flashing is over USB-C with mikroBootloader.
 */
#ifndef XGC_LINK_ETHERNET
#define XGC_LINK_ETHERNET 1
#endif

// Shown on screen and returned by *IDN?, with the build date.
#define XGC_FW_VERSION    "0.3.0"

// 0: the AD-SWIO Click in mikroBUS 3 and the DIGI I/O Click in mikroBUS 4.
// 1: the AD-SWIO in mikroBUS 4 and the DIGI I/O in mikroBUS 3
// (clicks/spi1.c).
#ifndef XGC_CLICKS_SWAPPED
#define XGC_CLICKS_SWAPPED 1
#endif

// The text port (lib/net/textport.h).
#define XGC_TCP_PORT      5025
#define XGC_HOSTNAME      "xgc"

// The controller's address when none is saved under Menu > System (static
// only, no DHCP).
#define XGC_IP            "192.168.1.101"
#define XGC_MASK          "255.255.255.0"

#endif // _XGC_CONFIG_H_
