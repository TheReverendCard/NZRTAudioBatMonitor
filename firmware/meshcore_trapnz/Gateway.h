// SPDX-License-Identifier: GPL-3.0-only
#pragma once
#include <stdint.h>
void trapGatewayBegin();
void trapGatewayReceive(const uint8_t *peer, const char *text);
void trapGatewayStatus();

// D5-01 upgrade only. No radio command can call siteCommand.
#include <stddef.h>
void siteCommand(char* command, char* reply, size_t size);
const char* siteOtaPassword();
const char* siteUploadPassword();
bool siteOtaChunk();
bool siteStartOta();
bool siteBusy();
void sitePoll();
// Only called from the authenticated, non-shared MeshCore admin path.
void siteAdmin(const uint8_t *admin, char *command, char *reply, size_t n);
