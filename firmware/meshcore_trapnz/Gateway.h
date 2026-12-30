// SPDX-License-Identifier: GPL-3.0-only
#pragma once
#include <stdint.h>
void trapGatewayBegin();
void trapGatewayReceive(const uint8_t *peer, const char *text);
void trapGatewayStatus();
