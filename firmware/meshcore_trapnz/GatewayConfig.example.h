// Copy outside Git as GatewayConfig.local.h and use prepare.py --config ...
#pragma once
#define TN_LIVE 0
#define TN_ALLOW_BAIT_PERCENT 0
// One row per device, up to four. Add rows at the end only.
// #define TN_BINDINGS { {"<64 hex digits>", "bench.a"}, {"<64 hex digits>", "bench.b"} }
#define TN_BINDINGS { {"", ""} } // Inactive until configured
#define TN_WIFI_SSID ""
#define TN_WIFI_PASS ""
#define TN_ACCESS_TOKEN "" // short-lived provider-issued access token, never commit
#define TN_ROOT_CA "" // trusted CA PEM for api2.trap.nz, never skip validation
