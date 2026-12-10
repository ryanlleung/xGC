#ifndef _LIB_CONFIG_H_
#define _LIB_CONFIG_H_

#include "xgc_config.h"

/**
 * @brief What the shared libraries in lib/ take from this controller
 * (lib/README.md). The values are set in xgc_config.h.
 */

// net: the text port and its address. No Modbus server.
#define LIB_LINK_ETHERNET  XGC_LINK_ETHERNET
#define LIB_TCP_PORT       XGC_TCP_PORT
#define LIB_HOSTNAME       XGC_HOSTNAME
#define LIB_IP             XGC_IP
#define LIB_MASK           XGC_MASK
#define LIB_MODBUS         0

// net: *IDN? answers "<LIB_IDN>,<chip id>,<LIB_FW_VERSION>".
#define LIB_IDN            "MercShore,xGC"
#define LIB_FW_VERSION     XGC_FW_VERSION

// hours: the run time, two 4 KB sectors of the serial flash at 0x7E8000
// and 0x7E9000. The pump valve's last open and shut times are at 0x7E6000
// and 0x7E7000 (valvelog.c), the settings record at 0x7EA000 and 0x7EB000
// (cfg.c), and nothing else is kept there. Nothing is kept from 0x7EC000
// up.
#define LIB_HOURS_ADDR     0x7E8000UL

// trend: the sample space gauge, PT-1, the helium valve and the pump valve (trendlog.h), as
// 16-bit values.
#define TREND_CH           4
#define TREND_16           1

#endif // _LIB_CONFIG_H_
