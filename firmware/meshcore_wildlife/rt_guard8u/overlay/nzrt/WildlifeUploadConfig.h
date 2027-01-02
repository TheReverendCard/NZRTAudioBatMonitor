#pragma once
#include "V2Local.h"
// The receiver stays disabled if the operator supplies no URL or token.
static_assert((sizeof(V2_RECEIVER_URL)>1)==(sizeof(V2_RECEIVER_TOKEN)>1),
              "Set both receiver fields or leave them both empty.");
static const char* NZRT_UPLOAD_URL = V2_RECEIVER_URL;
static const char* NZRT_UPLOAD_TOKEN = V2_RECEIVER_TOKEN;
