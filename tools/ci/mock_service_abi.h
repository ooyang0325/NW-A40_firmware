#ifndef MOCK_SERVICE_ABI_H
#define MOCK_SERVICE_ABI_H

#include <stdint.h>

#define SET_RULES "_ZN3pst8services8funcarch7connmgr14ConnMgrService20SetDeviceHandleRulesERNS1_17DeviceHandleRulesE"
#define SET_PARAMS "_ZN3pst8services5sound16SoundServiceImpl9SetParamsERKNSt3__112basic_stringIcNS3_11char_traitsIcEENS3_9allocatorIcEEEE"
#define UPDATE_EQ10 "_ZN3pst8services5sound6mobile8Eq10band14UpdateProcCondEbb"

enum { RULE_COUNT = 12, A2DP_SINK = 5, UAC_HOST = 7 };
enum { EQ10_ENABLE_OFFSET = 0x129, EQ10_GAIN_OFFSET = 0x158, EQ10_BANDS = 10 };

#endif
