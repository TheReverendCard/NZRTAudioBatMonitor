#pragma once
#include <stdint.h>
namespace BatRoute {
// First attempt direct. Only an authenticated, matching durable receipt ends
// retransmission; a routed retry is still an encrypted peer datagram.
constexpr bool fallback(uint32_t attempts){return attempts>0;}
constexpr bool addressed(bool directFinal,bool flood){return directFinal||flood;}
constexpr bool durableReceipt(bool directFinal,bool bat){return directFinal||bat;}
}
