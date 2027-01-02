#pragma once
#include <cstdint>
#include <cstring>
#include <cassert>
#include <algorithm>

#define CONFIG_TINYUSB_ENABLED 1
#define ARDUINO_USB_MODE 0
#define ARDUINO_USB_CDC_ON_BOOT 1
#define TUSB_VERSION_MAJOR 0
#define TUSB_VERSION_MINOR 16
#define CFG_TUD_AUDIO 0
#define CFG_TUSB_DEBUG 0
#define CFG_TUD_LOG_LEVEL 2
#define portMUX_TYPE int
#define portMUX_INITIALIZER_UNLOCKED 0
#define portENTER_CRITICAL(m) assert(!(*(m))++)
#define portEXIT_CRITICAL(m) assert(!--(*(m)))
#define ESP_OK 0
#define USB_INTERFACE_CUSTOM 6
#define TUD_CDC_DESC_LEN 66
#define TUD_CONFIG_DESC_LEN 9
#define TUD_CDC_DESCRIPTOR(i,s,a,b,c,d,e) \
8,11,i,2,2,2,0,0,9,4,i,0,1,2,2,0,s, 5,36,0,32,1, 5,36,1,0,i+1, 4,36,2,2, 5,36,6,i,i+1,\
7,5,a,3,b,0,16, 9,4,i+1,0,2,10,0,0,0,7,5,c,2,e,0,0,7,5,d,2,e,0,0
struct tusb_desc_interface_t {uint8_t bLength, bDescriptorType,bInterfaceNumber,bAlternateSetting,bNumEndpoints,bInterfaceClass,bInterfaceSubClass,bInterfaceProtocol,iInterface;};
struct tusb_desc_endpoint_t {uint8_t length,type,address,attributes,maxLo,maxHi,interval;};
struct tusb_control_request_t {uint8_t bmRequestType,bRequest;uint16_t wValue,wIndex,wLength;};
enum xfer_result_t {XFER_RESULT_SUCCESS,XFER_RESULT_FAILED};
enum {CONTROL_STAGE_SETUP=1, CONTROL_STAGE_DATA, CONTROL_STAGE_ACK};
enum {TUSB_REQ_GET_INTERFACE=10,TUSB_REQ_SET_INTERFACE=11};
struct usbd_class_driver_t {
    void (*init)();
    void (*reset)(uint8_t);
    uint16_t (*open)(uint8_t, const tusb_desc_interface_t *, uint16_t);
    bool (*control_xfer_cb)(uint8_t,uint8_t,const tusb_control_request_t *);
    bool (*xfer_cb)(uint8_t,uint8_t,xfer_result_t,uint32_t);
    void (*sof)(uint8_t,uint32_t);
};
using Callback = uint16_t (*)(uint8_t *,uint8_t *);
extern "C" const usbd_class_driver_t *usbd_app_driver_get_cb(uint8_t *);
inline Callback loadComposite{};
inline uint8_t raw[9+66+99]{};
inline uint8_t nextEp=0;
inline uint8_t eps[]={3,1,2};
inline bool live=false, opened=false, failOpen=false;
inline uint32_t clockMs=0;
inline uint8_t *payload=nullptr,*ctl=nullptr;
inline uint16_t packetLen=0;
inline int tinyusb_enable_interface(int idx,uint16_t len,Callback cb){assert(idx==6&&len==99);loadComposite=cb;return ESP_OK;}
inline uint8_t tinyusb_get_free_in_endpoint(){assert(nextEp<3);return eps[nextEp++];}
inline uint8_t tinyusb_add_string_descriptor(const char *){return 7;}
inline uint8_t const *tud_descriptor_configuration_cb(uint8_t){return raw;}
inline bool tud_ready(){return live;}
inline int64_t esp_timer_get_time(){return int64_t(clockMs)*1000;}
inline bool usbd_edpt_open(uint8_t,const tusb_desc_endpoint_t* d){assert(d->address==0x82&&d->attributes==5&&d->maxLo+256*d->maxHi==386);assert(!opened);return opened=!failOpen;}
inline void usbd_edpt_close(uint8_t,uint8_t addr){assert(opened&&addr==0x82);opened=false;}
inline bool usbd_edpt_xfer(uint8_t,uint8_t addr,uint8_t *p,uint16_t n){assert(opened&&addr==0x82&&n>=382&&n<=386&&!(n&1));payload=p;packetLen=n;return true;}
inline bool tud_control_xfer(uint8_t,const tusb_control_request_t* r,uint8_t *p,uint16_t n){assert(n==r->wLength);ctl=p;return true;}
inline bool tud_control_status(uint8_t,const tusb_control_request_t *){return true;}
