/* V1 1.0.19 field candidate. See README.md for operation and hardware gates.
   PDM references https://github.com/meerstern/SPH0641LU and https://github.com/AkiyukiOkayasu/pico-PDM
   SD https://github.com/adafruit/Adafruit-microSD-Card-BFF-PCB
   Solar https://gml.noaa.gov/grad/solcalc/solareqns.PDF
*/
#include <Arduino.h>
#include "V1USB.h"
#include "RecorderProfile.h"
#if !ARDUINO_USB_MODE && !ARDUINO_USB_CDC_ON_BOOT
static_assert(V1USB::micSupported() && V1USB::exportSupported(),"TinyUSB audio and MSC required in the field build");
#endif

// ======================== USER SETTINGS ========================
const char *WIFI_SSID = "YOUR_WIFI_NAME";
const char *WIFI_PASSWORD = "YOUR_WIFI_PASSWORD";
constexpr double SITE_LATITUDE = -35.73; // example only, restore your station setting before deployment
constexpr double SITE_LONGITUDE = 174.32; // example only, restore your station setting before deployment
constexpr int START_BEFORE_SUNSET_MIN = 20;
constexpr uint32_t PERIODIC_SECONDS = 1800;
constexpr uint32_t PERIODIC_CLIP_SECONDS = 10;
constexpr uint32_t MAX_CLIP_SECONDS = 10;
constexpr uint32_t POST_EVENT_SECONDS = 3;
constexpr float TRIGGER_RMS_MULTIPLIER = 2.0f;
constexpr float MIN_TRIGGER_RMS = 4.0f;
// Normal field mode: sleep in daytime; attach Serial Monitor to hold awake.
constexpr bool ENABLE_DAYTIME_SLEEP = true;
constexpr uint32_t PRE_NIGHT_WAKE_SECONDS = 300;
constexpr uint32_t MAX_NOON_SYNC_ATTEMPTS = 3;
#ifndef SLEEP_SELF_TEST
#define SLEEP_SELF_TEST 0 // 1 = explicit 3-cycle bench test, NOT a field recording mode
#endif
constexpr bool ENABLE_DAYTIME_CPU_REDUCTION = true; // fallback when sleep is disabled
constexpr uint32_t DAYTIME_CPU_MHZ = 80;
// Optional WiFi backup receiver. Empty URL disables backup. See receiver README.
const char *BACKUP_BASE_URL = "YOUR_BACKUP_BASE_URL";
const char *BACKUP_TOKEN = "YOUR_BACKUP_TOKEN";
// Set false after a replacement card passes its storage test.
constexpr bool FORCE_WIFI_ONLY = !Recorder::device.sd;
constexpr bool WIFI_BACKUP_HEALTHY_SD = false; // legacy blocking upload path, keep off
constexpr bool REMOTE_DELIVERY_CONTROL = true; // optional timing GET at the existing receiver
constexpr bool PRIORITISE_PULSEMIX = false; // shadow scoring first. True defers low scores until dawn
constexpr bool ENABLE_DAY_BULK = true; // authenticated morning WAV delivery; SD retained
constexpr bool ENABLE_WIFI_ACTIVITY_NOTICES = false; // optional live event metadata; adds connection gap
// DeliveryPlan.h owns the daylight retry schedule.
constexpr uint32_t DAY_DELIVERY_IDLE_SECONDS = 1800;
constexpr uint32_t DELIVERY_DRAIN_SECONDS = 45; // margin for an in-flight request
constexpr bool ENABLE_WIFI_FALLBACK = true;
constexpr uint32_t SD_SPI_HZ = 20000000; // verified bench candidate; 16000000 conservative alternative
constexpr uint32_t MANUAL_BOOT_DAYTIME_GRACE_SECONDS = 30;
const char *NZ_TIMEZONE = "NZST-12NZDT,M9.5.0/2,M4.1.0/3";
// ===============================================================
#include <Arduino.h>
#include <SPI.h>
#include <SD.h>
#include "esp_heap_caps.h"
#include "esp_timer.h"
#include "driver/i2s_common.h"
#include "driver/i2s_pdm.h"
#include "driver/i2s_std.h"

#ifndef D2
#define D2 3
#endif

#ifndef D3
#define D3 4
#endif

#ifndef D4
#define D4 5
#endif

static constexpr gpio_num_t MIC_CLK_PIN  = (gpio_num_t)Recorder::device.clk;
static constexpr gpio_num_t MIC_DATA_PIN = (gpio_num_t)Recorder::device.data;
static constexpr gpio_num_t DUMMY_WS_PIN = (gpio_num_t)Recorder::device.ws;

// Hardware-PDM PCM rates
static constexpr uint32_t AUDIBLE_PCM_RATE = 32000;
static constexpr uint32_t HW_ULTRA_PCM_RATE = 64000;

// STD-I2S raw sampler:
// 96 kHz frames * 2 slots * 16 bits = 3.072 MHz BCLK
static constexpr uint32_t RAW_I2S_FRAME_RATE = 96000;

enum StreamMode : uint8_t {
  MODE_NONE       = 0,
  MODE_AUDIBLE    = 1,
  MODE_HW_ULTRA   = 2,
  MODE_RAW_STD    = 3
};

static StreamMode current_mode = MODE_NONE;
static i2s_chan_handle_t rx_chan = nullptr;

#pragma pack(push, 1)
struct PacketHeader {
  uint32_t magic;
  uint8_t mode;
  uint8_t reserved;
  uint16_t payload_len;
  uint32_t sequence;
};
#pragma pack(pop)

static constexpr uint32_t PACKET_MAGIC = 0x4D4B5044;
static uint32_t sequence_number = 0;

// 2048 keeps USB overhead modest while remaining well below uint16 payload size.
static uint8_t io_buffer[2048];

static void destroyI2S() {
  if (rx_chan != nullptr) {
    esp_err_t err = i2s_channel_disable(rx_chan);
    (void)err;
    i2s_del_channel(rx_chan);
    rx_chan = nullptr;
  }

  current_mode = MODE_NONE;
  sequence_number = 0;
}

static volatile bool trackOverflows = false;
static volatile uint32_t overflowCount = 0;
static bool IRAM_ATTR overflowCallback(i2s_chan_handle_t,
                                       i2s_event_data_t *, void *) {
  if (trackOverflows) overflowCount=overflowCount+1;
  return false;
}

static bool makeRxChannel() {
  i2s_chan_config_t chan_cfg =
    I2S_CHANNEL_DEFAULT_CONFIG(
      I2S_NUM_0,
      I2S_ROLE_MASTER
    );

  // Give the faster raw sampler comfortable DMA buffering.
  chan_cfg.dma_desc_num = 8;
  chan_cfg.dma_frame_num = 512;

  esp_err_t err =
    i2s_new_channel(
      &chan_cfg,
      nullptr,
      &rx_chan
    );

  if (err == ESP_OK) {
    i2s_event_callbacks_t callbacks = {};
    callbacks.on_recv_q_ovf = overflowCallback;
    err = i2s_channel_register_event_callback(rx_chan, &callbacks, nullptr);
  }
  return err == ESP_OK;
}

static bool initPdmPcm(uint32_t pcm_rate) {
  destroyI2S();

  if (!makeRxChannel()) {
    return false;
  }

  i2s_pdm_rx_config_t cfg = {
    .clk_cfg =
      I2S_PDM_RX_CLK_DEFAULT_CONFIG(
        pcm_rate
      ),

    .slot_cfg =
      I2S_PDM_RX_SLOT_PCM_FMT_DEFAULT_CONFIG(
        I2S_DATA_BIT_WIDTH_16BIT,
        I2S_SLOT_MODE_MONO
      ),

    .gpio_cfg = {
      .clk = MIC_CLK_PIN,
      .din = MIC_DATA_PIN,
      .invert_flags = {
        .clk_inv = false,
      },
    },
  };

  // Your breakout's SELECT is strapped LOW -> LEFT.
  cfg.slot_cfg.slot_mask = I2S_PDM_SLOT_LEFT;

  // DSR_8S: external PDM CLK = PCM sample rate * 64.
  cfg.clk_cfg.dn_sample_mode = I2S_PDM_DSR_8S;

  esp_err_t err =
    i2s_channel_init_pdm_rx_mode(
      rx_chan,
      &cfg
    );

  if (err != ESP_OK) {
    destroyI2S();
    return false;
  }

  err = i2s_channel_enable(
    rx_chan
  );

  if (err != ESP_OK) {
    destroyI2S();
    return false;
  }

  return true;
}

static bool enterAudible() {
  if (!initPdmPcm(AUDIBLE_PCM_RATE)) {
    return false;
  }

  // 2.048 MHz microphone clock, safely in standard mode.
  delay(100);

  current_mode = MODE_AUDIBLE;
  sequence_number = 0;
  return true;
}

static bool initStdRawAtFrameRate(uint32_t frame_rate) {
  destroyI2S();

  if (!makeRxChannel()) {
    return false;
  }

  i2s_std_config_t cfg = {
    .clk_cfg =
      I2S_STD_CLK_DEFAULT_CONFIG(
        frame_rate
      ),

    .slot_cfg =
      I2S_STD_MSB_SLOT_DEFAULT_CONFIG(
        I2S_DATA_BIT_WIDTH_16BIT,
        I2S_SLOT_MODE_STEREO
      ),

    .gpio_cfg = {
      .mclk = I2S_GPIO_UNUSED,
      .bclk = MIC_CLK_PIN,
      .ws   = DUMMY_WS_PIN,
      .dout = I2S_GPIO_UNUSED,
      .din  = MIC_DATA_PIN,
      .invert_flags = {
        .mclk_inv = false,
        .bclk_inv = false,
        .ws_inv = false,
      },
    },
  };

  esp_err_t err =
    i2s_channel_init_std_mode(
      rx_chan,
      &cfg
    );

  if (err != ESP_OK) {
    destroyI2S();
    return false;
  }

  err = i2s_channel_enable(
    rx_chan
  );

  if (err != ESP_OK) {
    destroyI2S();
    return false;
  }

  return true;
}

static bool enterRawSampler() {
  /*
    First run STD I2S at 64 kHz frame rate:
      64k * 2 slots * 16 bits = 2.048 MHz BCLK
    so the microphone is in its standard-performance clock range.
  */
  if (!initStdRawAtFrameRate(64000)) {
    return false;
  }

  delay(100);

  esp_err_t err = i2s_channel_disable(
    rx_chan
  );

  if (
    err != ESP_OK &&
    err != ESP_ERR_INVALID_STATE
  ) {
    destroyI2S();
    return false;
  }

  /*
    Then change only the STD I2S clock:
      96k * 2 * 16 = 3.072 MHz BCLK
    which is the microphone's documented ultrasonic test clock.
  */
  i2s_std_clk_config_t clk_cfg =
    I2S_STD_CLK_DEFAULT_CONFIG(
      RAW_I2S_FRAME_RATE
    );

  err =
    i2s_channel_reconfig_std_clock(
      rx_chan,
      &clk_cfg
    );

  if (err != ESP_OK) {
    destroyI2S();
    return false;
  }

  err = i2s_channel_enable(
    rx_chan
  );

  if (err != ESP_OK) {
    destroyI2S();
    return false;
  }

  delay(20);

  current_mode = MODE_RAW_STD;
  sequence_number = 0;
  return true;
}



#include <WiFi.h>
#include <time.h>
#include <sys/time.h>
#include <math.h>
#include <stdarg.h>
#include <atomic>
#include "esp_sntp.h"
#include "esp32-hal-cpu.h"
#include "CpuPowerPolicy.h"
#include "SleepPolicy.h"
#include "ClockPolicy.h"
#include "esp_sleep.h"
#include "driver/gpio.h"
#include "esp_system.h"

constexpr int SD_CS=Recorder::device.cs, STATUS_LED=Recorder::device.led;
constexpr uint32_t PCM_SAMPLE_RATE_HZ=96000, PRE=48000; // detector timebase, unchanged
constexpr uint32_t RECORD_RATE_HZ=192000;
constexpr size_t RECORD_RATIO=2;
static_assert(RECORD_RATE_HZ==PCM_SAMPLE_RATE_HZ*RECORD_RATIO,"Timebase mismatch");
constexpr uint32_t CLIP=MAX_CLIP_SECONDS*PCM_SAMPLE_RATE_HZ;
constexpr size_t PCM_BLOCK=512;
constexpr uint32_t DMA_US=42667;
constexpr uint64_t MIN_FREE_BYTES=8ULL*1024*1024;
static_assert(PERIODIC_CLIP_SECONDS<=MAX_CLIP_SECONDS,"Periodic clip exceeds RAM buffer");
static_assert(PERIODIC_SECONDS>MAX_CLIP_SECONDS,"Periodic interval must exceed clip duration");
static_assert(MAX_CLIP_SECONDS>=POST_EVENT_SECONDS+1,"Clip needs room for pretrigger");

int16_t *ring=nullptr,*clip=nullptr;
int16_t pcm[PCM_BLOCK],widePCM[PCM_BLOCK*RECORD_RATIO],lut[6][256];
float wideDcInput=0,wideDcOutput=0,wideDcPole=0;
float fir[127],history[127],dcInput=0,dcOutput=0,dcPole;
uint16_t prevWord=0,olderWord=0;
uint32_t wordCount=0,firPos=0,ringPos=0,ringCount=0,clipCount=0;
uint32_t clipped=0,maxProcessUs=0,overBudget=0;
float hpB0,hpB1,hpB2,hpA1,hpA2,hpZ1=0,hpZ2=0;
float baselinePower=16,thresholdPower=16,sessionPeakPower=0;
uint64_t lastReadBegin=0,lastReadEnd=0;
uint64_t runFirstSampleUs=0,runSamples=0,totalSamples=0;
uint64_t gapStartUs=0,gapEndUs=0,gapTotalUs=0;
uint64_t clipStartUs=0,triggerUs=0;
uint32_t gapNumber=0,clipSequence=0,eventClips=0,periodicClips=0;
uint32_t candidatesInClip=0,clippedAtClipStart=0,captureErrors=0;
float clipPeakPower=0;
int64_t utcMinusBootUs=0;
#include "ResilientStorage.h"
#include "DayDelivery.h"
void logLine(const char *fmt,...);
#include "EventUpload.h"
RTC_DATA_ATTR time_t deliveryNextEpoch=0;
RTC_DATA_ATTR bool morningSyncPending=false;
RTC_DATA_ATTR int32_t deliveryAuditWeek=-1;
RTC_DATA_ATTR uint8_t deliveryNoProgress=0;
static unsigned deliveryLastSent=0;
// Ordinary RAM deliberately clears on the next independent wake or power-up.
// No card-detect pin: a double mount failure may also mean unreadable media.
static bool deliveryWaitForCard=false;
static time_t lastMorningBoundary=0; // avoid syncing twice for the same sunrise
// Checked POSIX descriptor interface; avoids Arduino File's void flush/close.
class CheckedLog {
  int fd=-1;
public:
  explicit operator bool() const {return fd>=0;}
  void take(CheckedLog &other){fd=other.fd;other.fd=-1;}
  bool open(const char *relative) {
    char p[208];snprintf(p,sizeof(p),"/sd%s",relative);
    SDTrace::context(relative);fd=SDTrace::op(SDTrace::LOG_OPEN,0,[&](){return ::open(p,O_WRONLY|O_CREAT|O_EXCL,0666);});return fd>=0;
  }
  bool reopenAppend(const char *relative) {
    if(fd>=0)return false;
    char p[208];snprintf(p,sizeof(p),"/sd%s",relative);
    SDTrace::context(relative);fd=SDTrace::op(SDTrace::LOG_OPEN,0,[&](){return ::open(p,O_WRONLY|O_APPEND);});return fd>=0;
  }
  size_t write(const uint8_t *p,size_t n) {
    if(Resilience::latched || fd<0)return 0;
    if(!Resilience::writeAll(fd,p,n)){Resilience::fault("log_write","session.txt");return 0;}return n;
  }
  size_t write(uint8_t c){return write(&c,1);}
  void flush(){if(fd>=0 && !Resilience::latched && SDTrace::op(SDTrace::LOG_SYNC,0,[&](){return ::fsync(fd);})!=0)Resilience::fault("log_sync","session.txt");}
  void close(){if(fd>=0){int old=fd;fd=-1;if(SDTrace::op(SDTrace::LOG_CLOSE,0,[&](){return ::close(old);})!=0)Resilience::fault("log_close","session.txt");}}
};
CheckedLog logFile;
bool postJournalConnected();
bool uploadJournal();
void storageSelfTest();
void captureTest();
void fullStackTest();
void deliveryTest();
bool runDayDelivery(bool bench,time_t deadline);
bool serviceDayDelivery(time_t now,time_t start);

char folder[96];
bool sdMounted=false,storageFault=false,micRunning=false,clockKnown=false;
bool bootTestDone=false,fatalConfig=false,sessionFailed=false;
std::atomic<bool> syncNotification{false};
time_t lastSyncEpoch=0,lastAttemptEpoch=0;
uint64_t lastSyncBootUs=0,lastAttemptBootUs=0;
bool lastSyncAttemptOK=false;
uint32_t failedSyncs=0;
int lastAttemptDate=-1;
int lastReadError=0;
CpuPowerPolicy cpuPower;
bool powerFault=false;
RTC_DATA_ATTR RecorderSleep::Checkpoint retainedSleep;
bool resumedFromSleep=false,rtcResumeRejected=false;
uint32_t sleepCycles=0,testStage=0;
bool sleepTestCompleted=false;
int noonSyncDate=-1;
uint32_t noonSyncAttempts=0;
time_t preNightSyncStart=0;
int64_t lastSleepDurationSeconds=0;
uint32_t lastSyncDurationMs=0;
uint32_t syncIntervalSeconds=RecorderClock::DAY,worstDriftPpb=0;
int64_t syncOldWallUs=0,syncMonoUs=0;
double syncCorrectionSeconds=0;
// Callback data is published by syncNotification's release/acquire ordering.


bool requestActiveCpu() {
  bool ok=cpuPower.requireActive([](){return getCpuFrequencyMhz();},
                                [](uint32_t mhz){return setCpuFrequencyMhz(mhz);});
  powerFault=!ok;
  if(!ok && Serial)Serial.println("POWER FAULT: active CPU frequency could not be restored; capture/storage/sync deferred.");
  return ok;
}
void updateDaytimeCpu() {
  bool safe=clockKnown && bootTestDone && !sessionFailed && !storageFault && !fatalConfig &&
            !powerFault && !micRunning && !sdMounted && !logFile && WiFi.getMode()==WIFI_OFF && !Serial && !V1USB::holdAwake();
  if(!cpuPower.updateIdle(safe,[](){return getCpuFrequencyMhz();},
                              [](uint32_t mhz){return setCpuFrequencyMhz(mhz);})) {
    // A refused idle reduction must not prevent recording at the active clock.
    requestActiveCpu();
  }
}

void led(bool on){digitalWrite(STATUS_LED,on?LOW:HIGH);}
void pattern(unsigned pulses,unsigned period) {
  uint32_t t=millis()%period;led(t<pulses*250 && t%250<100);
}
void showFault(){led(millis()%200<100);}
bool wifiOnly=false;
uint32_t wifiSent=0,wifiFailed=0,clipsUnconfirmed=0;
struct ClipSaveTiming {
  uint64_t sdUs=0, wifiConnectUs=0, wifiUploadUs=0, wifiDisconnectUs=0, totalUs=0;
  double audioSeconds=0.0;
  bool sdAttempted=false, sdOK=false, wifiAttempted=false, wifiOK=false;
};
ClipSaveTiming lastClipSave;
uint64_t lastCompletedGapUs=0;
char latestTestSummary[240]="TEST not run since power-on";
bool wifiConfigured(){
  return Recorder::device.wifi && strlen(WIFI_SSID) && strcmp(WIFI_SSID,"YOUR_WIFI_NAME") && strcmp(WIFI_PASSWORD,"YOUR_WIFI_PASSWORD");
}
static bool usbClock=false;
RTC_DATA_ATTR uint8_t wakePlan=0;
static uint8_t thisWake=0;
bool backupConfigured() {
  return wifiConfigured() && strcmp(BACKUP_TOKEN,"YOUR_BACKUP_TOKEN") && !strncmp(BACKUP_BASE_URL,"http://",7) && strlen(BACKUP_BASE_URL)>7 && strlen(BACKUP_TOKEN)>0;
}
bool useDestination() {
  // I/O owner only. Never clear the persistent SD fault here.
  if(!FORCE_WIFI_ONLY && !Resilience::latched && !storageFault && sdMounted) {
    wifiOnly=false;return true;
  }
  if(!Resilience::ready && !backupConfigured())return false;
  if(logFile)logFile.close();
  if(sdMounted)SDTrace::action(SDTrace::UNMOUNT,[](){SD.end();});sdMounted=false;
  if(!wifiOnly)Resilience::record(backupConfigured()?"MODE WIFI_ONLY SD writes disabled":"MODE METADATA_ONLY no durable audio sink");
  wifiOnly=true;storageFault=false;return true;
}
void printStatus() {
  if(!Serial || micRunning)return;
  Serial.println("\nXiao SD v1.0.19 STATUS (credentials are not printed)");
#if defined(ARDUINO_USB_CDC_ON_BOOT)
  Serial.printf("USB_CDC_ON_BOOT=%d\n",ARDUINO_USB_CDC_ON_BOOT);
#endif
  Serial.printf("CPU MHz=%u active=%u idle_target=%u daytime_reduction=%d transitions=%u transition_failures=%u power_fault=%d\n",
                getCpuFrequencyMhz(),cpuPower.activeMHz(),cpuPower.idleMHz(),cpuPower.enabled(),cpuPower.attempts(),cpuPower.failures(),powerFault);
  Serial.printf("SLEEP enabled=%d self_test=%d rtc_resume=%d cycles=%u last_sleep_seconds=%lld test_stage=%u test_complete=%d noon_attempts=%u last_sync_ms=%u\n",
                ENABLE_DAYTIME_SLEEP,SLEEP_SELF_TEST,resumedFromSleep,(unsigned)sleepCycles,(long long)lastSleepDurationSeconds,(unsigned)testStage,sleepTestCompleted,(unsigned)noonSyncAttempts,(unsigned)lastSyncDurationMs);
  Serial.printf("PSRAM total=%u free=%u ring_allocated=%d clip_allocated=%d\n",(unsigned)ESP.getPsramSize(),(unsigned)ESP.getFreePsram(),ring!=nullptr,clip!=nullptr);
  bool missingName=!strcmp(WIFI_SSID,"YOUR_WIFI_NAME") || !strlen(WIFI_SSID);
  bool missingPassword=!strcmp(WIFI_PASSWORD,"YOUR_WIFI_PASSWORD");
  Serial.printf("SSID_needs_edit=%d PASSWORD_needs_edit=%d config_fault=%d\n",missingName,missingPassword,fatalConfig);
  Serial.printf("Clock_known=%d boot_time_source=%s rtc_resume_rejected=%d last_sync_attempt_ok=%d failed_sync_attempts=%u WiFi_status=%d\n",clockKnown,!clockKnown?"UNKNOWN":usbClock?"USB_UTC":resumedFromSleep?"RTC_RESUME":"NTP_THIS_BOOT",rtcResumeRejected,lastSyncAttemptOK,(unsigned)failedSyncs,(int)WiFi.status());
  Serial.printf("Startup_test_done=%d SD_mounted=%d storage_fault=%d session_failed=%d\n",bootTestDone,sdMounted,storageFault,sessionFailed);
  if(fatalConfig) {

    if(!ring || !clip)Serial.println("CONFIG FAULT: PSRAM allocation failed. Select Tools > PSRAM > OPI PSRAM and upload again.");
    if(FORCE_WIFI_ONLY && !backupConfigured())Serial.println("CONFIG FAULT: WiFi-only requires BACKUP_BASE_URL and BACKUP_TOKEN");
    if(!missingName && !missingPassword && ring && clip)Serial.println("CONFIG FAULT: check latitude, longitude and maximum clip settings.");
  }
  char localNow[40];time_t stamp=time(nullptr);struct tm tmNow;localtime_r(&stamp,&tmNow);strftime(localNow,sizeof(localNow),"%Y-%m-%d %H:%M:%S %Z",&tmNow);
  Serial.printf("Clock_local=%s epoch=%lld\n",localNow,(long long)stamp);
  Serial.printf("DESTINATION wifi_only=%d forced=%d wifi_ack=%u wifi_failed=%u no_confirmed_copy=%u\n",wifiOnly,FORCE_WIFI_ONLY,unsigned(wifiSent),unsigned(wifiFailed),unsigned(clipsUnconfirmed));
  Serial.printf("RECORDING periodic_interval_seconds=%u periodic_clip_seconds=%u event_trigger_unchanged=1\n",(unsigned)PERIODIC_SECONDS,(unsigned)PERIODIC_CLIP_SECONDS);
  Serial.printf("LAST_SAVE audio_seconds=%.2f sd_status=%s sd_seconds=%.3f wifi_connect_seconds=%.3f wifi_upload_seconds=%.3f wifi_disconnect_seconds=%.3f total_save_seconds=%.3f wifi_ack=%d last_completed_gap_seconds=%.3f\n",
     lastClipSave.audioSeconds,lastClipSave.sdAttempted?(lastClipSave.sdOK?"VERIFIED":"FAILED"):"SKIPPED",
     double(lastClipSave.sdUs)/1e6,double(lastClipSave.wifiConnectUs)/1e6,double(lastClipSave.wifiUploadUs)/1e6,
     double(lastClipSave.wifiDisconnectUs)/1e6,double(lastClipSave.totalUs)/1e6,lastClipSave.wifiOK,double(lastCompletedGapUs)/1e6);
  Serial.println(latestTestSummary);
  for(unsigned i=1;i<SDTrace::COUNT;i++){const auto &m=SDTrace::clip[i];if(m.calls){char line[256];SDTrace::format(line,sizeof(line),"last_clip",SDTrace::Stage(i),m);Serial.println(line);}}
  for(unsigned i=1;i<SDTrace::COUNT;i++){const auto &m=SDTrace::session[i];if(m.calls){char line[256];SDTrace::format(line,sizeof(line),"session",SDTrace::Stage(i),m);Serial.println(line);}}
  Serial.printf("WiFi_hostname=%s\n",Resilience::hostname());
  Serial.printf("INTEGRITY latched=%d journal_ready=%d backup_enabled=%d spi_hz=%u\n",Resilience::latched,Resilience::ready,strlen(BACKUP_BASE_URL)>0,unsigned(SD_SPI_HZ));
  Serial.printf("DAY_DELIVERY enabled=%d live_wifi_activity=%d next_epoch=%lld morning_sync_pending=%d wait_card=%d\n",ENABLE_DAY_BULK,ENABLE_WIFI_ACTIVITY_NOTICES,(long long)deliveryNextEpoch,morningSyncPending,deliveryWaitForCard);
  V1USB::status();
  Serial.printf("RECORDER board=%s sd=%d wifi=%d wifi_configured=%d lora=%d wake=%u writer=%d\n",Recorder::device.name,Recorder::device.sd,Recorder::device.wifi,wifiConfigured(),Recorder::device.lora,thisWake,EventUpload::workerHandle!=nullptr);
  char wire[Settings::Capacity];
  if(Settings::format(Settings::current,wire,sizeof(wire)))Serial.printf("V1_POLICY %s\n",wire);
  EventUpload::status();
  Serial.printf("V1_TIMING retry_streak=%u retry_base_s=%u max_retry_s=%u guard_s=%u drain_s=%u folder_limit=%u\n",
    unsigned(deliveryNoProgress),unsigned(DeliveryPlan::retrySeconds(0)),unsigned(DeliveryPlan::retrySeconds(255)),
    unsigned(PRE_NIGHT_WAKE_SECONDS),unsigned(DELIVERY_DRAIN_SECONDS),unsigned(DeliveryPlan::NIGHT_FOLDER_CLIPS));
  Serial.println("Extended lines while idle: !utc <Unix milliseconds> | !policy <P1,...> | !export");
  Serial.println("Commands while idle: s=status l=journal w=send journal c=10s capture test t=storage test b=90s full-stack test u=upload bench WAVs R=clear SD latch");
}
void extendedCommand(const char *line){
  if(!strncmp(line,"utc ",4)){
    char *end=nullptr;
    long long ms=strtoll(line+4,&end,10);
    if(strlen(line+4)==13 && !*end && ms>=1704067200000LL && ms<4102444800000LL){
      timeval tv{};tv.tv_sec=ms/1000;tv.tv_usec=(ms%1000)*1000;
      if(!settimeofday(&tv,nullptr)){
        clockKnown=usbClock=lastSyncAttemptOK=true;
        lastSyncEpoch=lastAttemptEpoch=tv.tv_sec;lastSyncBootUs=lastAttemptBootUs=esp_timer_get_time();
        anchorClock();Serial.println("UTC_OK");return;
      }
    }
  }else if(!strncmp(line,"policy ",7)){
    Settings::Policy cfg;
    if(Settings::parse(line+7,cfg) && cfg.revision && Settings::apply(cfg)){
      EventUpload::reflect();Serial.println("POLICY_OK");return;
    }
  }else if(!strcmp(line,"export") && Recorder::device.sd && !sdMounted && !logFile &&
           !V1USB::active() && V1USB::exportSupported() && !EventUpload::writing.load()){
    stopMic();SD.end();
    if(V1USB::exportRequest())return;
  }
  Serial.println("COMMAND_REJECTED");
}
void noteUSBActivity();
static bool extendedInProgress=false;
static uint32_t commandStart=0;
void serviceSerial() {
  if(micRunning || EventUpload::busy())return;
  static bool wasConnected=false;
  static uint32_t lastPrint=0;
  bool connected=bool(Serial),request=false;
  while(!EventUpload::busy() && Serial.available()) {
    bool &extended=extendedInProgress;
    static char line[96];
    static size_t used=0;
    char c=Serial.read();noteUSBActivity();
    if(extended){
      if(c=='\n' || c=='\r'){
        extended=false;
        if(used<sizeof(line)){line[used]=0;extendedCommand(line);}
        else Serial.println("COMMAND_TOO_LONG");
        used=0;
      }else if(used<sizeof(line)){
        if(c<' ' || c>'~')used=sizeof(line);else line[used++]=c;
      }
      continue;
    }
    if(c=='!'){extended=true;commandStart=millis();used=0;continue;}
    if(c=='s'||c=='S'||c=='?')request=true;
    if(c=='l')Serial.print(Resilience::journal());
    if(c=='w')Serial.println(uploadJournal()?"JOURNAL_UPLOAD_OK":"JOURNAL_UPLOAD_FAILED_OR_DISABLED");
    if(c=='t' && Recorder::device.sd && !sdMounted)storageSelfTest();
    if(c=='c' && clip && ring)captureTest();
    if(c=='b')fullStackTest();
    if(c=='u')deliveryTest();
    if(c=='R' && Recorder::device.sd && !sdMounted && Resilience::recover()){storageFault=false;sessionFailed=false;bootTestDone=false;Serial.println("RECOVERY_ARMED: startup verification will run before recording");}
  }
  bool repeatFault=fatalConfig && uint32_t(millis()-lastPrint)>=5000;
  if(connected && (!wasConnected || request || repeatFault)){printStatus();lastPrint=millis();}
  wasConnected=connected;
}
void timedWait(uint32_t ms,bool error) {
  uint32_t start=millis();while(!V1USB::active() && uint32_t(millis()-start)<ms){serviceSerial();if(error)showFault();else pattern(4,2000);delay(25);}
}
void __attribute__((format(printf,1,2))) logLine(const char *fmt,...) {
  // Recording core must not perform synchronous writes during acquisition.
  if(!EventUpload::writing.load() && micRunning){storageFault=true;return;}
  char line[512];va_list ap;va_start(ap,fmt);vsnprintf(line,sizeof(line),fmt,ap);va_end(ap);
  if(Serial)Serial.println(line);
  if(logFile && !Resilience::latched){size_t n=strlen(line);if(logFile.write((const uint8_t*)line,n)!=n || logFile.write((uint8_t)'\n')!=1)storageFault=true;}
}
void stopMic(){trackOverflows=false;destroyI2S();micRunning=false;}
void utcText(time_t t,char *out,size_t n){struct tm v;gmtime_r(&t,&v);strftime(out,n,"%Y-%m-%dT%H:%M:%SZ",&v);}
void localText(time_t t,char *out,size_t n){struct tm v;localtime_r(&t,&v);strftime(out,n,"%Y-%m-%d %H:%M:%S %Z",&v);}
int dateKey(time_t t){struct tm v;localtime_r(&t,&v);return (v.tm_year+1900)*1000+v.tm_yday;}
int64_t utcUs(uint64_t bootUs){return clockKnown?utcMinusBootUs+(int64_t)bootUs:0;}
void anchorClock(){struct timeval tv;gettimeofday(&tv,nullptr);utcMinusBootUs=int64_t(tv.tv_sec)*1000000+tv.tv_usec-esp_timer_get_time();}
const char *resetReasonName() {
  switch(esp_reset_reason()) {
    case ESP_RST_POWERON:return "POWER_ON";
    case ESP_RST_EXT:return "EXTERNAL";
    case ESP_RST_SW:return "SOFTWARE";
    case ESP_RST_PANIC:return "PANIC";
    case ESP_RST_INT_WDT:return "INTERRUPT_WATCHDOG";
    case ESP_RST_TASK_WDT:return "TASK_WATCHDOG";
    case ESP_RST_WDT:return "WATCHDOG";
    case ESP_RST_DEEPSLEEP:return "DEEP_SLEEP";
    case ESP_RST_BROWNOUT:return "BROWNOUT";
    default:return "OTHER";
  }
}
void timeAvailable(struct timeval *tv){
  if(syncNotification.load())return;
  int64_t expected=syncOldWallUs+(esp_timer_get_time()-syncMonoUs);
  syncCorrectionSeconds=(int64_t(tv->tv_sec)*1000000+tv->tv_usec-expected)/1e6;
  syncNotification.store(true);
}
bool syncClockForDelivery(bool holdConnection) {
  if(!wifiConfigured() || V1USB::active())return false;
  if(!requestActiveCpu()){lastSyncAttemptOK=false;failedSyncs++;lastAttemptBootUs=esp_timer_get_time();return false;}
  // Only while microphone stopped and SD unmounted. Never print credentials.
  lastAttemptBootUs=esp_timer_get_time();syncNotification.store(false);
  struct timeval before;gettimeofday(&before,nullptr);
  syncMonoUs=esp_timer_get_time();
  syncOldWallUs=int64_t(before.tv_sec)*1000000+before.tv_usec;
  bool hadClock=clockKnown;
  uint32_t syncBegin=millis();
  WiFi.mode(WIFI_STA);WiFi.setHostname(Resilience::hostname());WiFi.setAutoReconnect(false);
  if(holdConnection)DayLink::prepareStation();
  WiFi.begin(WIFI_SSID,WIFI_PASSWORD);
  if(holdConnection)WiFi.setScanMethod(WIFI_FAST_SCAN);
  uint32_t start=millis();
  while(!V1USB::active() && WiFi.status()!=WL_CONNECTED && uint32_t(millis()-start)<20000){serviceSerial();pattern(4,2000);delay(50);}
  if(!V1USB::active() && WiFi.status()==WL_CONNECTED) {
    sntp_set_time_sync_notification_cb(timeAvailable);
    // configTzTime restarts SNTP so each attempt requests a fresh update.
    configTzTime(NZ_TIMEZONE,"pool.ntp.org","time.cloudflare.com","time.google.com");
    start=millis();while(!V1USB::active() && !syncNotification.load() && uint32_t(millis()-start)<15000){serviceSerial();pattern(4,2000);delay(50);}
  }
  esp_sntp_stop();
  if(!V1USB::active() && syncNotification.load() && backupConfigured() && (!hadClock || preNightSyncStart>time(nullptr)+15))
    EventUpload::checkConnected();
  if(!holdConnection || WiFi.status()!=WL_CONNECTED){
    WiFi.disconnect(true,false);WiFi.mode(WIFI_OFF);delay(100);
  }
  time_t now=time(nullptr);
  lastSyncAttemptOK=syncNotification.load() && now>1704067200;
  if(lastSyncAttemptOK){
    if(hadClock)syncIntervalSeconds=RecorderClock::interval(now-lastSyncEpoch,syncCorrectionSeconds,worstDriftPpb,syncIntervalSeconds);
    if(Serial)Serial.printf("CLOCK correction_seconds=%.6f measured=%d interval_seconds=%u worst_drift_ppb=%u next_sync_epoch=%lld\n",
      syncCorrectionSeconds,hadClock,(unsigned)syncIntervalSeconds,(unsigned)worstDriftPpb,(long long)(now+syncIntervalSeconds));
    clockKnown=true;usbClock=false;lastSyncEpoch=now;lastSyncBootUs=esp_timer_get_time();anchorClock();}
  else failedSyncs++;
  lastAttemptEpoch=clockKnown?now:0;
  if(clockKnown)lastAttemptDate=dateKey(now);
  lastSyncDurationMs=millis()-syncBegin;
  if(Serial)Serial.printf("NTP result=%s elapsed_ms=%u utc_epoch=%lld\n",lastSyncAttemptOK?"OK":"FAIL",(unsigned)lastSyncDurationMs,(long long)now);
  // The PC needs a complete status after sync even when no new command arrives.
  if(lastSyncAttemptOK && Serial && !V1USB::active())printStatus();
  return lastSyncAttemptOK;
}
bool syncClock(){return syncClockForDelivery(false);}

// NOAA fractional-year approximation. Associate solar UTC hours with the
// selected NZ calendar date using local noon (avoids a UTC-date rollover bug).
bool sunTimes(time_t localDayAnchor,time_t &rise,time_t &set) {
  struct tm d;localtime_r(&localDayAnchor,&d);int year=d.tm_year+1900;
  int days=(year%4==0 && (year%100!=0 || year%400==0))?366:365;
  double g=2*M_PI*d.tm_yday/days;
  double eq=229.18*(0.000075+0.001868*cos(g)-0.032077*sin(g)-0.014615*cos(2*g)-0.040849*sin(2*g));
  double dec=0.006918-0.399912*cos(g)+0.070257*sin(g)-0.006758*cos(2*g)+0.000907*sin(2*g)-0.002697*cos(3*g)+0.00148*sin(3*g);
  double lat=SITE_LATITUDE*M_PI/180;
  double h=cos(90.833*M_PI/180)/(cos(lat)*cos(dec))-tan(lat)*tan(dec);
  if(h< -1 || h>1)return false;
  double ha=acos(h)*180/M_PI;
  d.tm_hour=12;d.tm_min=d.tm_sec=0;d.tm_isdst=-1;time_t noon=mktime(&d);
  time_t utcMidnight=(noon/86400)*86400;
  rise=utcMidnight+(time_t)llround((720-4*(SITE_LONGITUDE+ha)-eq)*60);
  set=utcMidnight+(time_t)llround((720-4*(SITE_LONGITUDE-ha)-eq)*60);
  while(rise<noon-43200)rise+=86400;while(rise>noon+43200)rise-=86400;
  while(set<noon-43200)set+=86400;while(set>noon+43200)set-=86400;
  return rise<set;
}
time_t shiftedLocalNoon(time_t now,int days) {
  struct tm d;localtime_r(&now,&d);d.tm_hour=12;d.tm_min=d.tm_sec=0;d.tm_mday+=days;d.tm_isdst=-1;return mktime(&d);
}
bool nightWindow(time_t now,time_t &start,time_t &end) {
  time_t rise,set,otherRise,otherSet;
  if(!sunTimes(now,rise,set))return false;
  if(now<rise) {
    if(!sunTimes(shiftedLocalNoon(now,-1),otherRise,otherSet))return false;
    start=otherSet-START_BEFORE_SUNSET_MIN*60;end=rise;
  } else {
    if(!sunTimes(shiftedLocalNoon(now,1),otherRise,otherSet))return false;
    start=set-START_BEFORE_SUNSET_MIN*60;end=otherRise;
  }
  return end>start;
}
void buildFilters() {
  int weights[46]={};
  for(int a=0;a<16;a++) for(int b=0;b<16;b++) for(int c=0;c<16;c++) weights[a+b+c]++;
  for(int j=0;j<6;j++) for(int v=0;v<256;v++) {
    int sum=0;for(int k=0;k<8;k++) if(j*8+k<46) sum+=((v>>k)&1?1:-1)*weights[j*8+k];
    lut[j][v]=sum;
  }
  double total=0;
  for(int i=0;i<127;i++) {
    int m=i-63;double fc=43000.0/192000.0;
    double sinc=m?sin(2*M_PI*fc*m)/(M_PI*m):2*fc;
    fir[i]=sinc*(0.42-0.5*cos(2*M_PI*i/126)+0.08*cos(4*M_PI*i/126));total+=fir[i];
  }
  for(int i=0;i<127;i++)fir[i]/=total;
  dcPole=expf(-2*M_PI*100/PCM_SAMPLE_RATE_HZ);
  wideDcPole=expf(-2*M_PI*100/RECORD_RATE_HZ);
  // RBJ second-order Butterworth high-pass, 20kHz at 96kHz.
  double w=2*M_PI*20000/PCM_SAMPLE_RATE_HZ, c=cos(w), alpha=sin(w)/sqrt(2.0), a0=1+alpha;
  hpB0=(1+c)/(2*a0);hpB1=-(1+c)/a0;hpB2=hpB0;
  hpA1=-2*c/a0;hpA2=(1-alpha)/a0;
}
void resetFilters() {
  memset(history,0,sizeof(history));firPos=0;wordCount=0;prevWord=olderWord=0;
  dcInput=dcOutput=hpZ1=hpZ2=0;
  wideDcInput=wideDcOutput=0;
}
size_t convert(const uint8_t *raw,size_t bytes,int16_t *out) {
  size_t count=0,wideCount=0;
  for(size_t p=0;p<bytes;p+=2) {
    uint16_t w=uint16_t(raw[p])|(uint16_t(raw[p+1])<<8);
    int sum=lut[0][w&255]+lut[1][w>>8];
    if(wordCount>=1)sum+=lut[2][prevWord&255]+lut[3][prevWord>>8];
    if(wordCount>=2)sum+=lut[4][olderWord&255]+lut[5][olderWord>>8];
    history[firPos]=sum/4096.0f;
    // Preserve the existing CIC intermediate before the 43 kHz detector FIR.
    // Its response is not flat to Nyquist; the wideband path is experimental.
    const float wide=history[firPos];
    float wy=wide-wideDcInput+wideDcPole*wideDcOutput;
    wideDcInput=wide;wideDcOutput=wy;
    float ws=wy*(8*32768.0f);
    if(ws>32767)ws=32767;else if(ws< -32768)ws=-32768;
    widePCM[wideCount++]=(int16_t)lroundf(ws);
    if(wordCount&1) {
      float f=0;int pos=firPos;
      for(int j=0;j<127;j++){f+=fir[j]*history[pos];if(--pos<0)pos=126;}
      float y=f-dcInput+dcPole*dcOutput;dcInput=f;dcOutput=y;
      float scaled=y*(8*32768.0f);
      if(scaled>32767){scaled=32767;clipped++;}
      if(scaled< -32768){scaled=-32768;clipped++;}
      out[count++]=(int16_t)lroundf(scaled);
    }
    firPos=(firPos+1)%127;olderWord=prevWord;prevWord=w;wordCount++;
  }
  return wideCount==count*RECORD_RATIO?count:0;
}
float powerOf(const int16_t *samples,size_t n) {
  double power=0;
  for(size_t i=0;i<n;i++) {
    float x=samples[i], y=hpB0*x+hpZ1;
    hpZ1=hpB1*x-hpA1*y+hpZ2;hpZ2=hpB2*x-hpA2*y;power+=y*y;
  }
  return power/n;
}
bool readBlock() {
  size_t n=0;lastReadBegin=esp_timer_get_time();
  esp_err_t e=i2s_channel_read(rx_chan,io_buffer,sizeof(io_buffer),&n,1000);
  lastReadEnd=esp_timer_get_time();lastReadError=(int)e;
  if(e!=ESP_OK || n!=sizeof(io_buffer) || overflowCount)return false;
  uint64_t t=esp_timer_get_time();if(convert(io_buffer,n,pcm)!=PCM_BLOCK)return false;
  V1USB::feed(widePCM,PCM_BLOCK*RECORD_RATIO);
  uint32_t us=esp_timer_get_time()-t;if(us>maxProcessUs)maxProcessUs=us;if(us>5333)overBudget++;
  return true;
}
bool startMic() {
  led(true);trackOverflows=false;
  if(!enterRawSampler()){stopMic();return false;}
  micRunning=true;resetFilters();
  for(int i=0;i<16;i++) {
    size_t n=0;if(i2s_channel_read(rx_chan,io_buffer,sizeof(io_buffer),&n,1000)!=ESP_OK || n!=sizeof(io_buffer)){stopMic();return false;}
  }
  overflowCount=0;
  for(int i=0;i<20;i++)if(!readBlock()){stopMic();return false;}
  overflowCount=0;trackOverflows=true;runSamples=0;runFirstSampleUs=0;ringPos=ringCount=0;
  return true;
}
void remember(const int16_t *p,size_t n) {
  for(size_t i=0;i<n;i++){ring[2*ringPos]=p[2*i];ring[2*ringPos+1]=p[2*i+1];ringPos=(ringPos+1)%PRE;if(ringCount<PRE)ringCount++;}
}
void pretrigger() {
  clipCount=ringCount;uint32_t pos=(ringPos+PRE-ringCount)%PRE;
  for(uint32_t i=0;i<ringCount;i++){clip[2*i]=ring[2*pos];clip[2*i+1]=ring[2*pos+1];pos=(pos+1)%PRE;}
}
void put16(uint8_t *p,uint16_t x){p[0]=x;p[1]=x>>8;}
void put32(uint8_t *p,uint32_t x){for(int i=0;i<4;i++)p[i]=x>>(8*i);}

bool enoughSpace(){return SDTrace::op(SDTrace::SPACE,0,[](){return SD.totalBytes()>SD.usedBytes()+MIN_FREE_BYTES;},false,true);}
void logSyncState() {
  char stamp[32],attempt[32];utcText(lastSyncEpoch,stamp,sizeof(stamp));utcText(lastAttemptEpoch,attempt,sizeof(attempt));
  logLine("CLOCK interval_seconds=%u worst_drift_ppb=%u next_sync_epoch=%lld",(unsigned)syncIntervalSeconds,(unsigned)worstDriftPpb,(long long)(lastSyncEpoch+syncIntervalSeconds));
  logLine("TIME last_sync_utc=%s last_sync_boot_us=%llu age_seconds=%lld last_attempt_utc=%s last_attempt_status=%s failed_attempts=%u",stamp,(unsigned long long)lastSyncBootUs,(long long)(time(nullptr)-lastSyncEpoch),attempt,lastSyncAttemptOK?"OK":"FAIL",(unsigned)(failedSyncs));
  if(lastSyncBootUs && lastSyncAttemptOK && syncOldWallUs>1704067200000000LL)
    logLine("CLOCK_ADJUST correction_seconds=%.6f sync_epoch=%lld",syncCorrectionSeconds,(long long)lastSyncEpoch);
  logLine("TIME_MAP utc_minus_boot_us=%lld sample_timestamp_uncertainty_includes_dma_us=%u",(long long)utcMinusBootUs,(unsigned)(DMA_US));
}
bool openSession(const char *kind,time_t scheduleStart,time_t scheduleEnd) {
  if(!requestActiveCpu())return false;
  stopMic();led(true);sessionFailed=false;SDTrace::resetSession();SDTrace::context("session_mount");
  time_t now=time(nullptr);struct tm d;gmtime_r(&now,&d);char stamp[32];strftime(stamp,sizeof(stamp),"%Y%m%dT%H%M%SZ",&d);
  snprintf(folder,sizeof(folder),"/%s_%s_%08lx",kind,clockKnown?stamp:"UNKNOWN",(unsigned long)esp_random());
  if(!FORCE_WIFI_ONLY && !Resilience::latched) {
    storageFault=false;
    bool mounted=SDTrace::op(SDTrace::MOUNT,0,[](){return SD.begin(SD_CS,SPI,SD_SPI_HZ);},false,true);
    if(!mounted){SDTrace::action(SDTrace::UNMOUNT,[](){SD.end();});delay(100);mounted=SDTrace::op(SDTrace::MOUNT,0,[](){return SD.begin(SD_CS,SPI,SD_SPI_HZ);},false,true);Resilience::record(mounted?"SD_MOUNT_RETRY_OK":"SD_MOUNT_RETRY_FAILED");}
    if(!mounted)Resilience::fault("mount","/sd");
    else {
      sdMounted=true;
      if(SD.cardType()==CARD_NONE || !enoughSpace())Resilience::fault("card_or_space","/sd");
      else if(SDTrace::op(SDTrace::STAT,0,[](){return SD.exists(folder);}) || !SDTrace::op(SDTrace::MKDIR,0,[](){return SD.mkdir(folder);},false,true))Resilience::fault("mkdir",folder);
      else {
        char path[128];snprintf(path,sizeof(path),"%s/session.txt",folder);
        if(!logFile.open(path))Resilience::fault("log_open",path);
      }
    }
  }
  if(!useDestination())return false;
  clipped=maxProcessUs=overBudget=captureErrors=0;clipSequence=eventClips=periodicClips=0;
  gapNumber=0;gapStartUs=gapEndUs=gapTotalUs=0;lastCompletedGapUs=0;totalSamples=0;sessionPeakPower=0;clipCount=0;
  anchorClock();
  logLine("SLEEP rtc_resume=%d cycles=%u last_sleep_seconds=%lld self_test=%d test_stage=%u last_ntp_ms=%u",resumedFromSleep,(unsigned)sleepCycles,(long long)lastSleepDurationSeconds,SLEEP_SELF_TEST,(unsigned)testStage,(unsigned)lastSyncDurationMs);
  logLine("RECORDER board=%s wake=%u writer=%d clock_known=%d",Recorder::device.name,thisWake,EventUpload::workerHandle!=nullptr,clockKnown);
  logLine("POWER cpu_mhz=%u active_cpu_mhz=%u daytime_cpu_mhz=%u daytime_reduction=%d clock_switch_failures=%u",getCpuFrequencyMhz(),cpuPower.activeMHz(),cpuPower.idleMHz(),cpuPower.enabled(),cpuPower.failures());
  logLine("Xiao SD overnight pilot v1.0.19 field candidate kind=%s reset_reason=%s reset_code=%d boot_us=%llu",kind,resetReasonName(),(int)esp_reset_reason(),(unsigned long long)esp_timer_get_time());
  logLine("AUDIO fs=192000 detector_fs=96000 channels=1 bits=16 gain=8 cic3_decimation=16 detector_fir_taps=127 detector_fir_cutoff_hz=43000 sd_spi_hz=%u",unsigned(SD_SPI_HZ));
  logLine("DETECTOR experimental_highpass_20k rms_multiplier=%.2f min_rms=%.2f window_samples=512 windows_required=1",TRIGGER_RMS_MULTIPLIER,MIN_TRIGGER_RMS);
  logLine("RECORD pretrigger_samples=%u post_event_seconds=%u max_seconds=%u periodic_seconds=%u periodic_clip_seconds=%u",(unsigned)(PRE),(unsigned)(POST_EVENT_SECONDS),(unsigned)(MAX_CLIP_SECONDS),(unsigned)(PERIODIC_SECONDS),(unsigned)(PERIODIC_CLIP_SECONDS));
  logLine("STORAGE free_bytes=%llu no_readback=0",(unsigned long long)(sdMounted && !Resilience::latched ? SDTrace::op(SDTrace::SPACE,0,[](){return SD.totalBytes()-SD.usedBytes();}):0));
  if(!clockKnown){logLine("UTC_UNKNOWN use_boot_us=1");logFile.flush();return useDestination();}
  char a[40],b[40];utcText(scheduleStart,a,sizeof(a));utcText(scheduleEnd,b,sizeof(b));
  logLine("SCHEDULE latitude=%.5f longitude=%.5f start_utc=%s end_utc=%s",SITE_LATITUDE,SITE_LONGITUDE,a,b);
  localText(scheduleStart,a,sizeof(a));localText(scheduleEnd,b,sizeof(b));logLine("SCHEDULE_LOCAL start=%s end=%s",a,b);
  logSyncState();
  if(!strcmp(kind,"night") && lastMorningBoundary==scheduleEnd)
    logLine("DAWN_RESUME same_sunrise=1 preserve_distinct_audio=1");
  logFile.flush();return useDestination();
}
void finishPreviousGap() {
  if(gapStartUs && gapEndUs) {
    uint64_t duration=gapEndUs-gapStartUs;gapTotalUs+=duration;lastCompletedGapUs=duration;
    logLine("GAP_END id=%u end_boot_us=%llu end_utc_us=%lld duration_us=%llu",(unsigned)(gapNumber),(unsigned long long)gapEndUs,(long long)utcUs(gapEndUs),(unsigned long long)duration);
    gapStartUs=gapEndUs=0;
  }
}
void noteRunEnd(const char *reason,bool valid) {
  if(!runSamples)return;
  logLine("LISTEN_SPAN first_sample_est_boot_us=%llu first_sample_est_utc_us=%lld samples=%llu sample_seconds=%.6f last_read_end_boot_us=%llu valid=%d end_reason=%s",(unsigned long long)runFirstSampleUs,(long long)utcUs(runFirstSampleUs),(unsigned long long)runSamples,double(runSamples)/PCM_SAMPLE_RATE_HZ,(unsigned long long)lastReadEnd,valid,reason);
  runSamples=0;
}
// Rotate only between clips on the storage owner. Keep
// calibration, periodic deadlines, sequence numbers, and the gap clock intact.
// A final sunrise partial can add one more WAV. On a directory/log creation
// failure the old descriptor stays open, and the normal SD checks still apply.
void rotateNightLog() {
  if((!EventUpload::writing.load() && micRunning) || !sdMounted || !logFile || wifiOnly || storageFault ||
     Resilience::latched || !DeliveryPlan::rotate(folder,clipSequence))return;
  time_t now=time(nullptr);
  struct tm d;
  gmtime_r(&now,&d);
  char stamp[32],next[96],path[128];
  strftime(stamp,sizeof(stamp),"%Y%m%dT%H%M%SZ",&d);
  snprintf(next,sizeof(next),"/night_%s_%08lx",stamp,(unsigned long)esp_random());
  CheckedLog nextLog;
  snprintf(path,sizeof(path),"%s/session.txt",next);
  if(SD.exists(next) || !SD.mkdir(next) || !nextLog.open(path)){
    logLine("SEGMENT_DEFER seq=%u keep_current=1",unsigned(clipSequence));
    return;
  }
  logLine("SEGMENT_CLOSE next=%s seq=%u",next,unsigned(clipSequence));
  logFile.flush();
  logFile.close();
  logFile.take(nextLog);
  char prior[96];
  snprintf(prior,sizeof(prior),"%s",folder);
  snprintf(folder,sizeof(folder),"%s",next);
  logLine("Xiao SD overnight pilot v1.0.19 field candidate kind=night continuation=1");
  logLine("SEGMENT_OPEN prior=%s seq=%u summary_scope=whole_night",prior,unsigned(clipSequence));
  logSyncState();
  logFile.flush();
}
void pauseCapture(const char *reason,bool valid) {
  uint64_t bound=lastReadBegin>DMA_US?lastReadBegin-DMA_US:0;
  stopMic();finishPreviousGap();
  if(valid && !strcmp(reason,"save_wav"))rotateNightLog();
  noteRunEnd(reason,valid);
  // A failed start before any resumed read leaves the existing gap open.
  if(!gapStartUs) {
    gapStartUs=bound?bound:esp_timer_get_time();gapEndUs=0;gapNumber++;
    logLine("GAP_BEGIN id=%u conservative_start_boot_us=%llu start_utc_us=%lld reason=%s",(unsigned)(gapNumber),(unsigned long long)gapStartUs,(long long)utcUs(gapStartUs),reason);
  }
}
void closeSession(const char *reason) {
  stopMic();finishPreviousGap();
  bool radioIdle=EventUpload::drain(sdMounted && !Resilience::latched,false);
  EventUpload::status();
  if(!radioIdle)Resilience::record("V1_EVENT shutdown_pending=1");
  if(EventUpload::submitted){
    char recap[190];
    snprintf(recap,sizeof(recap),"V1_HYBRID boot_total=%u ack=%u receipts=%u failures=%u busy=%u cooldown=%u scored=%u flags=%u low_deferred=%u hold=%d",
      EventUpload::submitted,EventUpload::delivered,EventUpload::marked,EventUpload::failed,EventUpload::skippedBusy,
      EventUpload::cooling,EventUpload::scored,EventUpload::flagged,EventUpload::deferred,EventUpload::policy.captureHold);
    Resilience::record(recap);
  }
  {
    if(gapStartUs)logLine("GAP_OPEN id=%u start_boot_us=%llu no_resume_before_session_end=1",(unsigned)(gapNumber),(unsigned long long)gapStartUs);
    logLine("SUMMARY listened_samples=%llu listened_sample_seconds=%.6f event_clips=%u periodic_clips=%u clipped_samples=%u max_conversion_us=%u conversion_blocks_over_5333us=%u capture_errors=%u completed_gap_bound_seconds=%.6f",(unsigned long long)totalSamples,double(totalSamples)/PCM_SAMPLE_RATE_HZ,(unsigned)(eventClips),(unsigned)(periodicClips),(unsigned)(clipped),(unsigned)(maxProcessUs),(unsigned)(overBudget),(unsigned)(captureErrors),double(gapTotalUs)/1e6);
    // Observed-sample coverage, NOT a claim of 100% scheduled-night coverage.
    const double listened=double(totalSamples)/PCM_SAMPLE_RATE_HZ;
    const double completedGaps=double(gapTotalUs)/1e6;
    const double measuredCoverage=(listened+completedGaps)>0?100.0*listened/(listened+completedGaps):0.0;
    logLine("LISTEN_COVERAGE listened_seconds=%.3f interrupted_completed_seconds=%.3f measured_coverage_percent=%.2f gaps_completed=%u gap_open=%d basis=observed_samples_and_completed_gaps",listened,completedGaps,measuredCoverage,(unsigned)(gapNumber-(gapStartUs?1:0)),gapStartUs!=0);
    logLine("SESSION_END reason=%s storage_fault=%d boot_us=%llu utc_us=%lld",reason,storageFault,(unsigned long long)esp_timer_get_time(),(long long)utcUs(esp_timer_get_time()));
    for(unsigned i=1;i<SDTrace::COUNT;i++){const auto m=SDTrace::session[i];if(m.calls){char trace[256];SDTrace::format(trace,sizeof(trace),"session_before_close",SDTrace::Stage(i),m);logLine("%s",trace);}}
    logFile.flush();logFile.close();
  }
  bool wasMounted=sdMounted;
  if(sdMounted)SDTrace::action(SDTrace::UNMOUNT,[](){SD.end();});sdMounted=false;
  if(wasMounted && !Resilience::latched && Resilience::lastSaved[0]) {
    if(!SDTrace::op(SDTrace::MOUNT,0,[](){return SD.begin(SD_CS,SPI,SD_SPI_HZ);},false,true))Resilience::fault("session_remount","/sd");
    else Resilience::verifyAfterRemount();
    SDTrace::action(SDTrace::UNMOUNT,[](){SD.end();});
  }
  if(Resilience::latched){storageFault=true;useDestination();}
  char summary[192];snprintf(summary,sizeof(summary),"SESSION_END mode=%s wifi_ack=%u wifi_failed=%u no_confirmed_copy=%u sd_latched=%d",wifiOnly?"WIFI_ONLY":"SD",unsigned(wifiSent),unsigned(wifiFailed),unsigned(clipsUnconfirmed),Resilience::latched);
  Resilience::record(summary);
  // Compact retained final summary includes remount/close after closing session.txt.
  const SDTrace::Stage finalStages[]={SDTrace::WRITE,SDTrace::VERIFY_READ,SDTrace::REMOUNT_READ,SDTrace::SYNC,SDTrace::MOUNT,SDTrace::REMOUNT_TOTAL};
  for(auto stage:finalStages){
    const auto &m=SDTrace::session[stage];if(!m.calls)continue;
    char trace[192];snprintf(trace,sizeof(trace),"SD_FINAL stage=%s n=%llu bytes=%llu us=%llu max_us=%llu slow100=%llu slow500=%llu slow1000=%llu fail=%llu",SDTrace::name(stage),(unsigned long long)m.calls,(unsigned long long)m.bytes,(unsigned long long)m.totalUs,(unsigned long long)m.maxUs,(unsigned long long)m.slow100,(unsigned long long)m.slow500,(unsigned long long)m.slow1000,(unsigned long long)m.failed);Resilience::record(trace);Serial.println(trace);
  }
  // Preserve the journal for daytime delivery during scheduled warm-up.
  if(radioIdle && strcmp(reason,"offline_boundary") && strcmp(reason,"startup_check_complete") && strcmp(reason,"startup_check_failed") &&
     strcmp(reason,"error_retry_pending") &&
     (strcmp(reason,"sunrise") || !ENABLE_DAY_BULK || Resilience::latched || FORCE_WIFI_ONLY))
    uploadJournal();
}
bool verifyClipAfterRemount(const uint8_t *audio) {
  // No open SD descriptors may survive an unmount. Preserve the existing
  // session log and reopen it in append-only mode, never create/truncate it.
  if(!Resilience::lastSaved[0]){Resilience::fault("missing_promoted_clip","/sd");return false;}
  logFile.flush();logFile.close();
  if(sdMounted)SDTrace::action(SDTrace::UNMOUNT,[](){SD.end();});sdMounted=false;
  if(Resilience::latched)return false;
  if(!SDTrace::op(SDTrace::MOUNT,0,[](){return SD.begin(SD_CS,SPI,SD_SPI_HZ);},false,true)){
    SDTrace::action(SDTrace::UNMOUNT,[](){SD.end();});Resilience::fault("clip_remount","/sd");return false;
  }
  sdMounted=true;
  if(!Resilience::verifyAfterRemount(audio))return false;
  char path[128];snprintf(path,sizeof(path),"%s/session.txt",folder);
  if(!logFile.reopenAppend(path)){Resilience::fault("log_reopen",path);return false;}
  return true;
}
namespace Writer { void enqueue(const char*,const DayDelivery::Meta&); }
Recorder::Completed snapshot(const char *kind,const char *reason,bool valid){
  return {clip,clipCount,candidatesInClip,clipped,clippedAtClipStart,clipStartUs,triggerUs,clipPeakPower,thresholdPower,kind,reason,valid};
}
bool persistClip(const Recorder::Completed &j) {
  int16_t *clip=j.audio;
  auto clipCount=j.count,candidatesInClip=j.candidates,clipped=j.clippedTotal,clippedAtClipStart=j.clippedBefore;
  auto clipStartUs=j.start,triggerUs=j.trigger;
  auto clipPeakPower=j.peak,thresholdPower=j.threshold;
  auto kind=j.kind,reason=j.reason;
  bool valid=j.valid;
  bool background=EventUpload::writing.load();
  if(!background)led(true);
  if(!clipCount)return true;
  EventUpload::collect(sdMounted && !Resilience::latched);
  if(sdMounted && !Resilience::latched && !enoughSpace()){Resilience::fault("space",folder);storageFault=true;}
  time_t clipEpoch=(time_t)(utcUs(clipStartUs)/1000000);struct tm d;gmtime_r(&clipEpoch,&d);
  char stamp[32],path[160];strftime(stamp,sizeof(stamp),"%Y%m%dT%H%M%SZ",&d);
  if(!clockKnown)snprintf(stamp,sizeof(stamp),"boot%llu",(unsigned long long)clipStartUs);
  snprintf(path,sizeof(path),"%s/%s_%s_%05u.wav",folder,kind,stamp,(unsigned)clipSequence++);

  uint32_t bytes=clipCount*RECORD_RATIO*sizeof(int16_t);uint8_t h[44]={};
  memcpy(h,"RIFF",4);put32(h+4,36+bytes);memcpy(h+8,"WAVEfmt ",8);put32(h+16,16);
  put16(h+20,1);put16(h+22,1);put32(h+24,RECORD_RATE_HZ);put32(h+28,RECORD_RATE_HZ*2);
  put16(h+32,2);put16(h+34,16);memcpy(h+36,"data",4);put32(h+40,bytes);
  uint64_t start=esp_timer_get_time();
  ClipSaveTiming timing{};
  timing.audioSeconds=double(clipCount)/PCM_SAMPLE_RATE_HZ;
  uint32_t hash=Resilience::fnv((const uint8_t*)clip,bytes);
  timing.sdAttempted=sdMounted && !Resilience::latched;
  uint64_t stageStart=esp_timer_get_time();
  bool ok=timing.sdAttempted && Resilience::save(path,h,(const uint8_t*)clip,bytes,hash);
  if(ok){uint64_t remountStart=esp_timer_get_time();ok=verifyClipAfterRemount((const uint8_t*)clip);
    logLine("SD_CLIP_REMOUNT_VERIFY seq=%u success=%d elapsed_us=%llu",unsigned(clipSequence-1),ok,(unsigned long long)(esp_timer_get_time()-remountStart));}
  DayDelivery::Meta deliveryMeta;deliveryMeta.rate=RECORD_RATE_HZ;deliveryMeta.bytes=bytes;deliveryMeta.hash=hash;deliveryMeta.valid=valid;deliveryMeta.utc=utcUs(clipStartUs);deliveryMeta.score=sqrtf(clipPeakPower);deliveryMeta.threshold=sqrtf(thresholdPower);
  if(ok && clockKnown && ENABLE_DAY_BULK){uint64_t metaStart=esp_timer_get_time();bool metaOK=DayDelivery::writeMeta(path,deliveryMeta);
    logLine("SD_DELIVERY_META success=%d elapsed_us=%llu",metaOK,(unsigned long long)(esp_timer_get_time()-metaStart));
    if(!metaOK){Resilience::fault("delivery_meta",path);ok=false;} // RAM fallback; orphan WAV can still be recovered in daytime after review
  }
  timing.sdUs=timing.sdAttempted?esp_timer_get_time()-stageStart:0;
  timing.sdOK=ok;
  if(timing.sdAttempted){
    char trace[256];
    SDTrace::format(trace,sizeof(trace),"clip",SDTrace::WRITE,SDTrace::clip[SDTrace::WRITE]);logLine("%s",trace);
    SDTrace::format(trace,sizeof(trace),"clip",SDTrace::VERIFY_READ,SDTrace::clip[SDTrace::VERIFY_READ]);logLine("%s",trace);
    logLine("SD_PHASES seq=%u open_us=%llu stat_us=%llu flush_us=%llu close_us=%llu rename_us=%llu verify_total_us=%llu success=%d",(unsigned)(clipSequence-1),
      (unsigned long long)SDTrace::clip[SDTrace::OPEN].totalUs,(unsigned long long)SDTrace::clip[SDTrace::STAT].totalUs,
      (unsigned long long)SDTrace::clip[SDTrace::SYNC].totalUs,(unsigned long long)SDTrace::clip[SDTrace::CLOSE].totalUs,
      (unsigned long long)SDTrace::clip[SDTrace::RENAME].totalUs,(unsigned long long)SDTrace::clip[SDTrace::VERIFY_TOTAL].totalUs,ok);
    static uint32_t lastSlowMs=0;static bool priorSlow=false;
    uint64_t worst=0;SDTrace::Stage worstStage=SDTrace::IDLE;
    for(unsigned i=1;i<SDTrace::VERIFY_TOTAL;i++)if(SDTrace::clip[i].maxUs>worst){worst=SDTrace::clip[i].maxUs;worstStage=SDTrace::Stage(i);}
    if(worst>=500000 && (!priorSlow || uint32_t(millis()-lastSlowMs)>=300000)){
      snprintf(trace,sizeof(trace),"SD_SLOW stage=%s max_us=%llu clip_seq=%u tag=%08lx",SDTrace::name(worstStage),(unsigned long long)worst,(unsigned)(clipSequence-1),(unsigned long)Resilience::fnv((const uint8_t*)path,strlen(path)));
      Resilience::record(trace);lastSlowMs=millis();priorSlow=true;
    }
  }
  if(!ok && !useDestination())return false;
  bool backupOK=false;
  if((!ok || WIFI_BACKUP_HEALTHY_SD) && ENABLE_WIFI_FALLBACK && backupConfigured()
     && EventUpload::drain(false,true)) {
    timing.wifiAttempted=true;
    stageStart=esp_timer_get_time();
    bool connected=Resilience::connect(WIFI_SSID,WIFI_PASSWORD);
    timing.wifiConnectUs=esp_timer_get_time()-stageStart;
    if(connected) {
      String url=String(BACKUP_BASE_URL)+"/clip";
      char name[192];snprintf(name,sizeof(name),"%012llx_%s",(unsigned long long)ESP.getEfuseMac(),path+1);
      for(char *q=name;*q;q++)if(*q=='/')*q='_';
      // Upload original PCM in RAM, never reread the SD copy for backup.
      stageStart=esp_timer_get_time();
      backupOK=Resilience::post(url.c_str(),BACKUP_TOKEN,name,(const uint8_t*)clip,bytes,hash,valid && clockKnown && strncmp(folder,"/bench_",7)!=0,utcUs(clipStartUs),RECORD_RATE_HZ);
      timing.wifiUploadUs=esp_timer_get_time()-stageStart;
    }
    stageStart=esp_timer_get_time();
    WiFi.disconnect(true,false);WiFi.mode(WIFI_OFF);
    timing.wifiDisconnectUs=esp_timer_get_time()-stageStart;
  }
  timing.wifiOK=backupOK;
  if(ok && ENABLE_WIFI_ACTIVITY_NOTICES && !strcmp(kind,"event") && backupConfigured()){
    bool noticeOK=false;uint64_t noticeStart=esp_timer_get_time();
    if(Resilience::connect(WIFI_SSID,WIFI_PASSWORD)){
      String url=String(BACKUP_BASE_URL)+"/journal";char full[220];snprintf(full,sizeof(full),"/sd%s",path);
      noticeOK=DayDelivery::activity(url.c_str(),BACKUP_TOKEN,full,deliveryMeta);
    }
    WiFi.disconnect(true,false);WiFi.mode(WIFI_OFF);
    logLine("ACTIVITY_NOTICE ack=%d elapsed_us=%llu",noticeOK,(unsigned long long)(esp_timer_get_time()-noticeStart));
  }
  const char *sdStatus=timing.sdAttempted?(ok?"VERIFIED":"FAILED"):"SKIPPED";
  logLine("FILE path=%s samples=%u payload_bytes_written=%u fnv1a=%08lx write_status=%s capture_valid=%d readback=%s wifi_backup=%s",path,unsigned(clipCount*RECORD_RATIO),ok?unsigned(bytes):0,(unsigned long)hash,timing.sdAttempted?(ok?"OK":"FAIL"):"SKIPPED",valid,timing.sdAttempted?(ok?"PASS":"FAIL"):"SKIPPED",backupOK?"ACK":"NO_ACK_OR_DISABLED");
  if(timing.wifiAttempted){if(backupOK)wifiSent++;else wifiFailed++;}
  if(!ok && !backupOK){
    ++clipsUnconfirmed;
    char msg[192];
    snprintf(msg,sizeof(msg),"NO_AUDIO kind=%s utc_us=%lld boot_us=%llu bytes=%u hash=%08lx candidates=%u peak=%.3f count=%u",
      kind,(long long)deliveryMeta.utc,(unsigned long long)clipStartUs,unsigned(bytes),(unsigned long)hash,
      unsigned(candidatesInClip),sqrtf(clipPeakPower),unsigned(clipsUnconfirmed));
    Resilience::record(msg);
  }
  static uint32_t lastCheckpoint=0;static bool lastBackupFailed=false;
  bool newFailure=timing.wifiAttempted && !backupOK && !lastBackupFailed;
  bool recovered=backupOK && lastBackupFailed;
  if(newFailure || recovered || millis()-lastCheckpoint>=3600000) {
    char msg[192];snprintf(msg,sizeof(msg),"CLIP sd=%s wifi=%s fnv=%08lx file=%s",sdStatus,backupOK?"ACK":"NO_ACK_OR_DISABLED",(unsigned long)hash,path);
    Resilience::record(msg);lastCheckpoint=millis();
    char counts[140];snprintf(counts,sizeof(counts),"TRANSFER_COUNTS ack=%u failed=%u unconfirmed=%u",unsigned(wifiSent),unsigned(wifiFailed),unsigned(clipsUnconfirmed));Resilience::record(counts);
  }
  if(timing.wifiAttempted)lastBackupFailed=!backupOK;
  timing.totalUs=esp_timer_get_time()-start;
  lastClipSave=timing;
  logLine("CLIP kind=%s reason=%s start_est_utc_us=%lld start_est_boot_us=%llu duration_seconds=%.6f trigger_read_end_utc_us=%lld candidates=%u peak_hp_rms=%.3f threshold_rms=%.3f clipped_since_trigger=%u save_us=%llu",kind,reason,(long long)utcUs(clipStartUs),(unsigned long long)clipStartUs,double(clipCount)/PCM_SAMPLE_RATE_HZ,(long long)(triggerUs?utcUs(triggerUs):0),(unsigned)(candidatesInClip),sqrtf(clipPeakPower),sqrtf(thresholdPower),(unsigned)(clipped-clippedAtClipStart),(unsigned long long)timing.totalUs);
  logLine("SAVE_TIMING kind=%s sd_status=%s wifi_ack=%d background=%d sd_write_verify_us=%llu wifi_connect_us=%llu wifi_upload_us=%llu wifi_disconnect_us=%llu total_processing_us=%llu",kind,sdStatus,backupOK,background,
     (unsigned long long)timing.sdUs,(unsigned long long)timing.wifiConnectUs,(unsigned long long)timing.wifiUploadUs,
     (unsigned long long)timing.wifiDisconnectUs,(unsigned long long)timing.totalUs);
  if(!strcmp(kind,"event"))eventClips++;else periodicClips++;
  // Failed uploads are counted, then monitoring resumes for the next clip.
  // There is no unlimited RAM backlog; this clip is lost if neither copy succeeded.
  logFile.flush();
  if(!useDestination())return false;
  EventUpload::collect(sdMounted && !Resilience::latched);
  if(ok && clockKnown && sdMounted && !storageFault && !Resilience::latched && !wifiOnly){
    if(background)Writer::enqueue(path,deliveryMeta);
    else EventUpload::offer(path,deliveryMeta,::clip);
  }
  return true;
}
bool saveClip(const char *kind,const char *reason,bool valid){
  return persistClip(snapshot(kind,reason,valid));
}
#include "NightWriter.h"
void acceptRead() {
  if(!runSamples) {
    runFirstSampleUs=lastReadEnd-(uint64_t)PCM_BLOCK*1000000/PCM_SAMPLE_RATE_HZ;
    if(gapStartUs && !gapEndUs)gapEndUs=lastReadEnd;
  }
  runSamples+=PCM_BLOCK;totalSamples+=PCM_BLOCK;
}
int compareFloat(const void *a,const void *b){float x=*(const float*)a,y=*(const float*)b;return (x>y)-(x<y);}
bool calibrate() {
  static float powers[563]; // Median avoids a few transient sounds dominating calibration.
  logLine("CALIBRATION begin_boot_us=%llu blocks=563 median=1",(unsigned long long)esp_timer_get_time());logFile.flush();
  if(!useDestination())return false;
  if(!startMic()){logLine("ERROR calibration_microphone_start");return false;}
  for(int i=0;i<563;i++) {
    if(!readBlock()){stopMic();logLine("ERROR calibration_read code=%d overflows=%u",lastReadError,(unsigned)((unsigned)overflowCount));return false;}
    powers[i]=powerOf(pcm,PCM_BLOCK);
  }
  stopMic();qsort(powers,563,sizeof(float),compareFloat);baselinePower=fmaxf(powers[281],1.0f);
  thresholdPower=fmaxf(MIN_TRIGGER_RMS*MIN_TRIGGER_RMS,baselinePower*TRIGGER_RMS_MULTIPLIER*TRIGGER_RMS_MULTIPLIER);
  logLine("CALIBRATION end_boot_us=%llu median_hp_rms=%.3f threshold_rms=%.3f",(unsigned long long)esp_timer_get_time(),sqrtf(baselinePower),sqrtf(thresholdPower));logFile.flush();
  return useDestination();
}
bool startupRecording() {
  if(!startMic()){logLine("ERROR startup_microphone_start");return false;}
  clipCount=0;clipPeakPower=0;candidatesInClip=0;triggerUs=0;clippedAtClipStart=clipped;
  uint32_t wanted=10*PCM_SAMPLE_RATE_HZ;
  while(clipCount<wanted) {
    pattern(2,2000);
    if(!readBlock()){pauseCapture("startup_read_error",false);logLine("ERROR startup_read code=%d overflows=%u",lastReadError,(unsigned)((unsigned)overflowCount));return false;}
    acceptRead();if(!clipCount)clipStartUs=runFirstSampleUs;
    size_t n=min(PCM_BLOCK,size_t(wanted-clipCount));memcpy(clip+clipCount*RECORD_RATIO,widePCM,n*RECORD_RATIO*sizeof(int16_t));clipCount+=n;
    float p=powerOf(pcm,n);if(p>clipPeakPower)clipPeakPower=p;
  }
  stopMic();noteRunEnd("startup_complete",true);
  return saveClip("startup","boot_check",true);
}
// Owned exclusively by the capture loop. Report only with the writer idle.
static uint32_t waitCount=0,waitRetriggers=0,capPauses=0;
static uint64_t waitSamples=0;
bool monitorNight(time_t sunrise) {
  waitCount=waitRetriggers=capPauses=0;waitSamples=0;
  Writer::ok=true;
  const bool background=EventUpload::workerHandle!=nullptr;
  if(!calibrate())return false;
  logLine("MONITOR_START utc_us=%lld",(long long)utcUs(esp_timer_get_time()));logFile.flush();
  if(!useDestination())return false;
  if(!startMic()){logLine("ERROR monitor_microphone_start");return false;}
  bool recording=false,periodic=false;
  uint64_t nextPeriodicUs=esp_timer_get_time(),lastCandidateSample=0;
  // Behind a busy writer, keep the ordinary end of an event and tentatively
  // collect subsequent samples in the remaining space. A new trigger keeps
  // that bridge. With no trigger the saved WAV ends at its original sample.
  uint32_t heldEnd=0;
  float heldPeak=0;
  auto trimQuiet=[&](){
    if(heldEnd){clipCount=heldEnd;clipPeakPower=heldPeak;heldEnd=0;}
  };
  while(time(nullptr)<sunrise) {
    if(!clockKnown && Serial && (Serial.peek()=='!' || (!recording && Serial.peek()=='s')))break;
    if(heldEnd && !Writer::working() && Writer::ok){
      trimQuiet();
      if(!Writer::handoff("event","post_event_tail"))return false;
      recording=false;clipCount=0;
    }
    if(background && !recording)Writer::tick();
    pattern(recording?2:1,2000);
    if(!readBlock()) {
      trimQuiet();captureErrors++;stopMic();Writer::wait(true);Writer::finish();
      pauseCapture("read_error",false);EventUpload::captureError();
      if(background)EventUpload::policy.captureHold=true;
      logLine("ERROR audio_read code=%d overflows=%u",lastReadError,(unsigned)((unsigned)overflowCount));
      if(recording && clipCount)saveClip(periodic?"periodic":"event","read_error_partial",false);
      return false;
    }
    acceptRead();float p=powerOf(pcm,PCM_BLOCK);if(p>sessionPeakPower)sessionPeakPower=p;
    bool candidate=p>thresholdPower;
    size_t appended=PCM_BLOCK;
    if(recording) {
      size_t n=Night::append(clipCount,CLIP,PCM_BLOCK);appended=n;memcpy(clip+clipCount*RECORD_RATIO,widePCM,n*RECORD_RATIO*sizeof(int16_t));clipCount+=n;
      if(p>clipPeakPower)clipPeakPower=p;
      if(heldEnd){
        waitSamples+=n;
        if(candidate){++waitRetriggers;heldEnd=0;}
      }
      if(candidate){lastCandidateSample=runSamples;candidatesInClip++;}
      // Ask an older upload to yield before the second buffer fills.
      if(background && Writer::working() && (clipCount+PCM_SAMPLE_RATE_HZ/2>=CLIP ||
          (!periodic && runSamples-lastCandidateSample+PCM_SAMPLE_RATE_HZ/2>=POST_EVENT_SECONDS*PCM_SAMPLE_RATE_HZ)))
        EventUpload::cancel.store(true);
    }
    remember(widePCM,PCM_BLOCK);
    if(!recording) {
      bool due=lastReadEnd>=nextPeriodicUs;
      if(due || candidate) {
        recording=true;periodic=due;pretrigger();
        clipStartUs=runFirstSampleUs+(runSamples-clipCount)*1000000/PCM_SAMPLE_RATE_HZ;
        triggerUs=candidate?lastReadEnd:0;lastCandidateSample=runSamples;
        clipPeakPower=p;candidatesInClip=candidate?1:0;clippedAtClipStart=clipped;
        if(due) {do{nextPeriodicUs+=(uint64_t)PERIODIC_SECONDS*1000000;}while(nextPeriodicUs<=lastReadEnd);}
      } else {
        // Slow background tracking (~96s time constant), only below threshold
        // and outside saved clips. No adaptation during strong events.
        baselinePower+=0.00005556f*(p-baselinePower);
        thresholdPower=fmaxf(MIN_TRIGGER_RMS*MIN_TRIGGER_RMS,baselinePower*TRIGGER_RMS_MULTIPLIER*TRIGGER_RMS_MULTIPLIER);
      }
    }
    bool maxed=clipCount>=CLIP;
    bool periodicDone=periodic && clipCount>=PERIODIC_CLIP_SECONDS*PCM_SAMPLE_RATE_HZ;
    bool tailDone=!periodic && runSamples-lastCandidateSample>=POST_EVENT_SECONDS*PCM_SAMPLE_RATE_HZ;
    // A tail is a preferred file boundary. Only a full buffer imposes a
    // hard deadline. Do not stop the sampler just to wait for verified SD I/O.
    if(recording && tailDone && !maxed && background && Writer::working()){
      if(!heldEnd){heldEnd=clipCount;heldPeak=clipPeakPower;++waitCount;}
      EventUpload::cancel.store(true);
      continue;
    }
    if(recording && (maxed || periodicDone || tailDone)) {
      const bool fullAtHandoff=maxed;
      if(heldEnd){trimQuiet();maxed=false;}
      const char *why=periodic?"scheduled":(maxed?"max_duration":"post_event_tail");
      // Truncate a partial final block if a non-default periodic length is used.
      if(periodic && clipCount>PERIODIC_CLIP_SECONDS*PCM_SAMPLE_RATE_HZ)clipCount=PERIODIC_CLIP_SECONDS*PCM_SAMPLE_RATE_HZ;
      if(background && Writer::handoff(periodic?"periodic":"event",why)){
        recording=Night::continueTail(maxed,candidatesInClip!=0,runSamples-lastCandidateSample,
                                      POST_EVENT_SECONDS*PCM_SAMPLE_RATE_HZ);
        periodic=false;clipCount=0;
        if(recording){
          ++Writer::rollovers;
          clipCount=PCM_BLOCK-appended;
          if(clipCount)memcpy(clip,widePCM+appended*RECORD_RATIO,clipCount*RECORD_RATIO*sizeof(int16_t));
          clipStartUs=runFirstSampleUs+(runSamples-clipCount)*1000000/PCM_SAMPLE_RATE_HZ;
          clipPeakPower=clipCount?p:0;clippedAtClipStart=clipped;
          candidatesInClip=clipCount && candidate?1:0;
        }
        continue;
      }
      // At capacity or on worker failure retain the explicit gap path.
      if(background && fullAtHandoff)++capPauses;
      if(background){++Writer::pauses;stopMic();Writer::wait(true);Writer::off();}
      pauseCapture(background?"writer_pressure":"save_wav",true);
      logLine("BACKGROUND hp_rms=%.3f threshold_rms=%.3f session_peak_hp_rms=%.3f",sqrtf(baselinePower),sqrtf(thresholdPower),sqrtf(sessionPeakPower));
      if(background && Writer::ok){
        if(!Writer::handoff(periodic?"periodic":"event",why))return false;
      }else if(!saveClip(periodic?"periodic":"event",why,true) || !Writer::ok)return false;
      recording=false;clipCount=0;
      if(time(nullptr)>=sunrise)break;
      if(!startMic()){logLine("ERROR restart_after_save");return false;}
    }
  }
  trimQuiet();stopMic();if(background)Writer::finish();
  logLine("WRITER_WAIT wait_count=%u wait_samples=%llu retriggers=%u cap_pauses=%u",unsigned(waitCount),(unsigned long long)waitSamples,unsigned(waitRetriggers),unsigned(capPauses));
  finishPreviousGap();noteRunEnd(clockKnown?"sunrise":"offline_boundary",true);
  if(recording && clipCount)if(!saveClip(periodic?"periodic":"event","sunrise_partial",true))return false;
  logLine("MONITOR_END sunrise_reached=%d utc_us=%lld",clockKnown,(long long)utcUs(esp_timer_get_time()));
  return Writer::ok && useDestination();
}
void printSchedule(time_t a,time_t b) {
  if(!Serial)return;
  char x[40],y[40];localText(a,x,sizeof(x));localText(b,y,sizeof(y));
  Serial.printf("Scheduled listening: %s until %s\n",x,y);
}

// Hold only the existing digital outputs. No assumed switched peripheral rail.
const gpio_num_t SLEEP_HELD_PINS[]={GPIO_NUM_3,GPIO_NUM_7,GPIO_NUM_9,GPIO_NUM_21,GPIO_NUM_41,GPIO_NUM_43};
void releaseSleepPins() {
  for(gpio_num_t pin:SLEEP_HELD_PINS) {
    pinMode((int)pin,OUTPUT);
    digitalWrite((int)pin,(pin==GPIO_NUM_21 || pin==GPIO_NUM_41 || pin==GPIO_NUM_43)?HIGH:LOW);
  }
  gpio_deep_sleep_hold_dis();
  for(gpio_num_t pin:SLEEP_HELD_PINS)gpio_hold_dis(pin);
}
void restoreSleepState() {
  time_t now=time(nullptr);
  bool timer=esp_reset_reason()==ESP_RST_DEEPSLEEP && esp_sleep_get_wakeup_cause()==ESP_SLEEP_WAKEUP_TIMER;
  if(!RecorderSleep::valid(retainedSleep,now,timer,SLEEP_SELF_TEST)) {
    rtcResumeRejected=timer;
    retainedSleep=RecorderSleep::Checkpoint{};
    return; // Cold reset/untrusted time follows the normal NTP path.
  }
  resumedFromSleep=true;clockKnown=true;
  bootTestDone=retainedSleep.bootTestDone;
  lastSyncEpoch=(time_t)retainedSleep.lastSyncEpoch;
  syncIntervalSeconds=retainedSleep.syncInterval;worstDriftPpb=retainedSleep.driftPpb;
  lastAttemptEpoch=(time_t)retainedSleep.lastAttemptEpoch;
  lastAttemptDate=retainedSleep.lastAttemptDate;
  lastSyncAttemptOK=retainedSleep.lastSyncOK;
  failedSyncs=retainedSleep.failedSyncs;
  noonSyncDate=retainedSleep.noonDate;noonSyncAttempts=retainedSleep.noonAttempts;
  preNightSyncStart=(time_t)retainedSleep.preSyncStart;
  sleepCycles=retainedSleep.cycles;testStage=retainedSleep.testStage;
  sleepTestCompleted=retainedSleep.testCompleted;
  lastSleepDurationSeconds=(int64_t)now-retainedSleep.sleepEpoch;
  // Boot-relative microsecond anchors cannot be carried through deep sleep.
  lastSyncBootUs=lastAttemptBootUs=0;anchorClock();
}
bool sleepUntil(time_t wake,bool forceForTest) {
  time_t now=time(nullptr);
  if(wake<=now+2 || wake-now>6*3600 || !clockKnown || fatalConfig || sessionFailed || storageFault || powerFault)return false;
  if(V1USB::active() || ((Serial || V1USB::holdAwake()) && !forceForTest))return false;
  // Never enter sleep with an open recording or log. Morning closeSession()
  // flushes/closes the log and SD before this path can be reached.
  if(EventUpload::busy() || EventUpload::writing.load() || micRunning || sdMounted || logFile)return false;
  stopMic();esp_sntp_stop();WiFi.disconnect(true,false);WiFi.mode(WIFI_OFF);
  SPI.end();
  retainedSleep=RecorderSleep::Checkpoint{};
  retainedSleep.sleepEpoch=now;retainedSleep.wakeEpoch=wake;
  retainedSleep.syncInterval=syncIntervalSeconds;retainedSleep.driftPpb=worstDriftPpb;
  retainedSleep.lastSyncEpoch=lastSyncEpoch;retainedSleep.lastAttemptEpoch=lastAttemptEpoch;
  retainedSleep.lastAttemptDate=lastAttemptDate;retainedSleep.lastSyncOK=lastSyncAttemptOK;
  retainedSleep.bootTestDone=bootTestDone;retainedSleep.failedSyncs=failedSyncs;
  retainedSleep.noonDate=noonSyncDate;retainedSleep.noonAttempts=noonSyncAttempts;
  retainedSleep.preSyncStart=preNightSyncStart;retainedSleep.cycles=sleepCycles+1;
  retainedSleep.testStage=testStage;retainedSleep.testCompleted=sleepTestCompleted;
  retainedSleep.testMode=SLEEP_SELF_TEST;
  RecorderSleep::seal(retainedSleep);
  if(Serial) {
    Serial.printf("SLEEP_ENTER utc_epoch=%lld wake_epoch=%lld seconds=%lld cycle=%u sd_unmounted=1 mic_stopped=1 radio_off=1\n",
                  (long long)now,(long long)wake,(long long)(wake-now),(unsigned)retainedSleep.cycles);
    Serial.flush();
  }
  // Brief safe indication only; no continuously powered status LED in sleep.
  for(unsigned i=0;i<3;i++){led(true);delay(70);led(false);delay(130);}
  for(gpio_num_t pin:SLEEP_HELD_PINS) {
    pinMode((int)pin,OUTPUT);
    digitalWrite((int)pin,(pin==GPIO_NUM_21 || pin==GPIO_NUM_41 || pin==GPIO_NUM_43)?HIGH:LOW);
    gpio_hold_en(pin);
  }
  gpio_deep_sleep_hold_en();
  time_t remaining=wake-time(nullptr);
  esp_err_t err=remaining>1?esp_sleep_enable_timer_wakeup((uint64_t)remaining*1000000ULL):ESP_ERR_INVALID_ARG;
  if(err!=ESP_OK) {
    releaseSleepPins();SPI.begin(7,8,9,SD_CS);retainedSleep.magic=0;
    if(Serial)Serial.printf("SLEEP_FAULT timer_error=%d\n",(int)err);
    return false;
  }
  esp_deep_sleep_start();
  return false; // ESP32 timer wake re-enters setup(), not this function.
}
bool canScheduleDayDelivery(){
  return ENABLE_DAY_BULK && !FORCE_WIFI_ONLY && !Resilience::latched &&
         !deliveryWaitForCard && backupConfigured();
}
time_t deliveryWakeEpoch(){
  return canScheduleDayDelivery()?deliveryNextEpoch:0;
}
// A data host gets a short setup window.  A charger does not defer delivery.
// Record activity in RAM only. USB pauses never consume a network retry.
static uint32_t lastUSBActivity=0;
static bool usbGrace=true,dayPausedForUSB=false;
void noteUSBActivity(){
  lastUSBActivity=millis();usbGrace=true;
}
bool usbWorkPending(){
  return V1USB::active() || Serial.available()>0;
}
bool deferDayForUSB(){
  if(usbWorkPending())return true;
  if(!V1USB::mounted())return false;
  if(usbGrace && uint32_t(millis()-lastUSBActivity)>=30000)usbGrace=false;
  return usbGrace;
}
bool interruptDayDelivery(){
  // Latch across socket polling and scan unwinding. Never run a command
  // recursively while the card, radio or shared recording buffer is owned.
  if(!dayPausedForUSB && usbWorkPending()){
    dayPausedForUSB=true;noteUSBActivity();
  }
  return dayPausedForUSB;
}
void maybeSleepDaytime(time_t now,time_t start) {
  if(!ENABLE_DAYTIME_SLEEP || Serial || V1USB::active() || V1USB::holdAwake())return;
  if(!resumedFromSleep && esp_timer_get_time()<int64_t(MANUAL_BOOT_DAYTIME_GRACE_SECONDS)*1000000)return;
  time_t due=(time_t)RecorderClock::attemptAt(now,lastSyncEpoch+syncIntervalSeconds,
    lastAttemptEpoch,lastSyncAttemptOK,noonSyncAttempts,noonSyncDate==dateKey(now));
  if(!wifiConfigured())due=0;
  time_t retry=deliveryWakeEpoch();
  time_t wake=(time_t)RecorderSleep::wakeAt(now,start,due,retry,PRE_NIGHT_WAKE_SECONDS);
  if(wake){
    wakePlan=wake==start-PRE_NIGHT_WAKE_SECONDS?1:wake==due?2:wake==retry?3:4;
    sleepUntil(wake,false);
  }
}
void runSleepSelfTest(time_t start,time_t end) {
  // Explicit bench-only mode: two test WAVs with three 30-second sleeps between.
  // USB data can disconnect in sleep. Test result is also retained in the final SD log.
  static uint32_t awakeSince=millis();
  if(!testStage) {
    if(!bootTestDone)return;
    testStage=1;
  }
  if(sleepCycles<3) {
    if(Serial) {
      static bool announced=false;
      if(!announced){Serial.printf("SELF_TEST awake cycle=%u rtc_resume=%d utc_epoch=%lld; sleeping in10s\n",(unsigned)sleepCycles,resumedFromSleep,(long long)time(nullptr));announced=true;}
    }
    pattern(3,3000);
    if(uint32_t(millis()-awakeSince)>=10000)sleepUntil(time(nullptr)+30,true);
    return;
  }
  if(!sleepTestCompleted) {
    bool ok=openSession("sleep_check",start,end);
    if(ok){ok=enterAudible();stopMic();if(ok)ok=startupRecording();}
    if(ok)logLine("SELF_TEST PASS cycles=%u rtc_resume=%d time_retained=1 post_sleep_wav=1",(unsigned)sleepCycles,resumedFromSleep);
    else logLine("SELF_TEST FAIL cycles=%u post_sleep_wav=0",(unsigned)sleepCycles);
    closeSession(ok?"sleep_self_test_pass":"sleep_self_test_fail");
    sleepTestCompleted=true;sessionFailed=!ok;
  }
  if(sessionFailed)showFault();else pattern(3,3000);
}
void setup() {
  releaseSleepPins();
  cpuPower.begin(getCpuFrequencyMhz(),DAYTIME_CPU_MHZ,ENABLE_DAYTIME_CPU_REDUCTION);
  pinMode(STATUS_LED,OUTPUT);led(false);
  pinMode(41,OUTPUT);digitalWrite(41,HIGH);pinMode(SD_CS,OUTPUT);digitalWrite(SD_CS,HIGH);
  if(Recorder::device.sd){
    SPI.begin(Recorder::device.sck,Recorder::device.miso,Recorder::device.mosi,SD_CS);
    if(V1USB::exportBoot(SD_CS))return;
  }
  V1USB::begin();
  setenv("TZ",NZ_TIMEZONE,1);tzset();
  Resilience::begin();
  // RTC_NOINIT is best-effort on watchdog/software/panic resets; not a power-loss log.
  SDTrace::Breadcrumb prior{};const esp_reset_reason_t reset=esp_reset_reason();
  if(reset!=ESP_RST_POWERON && reset!=ESP_RST_DEEPSLEEP && SDTrace::outstanding(prior)) {
    char trace[192];snprintf(trace,sizeof(trace),"SD_RESET_CONTEXT reset=%s stage=%s offset=%u file_tag=%08lx rtc_best_effort=1",resetReasonName(),SDTrace::name(SDTrace::Stage(prior.stage)),unsigned(prior.offset),(unsigned long)prior.tag);
    Resilience::record(trace);Serial.println(trace);
  }
  SDTrace::mark(SDTrace::IDLE);
  restoreSleepState();
  thisWake=resumedFromSleep?wakePlan:0;
  wakePlan=0;
  if(!resumedFromSleep){deliveryNextEpoch=0;morningSyncPending=false;deliveryAuditWeek=-1;deliveryNoProgress=0;}
  if(!resumedFromSleep){char msg[100];snprintf(msg,sizeof(msg),"BOOT v1.0.19 reset=%d clock_not_yet_verified=1",int(esp_reset_reason()));Resilience::record(msg);}
  if(Recorder::device.wifi){WiFi.persistent(false);WiFi.mode(WIFI_OFF);DayLink::listen();}
  if(!Recorder::device.sd && !Recorder::device.wifi){buildFilters();return;}
  ring=(int16_t*)heap_caps_malloc(PRE*RECORD_RATIO*sizeof(int16_t),MALLOC_CAP_SPIRAM|MALLOC_CAP_8BIT);
  clip=(int16_t*)heap_caps_malloc(CLIP*RECORD_RATIO*sizeof(int16_t),MALLOC_CAP_SPIRAM|MALLOC_CAP_8BIT);
  fatalConfig=!ring || !clip || SITE_LATITUDE< -65 || SITE_LATITUDE>65 || SITE_LONGITUDE< -180 || SITE_LONGITUDE>180 || MAX_CLIP_SECONDS<10;
  EventUpload::writeJob=Writer::perform;
  if(!fatalConfig)EventUpload::begin(backupConfigured());
  buildFilters();delay(1500);
  if(fatalConfig && Serial)Serial.println("CONFIG FAULT: check OPI PSRAM and site settings.");
}
void loop() {
  if(V1USB::exporting()){V1USB::exportLoop();return;}
  // A network driver still shutting down must retain exclusive radio ownership.
  if(EventUpload::busy()){EventUpload::collect(false);if(EventUpload::busy()){delay(20);return;}}
  if((Serial || powerFault || V1USB::active() || V1USB::holdAwake()) && !requestActiveCpu()){showFault();delay(50);return;}
  serviceSerial();
  if(EventUpload::busy())return;
  if(extendedInProgress && Serial && uint32_t(millis()-commandStart)<1000){delay(5);return;}
  // Only an open audio stream selects the microphone. At night readBlock
  // already mirrors the live samples while the recorder is active.
  if(V1USB::active()){
    if(startMic()){
      while(V1USB::active() && readBlock()){
        if(Serial && Serial.available() && Serial.read()=='s')V1USB::status();
      }
      stopMic();led(false);noteUSBActivity();
    }else delay(100);
    return;
  }
  if(!Recorder::device.sd && !Recorder::device.wifi){led(false);delay(25);return;}
  if(fatalConfig){showFault();delay(25);return;}
  if(!clockKnown && !syncClock() && !clockKnown){
    if(usbWorkPending())return;
    // Use the monotonic sample offsets until a real clock is available.
    // Revisit NTP at session boundaries. Never assign a fictitious date.
    time_t limit=time(nullptr)+900;
    bool ok=openSession("offline",0,0);
    if(ok)ok=monitorNight(limit);
    closeSession(ok?"offline_boundary":"error_retry_pending");
    if(!ok)timedWait(30000,true);
    return;
  }
  if(usbWorkPending())return;
  time_t now=time(nullptr),start=0,end=0;
  if(!nightWindow(now,start,end)){if(Serial)Serial.println("FAULT: solar schedule calculation");timedWait(30000,true);return;}
  if(wifiConfigured() && !SLEEP_SELF_TEST && RecorderClock::guardSync(now,start,PRE_NIGHT_WAKE_SECONDS,
                                                  preNightSyncStart,lastSyncEpoch,lastSyncAttemptOK)){
    preNightSyncStart=start;
    const bool synced=syncClock();
    if(synced)noonSyncAttempts=0;
    if(Serial)Serial.printf("PRE_NIGHT_SYNC ok=%d correction_seconds=%.6f\n",synced,synced?syncCorrectionSeconds:0.0);
    return; // recompute the solar schedule after setting the clock
  }
  if(!bootTestDone && (SLEEP_SELF_TEST || now>=start-(time_t)PRE_NIGHT_WAKE_SECONDS)) {
    printSchedule(start,end);
    bool ok=openSession("startup",start,end);
    if(ok) {
      // Preserve the proven initial 32kHz PDM -> raw sampler startup path.
      ok=enterAudible();stopMic();
      if(ok)ok=startupRecording();
    }
    closeSession(ok?"startup_check_complete":"startup_check_failed");
    if(!ok || storageFault){if(Serial)Serial.println("STARTUP FAULT: SD/microphone. Retry in30s.");timedWait(30000,true);return;}
    bootTestDone=true;
    now=time(nullptr);if(!nightWindow(now,start,end)){timedWait(30000,true);return;}
  }
  if(SLEEP_SELF_TEST){runSleepSelfTest(start,end);return;}
  if(now>=start && now<end) {
    bool ok=openSession("night",start,end);
    if(ok)ok=monitorNight(end);
    closeSession(ok?"sunrise":"error_retry_pending");
    if(time(nullptr)>=end && ENABLE_DAY_BULK){
      deliveryWaitForCard=false;deliveryNextEpoch=0;deliveryNoProgress=0;
      if(RecorderClock::needsMorningSync(end,lastMorningBoundary)){
        morningSyncPending=true;lastMorningBoundary=end;
      }
    }
    sessionFailed=!ok || storageFault;
    if(sessionFailed){if(Serial)Serial.println("NIGHT FAULT: restarting session in30s; inspect logs.");timedWait(30000,true);}
    return;
  }
  // Daytime delivery is bounded and idle-only. Clock sync follows sunrise.
  if(ENABLE_DAY_BULK && morningSyncPending && now<start-(time_t)PRE_NIGHT_WAKE_SECONDS){
    morningSyncPending=false;
    // Retain a working dawn association for the immediately following pass.
    // Never carry Wi-Fi into a clock-corrected night or idle sleep.
    bool synced=syncClockForDelivery(true);
    now=time(nullptr);
    bool scheduleOK=nightWindow(now,start,end);
    if(!scheduleOK || now>=start-(time_t)PRE_NIGHT_WAKE_SECONDS-DELIVERY_DRAIN_SECONDS ||
       !canScheduleDayDelivery() || now<deliveryNextEpoch || deferDayForUSB()){
      WiFi.disconnect(true,false);WiFi.mode(WIFI_OFF);
    }
    if(!scheduleOK)return;
    char detail[160];
    snprintf(detail,sizeof(detail),"DAWN_CLOCK ok=%d correction_s=%.6f back_before_sunrise=%d",
             synced,synced?syncCorrectionSeconds:0.0,now>=start && now<end);
    Resilience::record(detail);Serial.println(detail);
    if(now>=start && now<end)return; // preserve real listening time after a backward step
  }
  if(serviceDayDelivery(now,start)){
    if(dayPausedForUSB)return;
    now=time(nullptr);
    if(!nightWindow(now,start,end))return;
  }
  if(usbWorkPending())return;
  // Cold boot's audio test is deferred; normal audio scheduling unchanged.
  if(noonSyncDate!=dateKey(now)){noonSyncDate=dateKey(now);noonSyncAttempts=0;}
  time_t due=(time_t)RecorderClock::attemptAt(now,lastSyncEpoch+syncIntervalSeconds,
    lastAttemptEpoch,lastSyncAttemptOK,noonSyncAttempts,true);
  if(wifiConfigured() && now>=due && now<start-(time_t)PRE_NIGHT_WAKE_SECONDS) {
    if(syncClock())noonSyncAttempts=0;
    else if(noonSyncAttempts<MAX_NOON_SYNC_ATTEMPTS)noonSyncAttempts++;
    now=time(nullptr);if(!nightWindow(now,start,end)){timedWait(30000,true);return;}
  }
  // Re-enter the schedule immediately if an NTP step crossed the start time.
  if(now>=start && now<end)return;
  if(sessionFailed || powerFault)showFault();else pattern(3,3000);
  maybeSleepDaytime(now,start);
  updateDaytimeCpu();
  delay(50);
}


bool postJournalConnected() {
  if(micRunning || WiFi.status()!=WL_CONNECTED || !backupConfigured())return false;
  String body=Resilience::journal(),url=String(BACKUP_BASE_URL)+"/journal";
  char name[64];snprintf(name,sizeof(name),"%012llx_%lu.txt",(unsigned long long)ESP.getEfuseMac(),(unsigned long)Resilience::sequence);
  return Resilience::post(url.c_str(),BACKUP_TOKEN,name,(const uint8_t*)body.c_str(),body.length(),Resilience::fnv((const uint8_t*)body.c_str(),body.length()));
}
bool uploadJournal() {
  if(micRunning || !backupConfigured())return false;
  bool ok=Resilience::connect(WIFI_SSID,WIFI_PASSWORD) && postJournalConnected();
  WiFi.disconnect(true,false);WiFi.mode(WIFI_OFF);return ok;
}

// V1's persisted journal stores at most 191 printable characters per entry.
// A checkpoint never counts as a WAV or activity acknowledgement.
void deliveryCheckpoint(const char *phase){
  const auto &v=DayLink::stats;
  const uint64_t now=DayLink::ms();
  char msg[192];
  snprintf(msg,sizeof(msg),
    "DAY_%s ap=%06x rssi=%ld ch=%d ps=%d wav_ack=%u Bps=%u last_ms=%u err=%u code=%d sent_bytes=%u remain_s=%lu",
    phase,DayLink::apTag(),(long)WiFi.RSSI(),int(WiFi.channel()),int(WiFi.getSleep()),v.wav,
    DayLink::rate(),v.ackMs,v.errors,v.error,v.failedBytes,
    (unsigned long)((v.end>now)?(v.end-now)/1000:0));
  Resilience::record(msg);
  Serial.println(msg);
  DayLink::checkpoint();
  if(!DayLink::interrupted() && WiFi.status()==WL_CONNECTED && DayLink::ms()+1000<v.end)postJournalConnected();
}
void reportDayProgress(){
  if(!DayLink::interrupted() && DayLink::due())deliveryCheckpoint("PROGRESS");
}

bool connectDelivery(time_t deadline){
  if(WiFi.status()==WL_CONNECTED)return true;
  if(time(nullptr)>=deadline || DayLink::ms()>=DayLink::stats.end)return false;
  WiFi.mode(WIFI_STA);
  WiFi.setHostname(Resilience::hostname());
  DayLink::prepareStation();
  WiFi.begin(WIFI_SSID,WIFI_PASSWORD);
  WiFi.setScanMethod(WIFI_FAST_SCAN);
  const uint32_t began=millis();
  while(WiFi.status()!=WL_CONNECTED && uint32_t(millis()-began)<20000 &&
        DayLink::ms()<DayLink::stats.end && time(nullptr)<deadline && !DayLink::interrupted())delay(50);
  return WiFi.status()==WL_CONNECTED;
}

bool runDayDelivery(bool bench,time_t deadline) {
  deliveryLastSent=0;dayPausedForUSB=false;
  if(EventUpload::busy() || micRunning || sdMounted || logFile || !clockKnown || FORCE_WIFI_ONLY || Resilience::latched || !backupConfigured() || !clip || !requestActiveCpu())return false;
  if(time(nullptr)>=deadline)return false;
  bool mounted=SD.begin(SD_CS,SPI,SD_SPI_HZ);
  if(!mounted){SD.end();delay(100);mounted=SD.begin(SD_CS,SPI,SD_SPI_HZ);}
  if(!mounted){
    SD.end();
    // Do not latch a field storage fault or consume the network retry ladder.
    // A manual bench test must never change the automatic delivery schedule.
    if(!bench)deliveryWaitForCard=true;
    const char *msg=bench?"DAY_DELIVERY_MOUNT_FAILED bench=1":
        "DAY_DELIVERY_MOUNT_FAILED bench=0 wait_card=1 retry_wake=0";
    Resilience::record(msg);Serial.println(msg);
    return false;
  }
  sdMounted=true;
  DayLink::begin(deadline);
  DayLink::stats.interrupted=bench?nullptr:interruptDayDelivery;
  const auto savedSleep=WiFi.getSleep();
  const int32_t week=int32_t(time(nullptr)/(7*86400));
  const bool audit=bench || deliveryAuditWeek!=week;
  String clipUrl=String(BACKUP_BASE_URL)+"/clip",journalUrl=String(BACKUP_BASE_URL)+"/journal";
  DayDelivery::Totals totals;
  unsigned sent=0,triggered=0,routine=0,recovered=0;
  bool complete=false;
  // One immediate fresh association per scheduled attempt. A second failure
  // returns to the existing low-power schedule. Never loop on a bad network.
  for(unsigned attempt=0;attempt<2;++attempt){
    totals=DayDelivery::Totals{};
    if(DayLink::interrupted())break;
    if(time(nullptr)>=deadline || DayLink::ms()>=DayLink::stats.end){
      totals.pending=true;totals.stop="cutoff";break;
    }
    const uint64_t began=DayLink::ms();
    const bool reuse=WiFi.status()==WL_CONNECTED;
    const bool online=connectDelivery(deadline);
    char detail[180];
    snprintf(detail,sizeof(detail),"DAY_LINK bench=%d try=%u reuse=%d ms=%lu status=%d reason=%d rssi=%ld ch=%d",
             bench,attempt+1,reuse,(unsigned long)(DayLink::ms()-began),int(WiFi.status()),DayLink::reason(),
             online?(long)WiFi.RSSI():0L,online?int(WiFi.channel()):0);
    Resilience::record(detail);
    if(DayLink::interrupted())break;
    if(online){
      WiFi.setSleep(false); // only for bulk delivery, never while recording
      deliveryCheckpoint(attempt?"REJOIN":"START");
      do {
        totals=DayDelivery::Totals{};
        complete=DayDelivery::scan(clipUrl.c_str(),journalUrl.c_str(),BACKUP_TOKEN,
          (uint8_t*)clip,CLIP*RECORD_RATIO*sizeof(int16_t),deadline,
          bench ? 0 : DAY_DELIVERY_IDLE_SECONDS,bench,audit,totals,reportDayProgress,DayLink::stats.interrupted);
        sent+=totals.sent;triggered+=totals.triggeredSent;
        routine+=totals.routineSent;recovered+=totals.recovered;
      } while(!bench && !complete && totals.pending && !totals.failed && totals.sent
              && !strcmp(totals.stop,"scan_finished") && time(nullptr)<deadline);
    }else{
      totals.pending=true;totals.failed++;totals.stop="wifi_connect_failed";
    }
    if(complete || DayLink::interrupted() || !DeliveryPlan::canRejoin(attempt,totals.stop,
              int64_t(DayLink::stats.end)-int64_t(DayLink::ms())))break;
    char retry[160];
    snprintf(retry,sizeof(retry),"DAY_REJOIN_PENDING stop=%s sent=%u code=%d failed_bytes=%u err=%u reason=%d",
             totals.stop,sent,DayLink::stats.error,DayLink::stats.failedBytes,DayLink::stats.errors,DayLink::reason());
    Resilience::record(retry);
    WiFi.disconnect(true,false);WiFi.mode(WIFI_OFF);
    for(int i=0;i<8 && !DayLink::interrupted();++i)delay(50);
  }
  if(!complete && dayPausedForUSB){
    totals.stop="usb_requested";totals.pending=true;
  }
  if(complete && !bench)deliveryAuditWeek=week;
  totals.sent=sent;totals.triggeredSent=triggered;totals.routineSent=routine;totals.recovered=recovered;
  SD.end();sdMounted=false;
  deliveryLastSent=totals.sent;
  const auto &v=DayLink::stats;
  char msg[290];
  snprintf(msg,sizeof(msg),"DAY_RESULT Bps=%u link_errors=%u code=%d sent_bytes=%u reason=%d rssi=%ld ch=%d elapsed_s=%lu",
           DayLink::rate(),v.errors,v.error,v.failedBytes,DayLink::reason(),
           WiFi.status()==WL_CONNECTED?(long)WiFi.RSSI():0L,
           WiFi.status()==WL_CONNECTED?int(WiFi.channel()):0,(unsigned long)((DayLink::ms()-v.start)/1000));
  Resilience::record(msg);
  snprintf(msg,sizeof(msg),"DAY_DELIVERY_DONE bench=%d complete=%d folders=%u completed=%u sent=%u stop=%s failures=%u pending=%d checked=%u recovered=%u event=%u routine=%u",bench,complete,totals.folders,totals.done,totals.sent,totals.stop,totals.failed,totals.pending,totals.acked,totals.recovered,totals.triggeredSent,totals.routineSent);
  Resilience::record(msg);Serial.println(msg);
  if(!DayLink::interrupted() && time(nullptr)<deadline && WiFi.status()==WL_CONNECTED && DayLink::ms()<v.end)
    postJournalConnected();
  if(!bench && !DayLink::interrupted() && time(nullptr)+5<deadline && DayLink::ms()+5000<v.end)EventUpload::checkConnected();
  WiFi.setSleep(savedSleep);
  WiFi.disconnect(true,false);WiFi.mode(WIFI_OFF);
  DayLink::stats.active=false;
  return complete;
}
// Returns true if a pass ran. Only this function schedules automatic retries.
bool serviceDayDelivery(time_t now,time_t start){
  if(deferDayForUSB()){
    if(WiFi.getMode()!=WIFI_OFF){WiFi.disconnect(true,false);WiFi.mode(WIFI_OFF);}
    return false;
  }
  if(!canScheduleDayDelivery())return false;
  if(deliveryNextEpoch>now+86400)deliveryNextEpoch=0;
  time_t deadline=start-(time_t)PRE_NIGHT_WAKE_SECONDS;
  const time_t cutoff=deadline-DELIVERY_DRAIN_SECONDS;
  if(now<deliveryNextEpoch || now>=cutoff)return false;
  bool complete=runDayDelivery(false,cutoff);
  // Release the dawn association even on an early mount failure.
  if(WiFi.getMode()!=WIFI_OFF){WiFi.disconnect(true,false);WiFi.mode(WIFI_OFF);}
  if(!complete && dayPausedForUSB)return true;
  now=time(nullptr);
  if(deliveryWaitForCard){
    // No new wake for a card that cannot be mounted. Nothing is acknowledged.
    // Zero makes it due again when the next independent boot clears the RAM flag.
    deliveryNoProgress=0;
    deliveryNextEpoch=0;
  }else{
    if(complete || deliveryLastSent)deliveryNoProgress=0;else if(deliveryNoProgress<255)deliveryNoProgress++;
    deliveryNextEpoch=DeliveryPlan::nextAttempt(now,cutoff,complete,deliveryNoProgress);
  }
  if(Serial)Serial.printf("DAY_RETRY complete=%d stalled=%u next_epoch=%lld cutoff_epoch=%lld wait_card=%d\n",
      complete,unsigned(deliveryNoProgress),(long long)deliveryNextEpoch,(long long)cutoff,deliveryWaitForCard);
  return true;
}
void deliveryTest(){
  time_t now=time(nullptr),start=0,end=0;
  if(!clockKnown || !nightWindow(now,start,end) || now>=start-(time_t)PRE_NIGHT_WAKE_SECONDS-DELIVERY_DRAIN_SECONDS){Serial.println("DAY_DELIVERY_TEST_REFUSED: daylight and valid clock required");return;}
  Serial.println("DAY_DELIVERY_TEST_BEGIN bench_only=1 capture_valid=0");
  runDayDelivery(true,min(now+time_t(300),start-(time_t)PRE_NIGHT_WAKE_SECONDS-DELIVERY_DRAIN_SECONDS));
}

void storageSelfTest() {
  if(FORCE_WIFI_ONLY || micRunning || sdMounted || !clip || Resilience::latched || !requestActiveCpu()) {
    Serial.println("TEST_REFUSED: disable FORCE_WIFI_ONLY; requires idle, RAM, healthy/cleared latch");return;
  }
  SDTrace::resetSession();SDTrace::context("storage_test");
  uint8_t header[44]={};memcpy(header,"RIFF",4);memcpy(header+8,"WAVEfmt ",8);
  put32(header+16,16);put16(header+20,1);put16(header+22,1);put32(header+24,RECORD_RATE_HZ);put32(header+28,RECORD_RATE_HZ*2);put16(header+32,2);put16(header+34,16);memcpy(header+36,"data",4);
  static uint8_t internal[8192];bool ok=true;
  for(unsigned pass=0;pass<2 && ok;pass++) {
    uint8_t *data=pass?(uint8_t*)clip:internal;size_t n=pass?CLIP*RECORD_RATIO*sizeof(int16_t):sizeof(internal);
    uint32_t rng=0x12345678;for(size_t i=0;i<n;i++){rng^=rng<<13;rng^=rng>>17;rng^=rng<<5;data[i]=rng&255;}
    put32(header+4,n+36);put32(header+40,n);uint32_t hash=Resilience::fnv(data,n);
    char rel[128];snprintf(rel,sizeof(rel),"/storage_test_%08lx_%u.wav",(unsigned long)esp_random(),pass);
    if(!SDTrace::op(SDTrace::MOUNT,0,[](){return SD.begin(SD_CS,SPI,SD_SPI_HZ);},false,true)){Resilience::fault("test_mount",rel);ok=false;break;}
    ok=Resilience::save(rel,header,data,n,hash);SDTrace::action(SDTrace::UNMOUNT,[](){SD.end();});
    if(ok) {
      if(!SDTrace::op(SDTrace::MOUNT,0,[](){return SD.begin(SD_CS,SPI,SD_SPI_HZ);},false,true)){Resilience::fault("test_remount",rel);ok=false;}
      else ok=Resilience::verifyAfterRemount(data);
      SDTrace::action(SDTrace::UNMOUNT,[](){SD.end();});
    }
  }
  for(unsigned i=1;i<SDTrace::COUNT;i++){const auto &m=SDTrace::session[i];if(m.calls){char trace[256];SDTrace::format(trace,sizeof(trace),"storage_test",SDTrace::Stage(i),m);Serial.println(trace);}}
  Resilience::record(ok?"STORAGE_TEST_PASS internal+PSRAM remount_verified":"STORAGE_TEST_FAIL");
  Serial.println(ok?"STORAGE_TEST_PASS":"STORAGE_TEST_FAIL");
}

void captureTest() {
  if(micRunning || sdMounted || !clockKnown || fatalConfig || !requestActiveCpu()) {
    Serial.println("CAPTURE_TEST_REFUSED: needs idle, valid clock and configuration");return;
  }
  uint32_t before=wifiSent;time_t a=0,b=0;
  lastClipSave=ClipSaveTiming{};
  if(!nightWindow(time(nullptr),a,b))return;
  bool ok=openSession("startup",a,b);
  if(ok){ok=enterAudible();stopMic();if(ok)ok=startupRecording();}
  closeSession(ok?"manual_capture_test":"manual_capture_failed");
  bool acked=wifiSent>before;
  snprintf(latestTestSummary,sizeof(latestTestSummary),
    "TEST %s | Audio: %.2f s | SD: %s (%.2f s) | WiFi connect: %.2f s | WiFi upload: %.2f s | Total save: %.2f s | Receiver: %s",
    ok && (acked || lastClipSave.sdOK)?"PASS":"FAIL",lastClipSave.audioSeconds,
    lastClipSave.sdAttempted?(lastClipSave.sdOK?"verified":"failed"):"skipped",double(lastClipSave.sdUs)/1e6,
    double(lastClipSave.wifiConnectUs)/1e6,double(lastClipSave.wifiUploadUs)/1e6,double(lastClipSave.totalUs)/1e6,acked?"ACK":"NO ACK");
  Serial.println(latestTestSummary);
  Serial.printf("CAPTURE_TEST capture_path_ok=%d wifi_ack=%d (verified SD or ACK required)\n",ok,acked);
}

void fullStackTest() {
  if(micRunning || sdMounted || !clockKnown || fatalConfig || FORCE_WIFI_ONLY || Resilience::latched || !requestActiveCpu()) {
    Serial.println("FULLSTACK_REFUSED: requires idle, clock, configured SD, healthy latch and active CPU");return;
  }
  lastClipSave=ClipSaveTiming{};
  const time_t begin=time(nullptr),end=begin+90;
  Serial.println("FULLSTACK_BEGIN seconds=90 production_monitor_loop=1 test_folder=bench");
  bool ok=openSession("bench",begin,end);
  if(ok){ok=enterAudible();stopMic();if(ok)ok=monitorNight(end);}
  closeSession(ok?"fullstack_complete":"fullstack_failed");
  bool passed=ok && !Resilience::latched && !storageFault && lastClipSave.sdOK && periodicClips>0 && EventUpload::workerHandle && !gapNumber && captureErrors==0;
  Serial.printf("FULLSTACK_DONE pass=%d periodic=%u events=%u samples=%llu capture_errors=%u conversion_over_budget=%u completed_gap_seconds=%.6f last_gap_seconds=%.6f last_sd_seconds=%.6f sd_latched=%d wait_count=%u wait_samples=%llu retriggers=%u cap_pauses=%u folder=%s\n",passed,unsigned(periodicClips),unsigned(eventClips),(unsigned long long)totalSamples,unsigned(captureErrors),unsigned(overBudget),double(gapTotalUs)/1e6,double(lastCompletedGapUs)/1e6,double(lastClipSave.sdUs)/1e6,Resilience::latched,unsigned(waitCount),(unsigned long long)waitSamples,unsigned(waitRetriggers),unsigned(capPauses),folder);
  printStatus();
}
