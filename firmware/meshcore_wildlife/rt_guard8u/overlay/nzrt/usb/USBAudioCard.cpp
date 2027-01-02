// SPDX-License-Identifier: MIT
// V2 microphone-only USB Audio Class 1 device, Arduino ESP32 2.0.17.
// TinyUSB 0.16.0 supplies enumeration, control transport and endpoint I/O.
// Register before Arduino starts USB. The host selects alt 1 to start capture.
#include "USBAudioCard.h"
#include "USBAudioCardDescriptors.h"
#include <atomic>
#include <string.h>
#include "esp32-hal-tinyusb.h"
#include "device/usbd_pvt.h"
#include "esp_timer.h"

#if ARDUINO_USB_MODE != 0 || ARDUINO_USB_CDC_ON_BOOT != 1 || !CONFIG_TINYUSB_ENABLED
#error "V2 microphone requires USB-OTG TinyUSB, CDC on boot"
#endif
#if TUSB_VERSION_MAJOR != 0 || TUSB_VERSION_MINOR != 16 || CFG_TUD_AUDIO
#error "Use GUARD7T's Arduino ESP32 2.0.17 USB framework"
#endif
#ifdef ESP_PLATFORM
static_assert(sizeof(usbd_class_driver_t)==24, "Unexpected TinyUSB driver ABI");
#endif
extern "C" bool v2_usb_has_dwc2(void);

namespace V2UsbMic {
namespace {
using namespace descriptor;
static_assert(rate == frequency, "USB rate does not match descriptor");

constexpr unsigned capacity = 4096;
constexpr unsigned prefill = 1920;
constexpr uint32_t staleMs = 250;
static_assert((capacity & (capacity - 1)) == 0, "Use a power-of-two PCM ring");

alignas(4) int16_t ring[capacity];
alignas(4) int16_t packet[nominal+2];
portMUX_TYPE mux = portMUX_INITIALIZER_UNLOCKED;
unsigned put = 0, take = 0;
bool primed = false;
std::atomic<bool> playing{false};
std::atomic<uint32_t> lastProgress{0}, bytesSent{0}, lost{0}, shortPackets{0}, faults{0};
bool registered = false;
bool initialized = false;
uint8_t ac = 0xff, ep = 0;
uint8_t alt = 0;
const tusb_desc_endpoint_t *endpoint = nullptr;

inline uint32_t nowMs() { return uint32_t(esp_timer_get_time() / 1000); }

void flush() {
    portENTER_CRITICAL(&mux);
    primed = false;
    take = put = 0;
    portEXIT_CRITICAL(&mux);
}

// V2's CDC-only core reserves IN5 for its unused serial notification.
// ESP32-S3 has TX FIFO registers for IN1..4. The stock descriptor is built
// immediately before ours. Verify its layout and move only its notification
// to a real allocated IN endpoint before the HAL publishes the composite.
uint16_t makeDescriptors(uint8_t *dst, uint8_t *itf) {
    const uint8_t *config = tud_descriptor_configuration_cb(0);
    if (!config || *itf != 2 || config + TUD_CONFIG_DESC_LEN + TUD_CDC_DESC_LEN != dst) return 0;
    uint8_t *cdc = dst - TUD_CDC_DESC_LEN;
    const uint8_t original[] = { TUD_CDC_DESCRIPTOR(0, cdc[16], 0x85, 64, 0x03, 0x84, 64) };
    static_assert(sizeof original == TUD_CDC_DESC_LEN, "CDC configuration length mismatch");
    if (memcmp(cdc, original, sizeof original)) return 0;
    // The HAL offers IN3 first because CDC owns OUT3. Reserve the number
    // and leave it unused to keep each endpoint number unique.
    if (tinyusb_get_free_in_endpoint() != 3) return 0;
    const uint8_t notification = tinyusb_get_free_in_endpoint();
    const uint8_t audio = tinyusb_get_free_in_endpoint();
    if (notification != 1 || audio != 2) return 0;
    constexpr unsigned notify = 8+9+5+5+4+5;
    cdc[notify+2] = uint8_t(0x80 | notification);
    ep = uint8_t(0x80 | audio);
    ac = *itf;
    make(dst, ac, tinyusb_add_string_descriptor("V2 Bat Mic 192 kHz"), ep);
    *itf += 2;
    return bytes;
}

struct Register {
    Register() {
        registered = tinyusb_enable_interface(USB_INTERFACE_CUSTOM, bytes, makeDescriptors) == ESP_OK;
    }
} registration;

// Never wait for PCM in a USB callback. Clock drift is absorbed with
// occasional +/-1 sample ISO packets within the UAC1 endpoint budget.
bool queuePacket(uint8_t rhport) {
    unsigned count = nominal;
    bool empty = false;
    portENTER_CRITICAL(&mux);
    unsigned queued = put - take;
    if (!primed && queued >= prefill) primed = true;
    if (primed && queued >= nominal) {
        if (queued > prefill + 768) ++count;
        else if (queued < prefill - 768) --count;
        const unsigned pos = take & (capacity - 1);
        const unsigned first = (count < capacity-pos) ? count : capacity-pos;
        memcpy(packet, ring+pos, first*sizeof(int16_t));
        if (first < count) memcpy(packet+first, ring, (count-first)*sizeof(int16_t));
        take += count;
    } else {
        if (primed) {
            primed = false;
            empty = true;
        }
        memset(packet, 0, nominal*sizeof(int16_t));
    }
    portEXIT_CRITICAL(&mux);
    if (empty) ++shortPackets;
    if (usbd_edpt_xfer(rhport, ep, reinterpret_cast<uint8_t*>(packet), uint16_t(count*2))) return true;
    ++faults;
    playing.store(false);
    return false;
}

void reset(uint8_t) {
    playing.store(false);
    alt = 0;
    endpoint = nullptr;
    flush();
}
void init() { reset(0); initialized = true; }

uint16_t openAudio(uint8_t, const tusb_desc_interface_t *i, uint16_t remaining) {
    if (remaining < bytes-iadBytes || i->bInterfaceNumber != ac || i->bInterfaceClass != 1 ||
        i->bInterfaceSubClass != 1 || i->bInterfaceProtocol != 0) return 0;
    const uint8_t *p = reinterpret_cast<const uint8_t*>(i) + epOffset-iadBytes;
    if (p[0]!=9 || p[1]!=5 || p[2]!=ep || p[3]!=5) return 0;
    endpoint = reinterpret_cast<const tusb_desc_endpoint_t*>(p);
    return bytes-iadBytes;
}

bool selectAlt(uint8_t rhport, uint8_t setting) {
    if (!endpoint || setting > 1) return false;
    // The mic is always the last endpoint opened. Closing it releases its
    // FIFO in the order expected by the TinyUSB 0.16 DWC2 allocator.
    if (alt) {
        playing.store(false);
        alt = 0;
        usbd_edpt_close(rhport, ep);
    }
    flush();
    if (!setting) return true;
    if (!usbd_edpt_open(rhport, endpoint)) { ++faults; return false; }
    lastProgress.store(nowMs());
    if (!queuePacket(rhport)) { usbd_edpt_close(rhport, ep); return false; }
    alt = 1;
    playing.store(true);
    return true;
}

bool control(uint8_t rhport, uint8_t stage, const tusb_control_request_t *r) {
    // UAC1 endpoint sampling frequency uses a 24-bit little-endian value.
    static uint8_t value[3];
    if (r->bmRequestType == 0x22 || r->bmRequestType == 0xa2) {
        if (r->wIndex != ep || r->wValue != 0x0100 || r->wLength != 3) return false;
        if (stage == CONTROL_STAGE_ACK) return true;
        if (r->bmRequestType == 0x22 && r->bRequest == 0x01) {
            if (stage == CONTROL_STAGE_DATA)
                return (uint32_t(value[0]) | uint32_t(value[1])<<8 | uint32_t(value[2])<<16) == rate;
            memset(value, 0, sizeof value);
            return tud_control_xfer(rhport, r, value, 3);
        }
        if (r->bmRequestType != 0xa2 || r->bRequest < 0x81 || r->bRequest > 0x84) return false;
        if (stage != CONTROL_STAGE_SETUP) return true;
        const uint32_t hz = r->bRequest == 0x84 ? 0 : rate;
        value[0]=uint8_t(hz); value[1]=uint8_t(hz>>8); value[2]=uint8_t(hz>>16);
        return tud_control_xfer(rhport, r, value, 3);
    }
    if (stage != CONTROL_STAGE_SETUP) return true;
    if (r->wIndex != ac && r->wIndex != ac+1) return false;
    if (r->bmRequestType == 0x81 && r->bRequest == TUSB_REQ_GET_INTERFACE && r->wLength == 1) {
        value[0] = r->wIndex == ac ? 0 : alt;
        return tud_control_xfer(rhport, r, value, 1);
    }
    if (r->bmRequestType == 1 && r->bRequest == TUSB_REQ_SET_INTERFACE && !r->wLength) {
        if (r->wIndex == ac) {
            if (r->wValue) return false;
        } else if (r->wValue > 1 || !selectAlt(rhport, uint8_t(r->wValue))) return false;
        return tud_control_status(rhport, r);
    }
    return false;
}

bool complete(uint8_t rhport, uint8_t addr, xfer_result_t result, uint32_t n) {
    if (addr != ep) return false;
    if (!alt) return true;
    if (result == XFER_RESULT_SUCCESS) bytesSent += n;
    else ++faults;
    const uint32_t now = nowMs();
    if (uint32_t(now - lastProgress.load()) > 5) flush(); // suspension or extended USB stall
    lastProgress.store(now);
    const bool queued = queuePacket(rhport);
    playing.store(queued);
    return queued;
}

const usbd_class_driver_t driver = {
#if CFG_TUSB_DEBUG >= CFG_TUD_LOG_LEVEL
    "V2Mic",
#endif
    init, reset, openAudio, control, complete, nullptr
};

} // anonymous

bool begin() { return v2_usb_has_dwc2() && registered && initialized && ep && ac==2; }
bool active() {
    return playing.load() && tud_ready() && uint32_t(nowMs() - lastProgress.load()) < staleMs;
}
bool muted() { return false; }

size_t feed(const int16_t *pcm, size_t count) {
    if (!pcm || !count || !active()) return 0;
    portENTER_CRITICAL(&mux);
    const unsigned free = capacity - (put - take);
    const unsigned n = playing.load() ? (count < free ? unsigned(count) : free) : 0;
    const unsigned pos = put & (capacity - 1);
    const unsigned first = (n < capacity-pos) ? n : capacity-pos;
    memcpy(ring+pos, pcm, first*sizeof(int16_t));
    if (first < n) memcpy(ring, pcm+first, (n-first)*sizeof(int16_t));
    put += n;
    portEXIT_CRITICAL(&mux);
    if (n < count) lost += uint32_t(count-n);
    return n;
}
uint32_t sent() { return bytesSent.load(); }
uint32_t dropped() { return lost.load(); }
uint32_t underruns() { return shortPackets.load(); }
uint32_t errors() { return faults.load(); }
}

extern "C" const usbd_class_driver_t *usbd_app_driver_get_cb(uint8_t *count) {
    *count = 1;
    return &V2UsbMic::driver;
}
