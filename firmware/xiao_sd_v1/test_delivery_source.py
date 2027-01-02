"""Source invariants for the daytime delivery candidate; not hardware testing."""
from pathlib import Path
import re

p=Path(__file__).resolve().parent
f=p/'xiao_bat_overnight'
s=(f/'xiao_bat_overnight.ino').read_text(encoding='utf-8-sig')
q=(f/'DayDelivery.h').read_text(encoding='utf-8-sig')
h=(f/'ResilientStorage.h').read_text(encoding='utf-8-sig')
assert 'ENABLE_DAY_BULK = true' in s and 'WIFI_BACKUP_HEALTHY_SD = false' in s and 'ENABLE_WIFI_ACTIVITY_NOTICES = false' in s
assert 'morningSyncPending=false;' in s and 'RecorderClock::needsMorningSync(end,lastMorningBoundary)' in s
assert 'if(RecorderClock::needsMorningSync' in s and 'DAWN_RESUME' in s
assert 'RecorderClock::guardSync' in s and 'DeliveryPlan::nextAttempt' in s
assert 'const time_t cutoff=deadline-DELIVERY_DRAIN_SECONDS;' in s and 'now>=cutoff' in s
assert 'deliveryNoProgress>=3' not in s and 'if(syncClock())noonSyncAttempts=0;' in s
deliver=s[s.index('bool runDayDelivery(bool bench,time_t deadline) {'):s.index('void deliveryTest(){')]
assert 'uploadJournal()' not in deliver and 'time(nullptr)<deadline && WiFi.status()==WL_CONNECTED' in deliver
assert 'postJournalConnected()' in deliver and 'DeliveryPlan::canRejoin(' in deliver
assert 'DayLink::begin(deadline)' in deliver and 'DayLink::stats.active=false' in deliver
assert deliver.index('deliveryCheckpoint(attempt?')<deliver.index('DayDelivery::scan(')
assert 'reportDayProgress' in deliver and 'if(!abort && progress && time(nullptr)<deadline){' in q and 'progress();' in q
assert 'WiFi.setSleep(false)' in deliver and 'WiFi.setSleep(savedSleep)' in deliver
assert 'syncClockForDelivery(true)' in s and 'syncClockForDelivery(false)' in s
link=(f/'DayLink.h').read_text()
assert link.index('WIFI_ALL_CHANNEL_SCAN')<link.index('WIFI_CONNECT_AP_BY_SIGNAL')
assert s.count('DayLink::prepareStation();')==2 and 'DayLink::apTag()' in s
assert 'DayLink::stats.active' in h and 'DayLink::post(' in h
assert 'XiaoSD-1.0.18' in (f/'DayLink.h').read_text()
assert 'XiaoSD-1.0.18' in h and 'Xiao SD v1.0.18 STATUS' in s
assert 'now<start-(time_t)PRE_NIGHT_WAKE_SECONDS' in s and 'DeliveryPlan::retrySeconds(0)' in s and 'DeliveryPlan::retrySeconds(255)' in s
assert 'RecorderSleep::wakeAt(now,start,due,retry,' in s
assert 'if(c==\'u\')deliveryTest();' in s and 'runDayDelivery(true,' in s
assert 'DayDelivery::writeMeta(path,deliveryMeta)' in s
assert '!ok || WIFI_BACKUP_HEALTHY_SD' in s
assert 'verifyClipAfterRemount((const uint8_t*)clip)' in s
assert 'Resilience::post(clipUrl' in q and 'DAY_DELIVERY NO_ACK' in q and q.index('Resilience::post(clipUrl')<q.index('atomicText(ack,receipt)',q.index('inline bool scan('))
assert 'reconcile(dir,bench,deadline' in q and 'deliveryAuditWeek!=week' in s
assert 'night_' in q and 'startup_' in q and 'bench_' in q
assert 'meta.valid=0' in q and 'meta.hash!=disk.hash' in q and 'suffix(f->d_name,".wav")' in q
assert 'sampleRate==192000' in h and 'String(sampleRate)' in h
assert 'ACTIVITY_V1 device_id=' in q and 'start_utc_us=' in q
b=p.parent/'XiaoSD_v1.0.8'/'xiao_bat_overnight'/'xiao_bat_overnight.ino'
if b.exists():
    old=b.read_text(encoding='utf-8-sig')
    for start,end in [('bool startMic(', 'void remember('),('bool calibrate(', 'bool startupRecording(')]:
        body=lambda t:t[t.index(start):t.index(end,t.index(start)+len(start))]
        assert body(old)==body(s),start
    for name in ['PERIODIC_SECONDS','PERIODIC_CLIP_SECONDS','MAX_CLIP_SECONDS','POST_EVENT_SECONDS','TRIGGER_RMS_MULTIPLIER','MIN_TRIGGER_RMS','RECORD_RATE_HZ','PCM_SAMPLE_RATE_HZ','SD_SPI_HZ']:
        get=lambda t:re.search(r'\b'+name+r'\s*=\s*([^;]+);',t).group(1)
        assert get(s)==get(old),name
assert 'time_t deadline=start-(time_t)PRE_NIGHT_WAKE_SECONDS;' in s
assert 'DAY_DELIVERY_SLICE_SECONDS' not in s and 'DAY_DELIVERY_IDLE_SECONDS = 1800' in s
assert 'bench ? 0 : DAY_DELIVERY_IDLE_SECONDS' in s and 'now+time_t(300)' in s
assert 'files.receiptHint(leaf)' in q and 'clean && !expired() && verified(dir)' in q and 'reconcile(dir,bench,deadline,t.acked,lastProgress,&request)' in q
assert 'lastProgress=esp_timer_get_time();' in q and 't.stop="no_progress"' in q
assert 't.stop="cutoff"' in q
assert 'totals.pending && !totals.failed && totals.sent' in s and 'time(nullptr)<deadline);' in s
ev=(f/'EventUpload.h').read_text(encoding='utf8')
assert 'PRIORITISE_PULSEMIX = false' in s and 'REMOTE_DELIVERY_CONTROL = true' in s
assert 'DayLink::request(' in ev and 'DayLink::prepareStation();' in ev and 'DayLink::stats' not in ev
assert 'EventUpload::offer(' in s and 'EventUpload::drain(false,true)' in s
assert 'EventUpload::busy()' in deliver and s.index('EventUpload::status();')<s.index('V1_TIMING')
assert 'if(micRunning || EventUpload::busy())return;' in s and 'while(!EventUpload::busy() && Serial.available())' in s
assert 'EventUpload::captureError();' in s and 'DayDelivery::commitEventReceipt(' in ev
assert 'static bool deliveryWaitForCard=false;' in s and 'RTC_DATA_ATTR bool deliveryWaitForCard' not in s
assert 'deliveryWaitForCard=false;deliveryNextEpoch=0;deliveryNoProgress=0;' in s
assert 'time_t retry=deliveryWakeEpoch();' in s and 'if(serviceDayDelivery(now,start))' in s
assert 'wait_card=%d' in s and 'if(!bench)deliveryWaitForCard=true;' in s
assert 'DAY_DELIVERY_MOUNT_FAILED retry_pending=1' not in s
assert 'V1USB::holdAwake()' in s[s.index("void updateDaytimeCpu()"):s.index("void led(")]
assert 'V1USB::holdAwake()' in s[s.index("bool sleepUntil(time_t wake,bool forceForTest) {"):s.index("bool canScheduleDayDelivery(){")]
assert 'V1USB::holdAwake()' in s[s.index("void maybeSleepDaytime("):s.index("void runSleepSelfTest(")]
assert 'if(lastSyncAttemptOK && Serial && !V1USB::active())printStatus();' in s
assert 'DayLink::stats.interrupted=bench?nullptr:interruptDayDelivery;' in s
assert 'interrupted())?UINT64_MAX:ms()' in link and 't.stop="usb_requested"' in q
print('V1.0.18 source invariants PASS (not hardware or transport qualification)')
