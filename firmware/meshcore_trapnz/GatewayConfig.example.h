// Copy outside Git as GatewayConfig.local.h and use prepare.py --config ...
#pragma once
#define TN_LIVE 0
#define TN_ALLOW_BAIT_PERCENT 0
#define TN_PEER_HEX "" // 64 hex characters: full public key of one paired MeshCore sensor
#define TN_SENSOR_ID "" // provisioned Trap.NZ sensor ID
#define TN_WIFI_SSID ""
#define TN_WIFI_PASS ""
#define TN_ACCESS_TOKEN "" // short-lived provider-issued access token, never commit
#define TN_ROOT_CA "" // trusted CA PEM for api2.trap.nz, never skip validation
