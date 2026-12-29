#pragma once
#if !ARDUINO_USB_MODE && !ARDUINO_USB_CDC_ON_BOOT && !defined(V3_MOCK)
#define BAT_USB_SD_EXPORT 1
#else
#define BAT_USB_SD_EXPORT 0
#endif
#define BAT_USB_RATE 192000
