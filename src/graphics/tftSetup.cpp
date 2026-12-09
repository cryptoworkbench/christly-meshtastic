#if HAS_TFT

#include "SPILock.h"
#include <algorithm>
#include "sleep.h"

#include "api/PacketAPI.h"
#include "comms/BtShare.h"
#include "comms/PacketClient.h"
#include "comms/PacketServer.h"
#include "graphics/DeviceScreen.h"
#include "graphics/driver/DisplayDriverConfig.h"
#if HAS_MUI_MIRROR
#include "NodeDB.h"
#include "graphics/DisplayMirror.h"
#include "graphics/ScreenMirror.h"
#include "input/InputBroker.h"
#include "lvgl.h"
#endif
#include "util/ISpiLock.h"
#ifdef VIEW_320x240
#include "generated/ui_320x240/screens.h"
#include "generated/ui_320x240/fonts.h"
#include "graphics/view/TFT/BootSubtitle.h"
#endif

#ifdef ARCH_PORTDUINO
#include "PortduinoGlue.h"
#endif

#if defined(ARCH_PORTDUINO) || !defined(HAS_FREE_RTOS)
#include <thread>
#endif
#if !MESHTASTIC_EXCLUDE_EXTERNALNOTIFICATION
#include "modules/ExternalNotificationModule.h"
#endif
#include "UptimeClock.h"
#include "concurrency/OSThread.h"
#include "gps/PhoneTime.h"
#include "gps/RTC.h"
#include "main.h"
#include "mesh/MeshService.h"
#include "mesh/NodeDB.h"
#include "modules/PositionModule.h"
#if !MESHTASTIC_EXCLUDE_GPS
#include "gps/GPS.h"
#endif

#ifdef SENSECAP_INDICATOR
#include "input/I2CKeyboardScanner.h"
#include "mesh/IndicatorSerial.h"
#include "mesh/comms/I2CProxy.h"
#include "storage/RemoteStorage.h"

// Serves the UI storage (map tiles, key backups) from the SD card behind the
// RP2040, chunk-wise over the interdevice link.
//
// Retry policy: a lost frame (timeout) and a co-processor busy with card
// maintenance (FILE_BUSY) are transient, so they are retried; a request the
// co-processor refused (nack) or answered definitively (missing file, IO
// error) is not. Correlation ids make retrying safe, a late response to the
// first attempt is dropped as stale.
class IndicatorRemoteFS : public IRemoteFS
{
    // A lost frame is retried a couple of times. A co-processor busy with
    // card maintenance is a different story: mounting a card takes seconds,
    // and the free space scan of a large card walks its whole FAT, so wait
    // that out rather than reporting a missing tile.
    static const int LINK_ATTEMPTS = 3;
    static const int BUSY_ATTEMPTS = 20;
    // card state is answered from a cache, so it is only ever busy across a
    // mount: a much shorter wait than a file operation has to sit out
    static const int INFO_BUSY_ATTEMPTS = 10;
    static const uint32_t BUSY_BACKOFF_MS = 250;

    // Both budgets are separate and only ever count down: a co-processor that
    // stays busy must not be able to keep a caller here for ever. This runs on
    // the UI task, an unbounded wait is a frozen screen.
    struct Budget {
        int attempts = LINK_ATTEMPTS;
        int busy = BUSY_ATTEMPTS;
    };

    // Returns true when the request should be sent again. `answered` is
    // false when the link itself failed (timeout), true when the
    // co-processor replied.
    static bool retryable(bool answered, meshtastic_FileStatus status, Budget &budget)
    {
        if (!answered) {
            if (--budget.attempts <= 0)
                return false;
            return !sensecapIndicator->last_request_nacked(); // refused, not lost
        }
        if (status == meshtastic_FileStatus_FILE_BUSY) {
            if (--budget.busy <= 0)
                return false;
            delay(BUSY_BACKOFF_MS);
            return true;
        }
        return false;
    }

  public:
    IndicatorRemoteFS() : result(meshtastic_FileTransfer_init_zero), listing(meshtastic_DirectoryListing_init_zero) {}

    bool readChunk(const char *path, uint32_t offset, uint8_t *buf, uint32_t len, uint32_t *bytesRead,
                   uint32_t *fileSize) override
    {
        if (!sensecapIndicator)
            return false;
        Budget budget;
        do {
            memset(&result, 0, sizeof(result));
            bool answered = sensecapIndicator->file_read(path, offset, len, &result);
            if (answered && result.status == meshtastic_FileStatus_FILE_OK) {
                uint32_t n = result.filedata.size;
                if (n > len)
                    n = len;
                memcpy(buf, result.filedata.bytes, n);
                *bytesRead = n;
                // lv_fs positions are 32 bit, map tiles never come close
                *fileSize = (uint32_t)result.file_size;
                return true;
            }
            if (!retryable(answered, result.status, budget))
                return false;
        } while (true);
    }

    bool writeChunk(const char *path, uint32_t offset, const uint8_t *buf, uint32_t len, bool create) override
    {
        if (!sensecapIndicator)
            return false;
        Budget budget;
        bool retried = false;
        do {
            memset(&result, 0, sizeof(result));
            bool answered = sensecapIndicator->file_write(path, offset, buf, len, create, &result);
            if (answered) {
                if (result.status == meshtastic_FileStatus_FILE_OK)
                    return true;
                // An append whose first attempt landed but whose response was
                // lost is refused as an offset conflict, and the file already
                // holds this chunk: that is the outcome we wanted
                if (retried && !create && result.status == meshtastic_FileStatus_FILE_OFFSET_CONFLICT &&
                    result.file_size == (uint64_t)offset + len)
                    return true;
            }
            if (!retryable(answered, result.status, budget))
                return false;
            retried = true;
        } while (true);
    }

    bool sdInfo(RemoteSdInfo &info) override
    {
        if (!sensecapIndicator)
            return false;
        meshtastic_SdCardInfo sdState = meshtastic_SdCardInfo_init_zero;
        // A mount takes up to two seconds. Waiting it out here is worth it (an
        // empty slot reported once sticks in the UI), but this runs on the UI
        // task, so the wait is bounded well below what a user would call a
        // hang, and a card that stays busy longer is simply asked again later.
        Budget budget;
        budget.busy = INFO_BUSY_ATTEMPTS; // a mount, not a whole FAT scan
        while (true) {
            sdState = meshtastic_SdCardInfo_init_zero;
            bool answered = sensecapIndicator->sd_info(&sdState);
            if (answered && !sdState.busy)
                break;
            meshtastic_FileStatus status = answered ? meshtastic_FileStatus_FILE_BUSY : meshtastic_FileStatus_FILE_UNSPECIFIED;
            if (!retryable(answered, status, budget))
                return false;
        }
        info.present = sdState.present;
        info.cardType = (uint8_t)sdState.card_type;
        info.fatType = (uint8_t)sdState.fat_type;
        info.cardSize = sdState.card_size;
        info.usedBytes = sdState.used_bytes;
        info.freeBytes = sdState.free_bytes;
        info.statsValid = sdState.stats_valid;
        info.unformatted = sdState.unformatted;
        return true;
    }

    bool sdEject(void) override { return sdCommand(meshtastic_SdCommand_SD_EJECT); }
    bool sdMount(void) override { return sdCommand(meshtastic_SdCommand_SD_MOUNT); }
    bool sdFormat(void) override
    {
        // wiping the card takes seconds; the co-processor answers right away
        // and mounts the fresh filesystem afterwards
        return sdCommand(meshtastic_SdCommand_SD_FORMAT);
    }

    bool remove(const char *path) override
    {
        if (!sensecapIndicator)
            return false;
        Budget budget;
        do {
            memset(&result, 0, sizeof(result));
            bool answered = sensecapIndicator->file_remove(path, &result);
            // delete is idempotent on the co-processor: a file that is
            // already gone reports OK, so a retry after a lost response does
            // not have to be guessed at here
            if (answered && result.status == meshtastic_FileStatus_FILE_OK)
                return true;
            if (!retryable(answered, result.status, budget))
                return false;
        } while (true);
    }

    bool listDir(const char *path, std::set<std::string> &entries) override
    {
        if (!sensecapIndicator)
            return false;
        uint32_t offset = 0;
        while (true) {
            bool got_page = false;
            Budget budget;
            while (!got_page) {
                memset(&listing, 0, sizeof(listing));
                bool answered = sensecapIndicator->list_directory(path, offset, &listing);
                if (answered && listing.status == meshtastic_FileStatus_FILE_OK)
                    got_page = true;
                else if (!retryable(answered, listing.status, budget))
                    return false;
            }
            if (!got_page)
                return false;
            for (pb_size_t i = 0; i < listing.filenames_count; i++)
                entries.insert(listing.filenames[i]);
            offset += listing.filenames_count;
            if (listing.filenames_count == 0 || offset >= listing.total_count)
                break;
        }
        return true;
    }

  private:
    bool sdCommand(meshtastic_SdCommand command)
    {
        if (!sensecapIndicator)
            return false;
        meshtastic_SdCardInfo state = meshtastic_SdCardInfo_init_zero;
        return sensecapIndicator->sd_command(command, &state);
    }

    // Several KB each, kept off the UI task stack. All file operations
    // originate from the single UI task.
    meshtastic_FileTransfer result;
    meshtastic_DirectoryListing listing;
};
#endif

DeviceScreen *deviceScreen = nullptr;

// timer alarm of the UI (a weak function there): play the message ringtone
void timerAlarmSound(void)
{
#if !MESHTASTIC_EXCLUDE_EXTERNALNOTIFICATION
    if (externalNotificationModule)
        externalNotificationModule->requestRingtone();
#endif
}

// the piano of the UI (a weak function there): strike a note of hz Hz on the speaker
void pianoNote(uint16_t hz)
{
#ifdef HAS_I2S
    if (audioThread)
        audioThread->pianoStrike(hz);
#endif
}

// sets the clock from the main thread to a time entered in the UI (date & time settings); a time
// entered by hand always wins over the current one, also when the phone set it shortly before
class ClockSetter : public concurrency::OSThread
{
  public:
    ClockSetter() : OSThread("ClockSetter") {}

    void request(uint32_t utc)
    {
        pending = utc;
        setIntervalFromNow(0);
    }

  protected:
    int32_t runOnce() override
    {
        uint32_t utc = pending;
        if (utc) {
            pending = 0;
            struct timeval tv = {.tv_sec = (time_t)utc, .tv_usec = 0};
            if (perhapsSetRTC(RTCQualityNTP, &tv, true) == RTCSetResultSuccess)
                LOG_INFO("Time set from the UI: %u", utc);
            else
                LOG_WARN("Time %u from the UI not accepted", utc);
        }
        return INT32_MAX;
    }

  private:
    volatile uint32_t pending = 0;
};

static ClockSetter *clockSetter = nullptr;

// date & time setting of the UI (a weak function there)
void setClockTime(uint32_t utc)
{
    if (clockSetter)
        clockSetter->request(utc);
}

// the phone's time for the time sync in the UI's settings (a weak function there): our own time in
// *ourUtc (0 while it isn't set at all), and 0 without a phone connected over Bluetooth, 1 while it
// hasn't sent its time yet, 2 with its time now in *utc, its time zone in tzdef ("" if it wrote none)
// and *seq raised by each new time from it
int getPhoneTime(uint32_t *ourUtc, uint32_t *utc, char *tzdef, size_t tzdefSize, uint32_t *seq)
{
    *ourUtc = getValidTime(RTCQualityDevice);
#if defined(ARCH_PORTDUINO)
    bool connected = service && service->externalClients > 0; // the simulator's app connects over TCP
#elif defined(ARCH_ESP32) && !defined(CONFIG_IDF_TARGET_ESP32S2) && !MESHTASTIC_EXCLUDE_BLUETOOTH
    bool connected = nimbleBluetooth && nimbleBluetooth->isConnected();
#else
    bool connected = false;
#endif
    if (!connected)
        return 0;
    return PhoneTime::get(utc, tzdef, tzdefSize, seq) ? 2 : 1;
}

// the phone's location for the location sync in the UI's settings (a weak function there): our own
// location in *ourLat, *ourLon (both 0 without one), and 0 without a phone connected over Bluetooth, 1
// while it hasn't sent its location yet, 2 with its last location in *lat, *lon, *alt and *seq raised
// by each new location from it
int getPhoneLocation(int32_t *ourLat, int32_t *ourLon, int32_t *lat, int32_t *lon, int32_t *alt, uint32_t *seq)
{
    *ourLat = localPosition.latitude_i;
    *ourLon = localPosition.longitude_i;
    uint32_t ourUtc, utc, timeSeq;
    char tzdef[2];
    if (getPhoneTime(&ourUtc, &utc, tzdef, sizeof(tzdef), &timeSeq) == 0) // no phone connected
        return 0;
    meshtastic_Position p;
    if (!PhoneTime::getPosition(&p, seq))
        return 1;
    *lat = p.latitude_i;
    *lon = p.longitude_i;
    *alt = p.altitude;
    return 2;
}

// takes the phone's last location from the main thread when the UI asks: as our position like the
// phone's position packets in stock firmware, or as the fixed position (like the app sets it) while
// the position is fixed
class PhoneLocationSetter : public concurrency::OSThread
{
  public:
    PhoneLocationSetter() : OSThread("PhoneLocationSetter") {}

    void request(void)
    {
        pending = true;
        setIntervalFromNow(0);
    }

  protected:
    int32_t runOnce() override
    {
        meshtastic_Position p;
        uint32_t seq;
        if (!pending || !PhoneTime::getPosition(&p, &seq))
            return INT32_MAX;
        pending = false;
        LOG_INFO("Location from the phone taken in the UI: %d %d", p.latitude_i, p.longitude_i);
        if (config.position.fixed_position) {
            // as AdminModule's set_fixed_position does
            nodeDB->updatePosition(nodeDB->getNodeNum(), p, RX_SRC_LOCAL);
            nodeDB->setLocalPosition(p);
            nodeDB->saveToDisk(SEGMENT_NODEDATABASE);
            if (positionModule)
                positionModule->sendOurPosition();
        } else {
            nodeDB->setLocalPosition(p);
            nodeDB->updatePosition(nodeDB->getNodeNum(), p, RX_SRC_LOCAL);
        }
        return INT32_MAX;
    }

  private:
    volatile bool pending = false;
};

static PhoneLocationSetter *phoneLocationSetter = nullptr;

// location sync of the UI (a weak function there)
void setPhoneLocation(void)
{
    if (phoneLocationSetter)
        phoneLocationSetter->request();
}

// our position for the GPS logger of the UI (a weak function there): false without a fix
bool getGpsFix(int32_t *lat, int32_t *lon, int32_t *alt, uint32_t *time, uint32_t *sats)
{
    meshtastic_Position p = localPosition;
#ifdef ARCH_PORTDUINO
    // to try the logger in the simulator: WSHTF_FAKE_GPS=lat,lon walks around that place
    static const char *fake = getenv("WSHTF_FAKE_GPS");
    double lat0, lon0;
    if (fake && p.latitude_i == 0 && p.longitude_i == 0 && sscanf(fake, "%lf,%lf", &lat0, &lon0) == 2) {
        double a = millis() / 1000 * 0.004;
        p.latitude_i = (lat0 + 0.006 * sin(a) + 0.002 * sin(5 * a)) * 1e7;
        p.longitude_i = (lon0 + 0.01 * cos(a)) * 1e7;
        p.altitude = 10;
        p.time = getTime() > 1000000 ? getTime() : millis() / 1000;
        p.sats_in_view = 9;
    }
#endif
    if (p.latitude_i == 0 && p.longitude_i == 0)
        return false;
    *lat = p.latitude_i;
    *lon = p.longitude_i;
    *alt = p.altitude;
    *time = p.timestamp ? p.timestamp : p.time;
    *sats = p.sats_in_view;
    return true;
}

// sets the GPS update interval from the main thread while the GPS logger of the UI logs, and back to
// the configured one afterwards (only in memory: the saved configuration stays as it is)
class GpsIntervalSetter : public concurrency::OSThread
{
  public:
    GpsIntervalSetter() : OSThread("GpsIntervalSetter") {}

    void request(uint32_t secs)
    {
        pending = secs;
        setIntervalFromNow(0);
    }

  protected:
    int32_t runOnce() override
    {
        uint32_t secs = pending;
        if (secs == UINT32_MAX)
            return INT32_MAX;
        pending = UINT32_MAX;
        if (secs) {
            if (!overridden || config.position.gps_update_interval != ours)
                configured = config.position.gps_update_interval;
            overridden = true;
            ours = config.position.gps_update_interval = secs;
        } else if (overridden) {
            overridden = false;
            // unless it was changed in the settings meanwhile
            if (config.position.gps_update_interval == ours)
                config.position.gps_update_interval = configured;
        } else {
            return INT32_MAX;
        }
        LOG_INFO("GPS update interval %us for the GPS logger", config.position.gps_update_interval);
#if !MESHTASTIC_EXCLUDE_GPS
        // start a fix now instead of after the old interval
        if (gps && config.position.gps_mode == meshtastic_Config_PositionConfig_GpsMode_ENABLED &&
            !config.position.fixed_position)
            gps->enable();
#endif
        return INT32_MAX;
    }

  private:
    volatile uint32_t pending = UINT32_MAX;
    bool overridden = false;
    uint32_t configured = 0;
    uint32_t ours = 0;
};

static GpsIntervalSetter *gpsIntervalSetter = nullptr;

#ifdef ARCH_ESP32
// the WUI of the UI makes its own WiFi hotspot, which doesn't fit into the internal RAM next to Bluetooth:
// Bluetooth goes off first, until the restart that closing the WUI does; on the main task, as NimBLE's
// deinit wants
class WuiBluetoothOff : public concurrency::OSThread
{
  public:
    WuiBluetoothOff() : OSThread("WuiBluetoothOff") {}

    void request(void)
    {
        if (state == 0) {
            state = 1;
            setIntervalFromNow(0);
        }
    }
    bool done(void) const { return state == 2; }

  protected:
    int32_t runOnce() override
    {
        if (state == 1) {
            LOG_INFO("Bluetooth off for the WUI until the restart");
            esp32BluetoothOffUntilReboot();
            state = 2;
        }
        return INT32_MAX;
    }

  private:
    volatile int state = 0; // 0 nothing asked, 1 asked, 2 done
};

static WuiBluetoothOff *wuiBluetoothOff = nullptr;

// the WUI (weak functions there): asks for Bluetooth off the first time, true once it is
bool wuiBluetoothOffDone(void)
{
    if (!wuiBluetoothOff)
        return false;
    wuiBluetoothOff->request();
    return wuiBluetoothOff->done();
}

// the WUI closed after Bluetooth went off: the restart that brings it back
void wuiRestart(void)
{
    LOG_INFO("WUI closed: restart");
    rebootAtMsec = Time::timerEndsAtMillis(500);
}
#endif

// GPS logger of the UI (a weak function there): 0 is back to the configured interval
void setGpsUpdateInterval(uint32_t secs)
{
    if (gpsIntervalSetter)
        gpsIntervalSetter->request(secs);
}

#ifndef TFT_TASK_STACK_SIZE
#define TFT_TASK_STACK_SIZE 16384
#endif

#ifdef ARCH_ESP32
// Get notified when the system is entering light sleep
static CallbackObserver<DeviceScreen, void *> *tftSleepObserver = nullptr;
static CallbackObserver<DeviceScreen, esp_sleep_wakeup_cause_t> *endSleepObserver = nullptr;
#endif

/**
 * Lends spiLock to device-ui so it can guard its own bus traffic.
 *
 * This used to be a coarse hold around the whole UI cycle in tft_task_handler(). On
 * boards where the TFT, SD card and LoRa radio share one SPI bus (T-Deck), that blocked
 * every radio operation on the main loop for an entire render+flush - tens to hundreds
 * of milliseconds while the UI animates, felt as mesh RX/TX latency. Most of that time
 * is LVGL timer work and rendering into the draw buffer, which touches no SPI at all.
 *
 * device-ui now takes the lock only around real transfers, so the bus is free during the
 * CPU-only majority of a redraw.
 *
 * Reentrant because ISpiLock requires it: device-ui guards at method granularity, so a
 * caller that already holds the bus can reach another guarded method, while spiLock is a
 * plain binary semaphore that would self-deadlock on the second take. Track the owning
 * thread and only touch the underlying lock on the outermost acquire.
 *
 * Only the owner writes owner/depth, and only while holding the lock, so no additional
 * synchronization is needed: a thread that does not own it either reads some other
 * thread's id or the unowned sentinel, and in both cases correctly goes on to block.
 */
class ReentrantSpiLock : public ISpiLock
{
  public:
    void lock(void) override
    {
        ThreadId self = currentThread();
        if (depth && owner == self) {
            depth++;
            return;
        }
        spiLock->lock();
        owner = self;
        depth = 1;
    }

    bool lock(uint32_t timeout) override
    {
        ThreadId self = currentThread();
        if (depth && owner == self) {
            depth++;
            return true;
        }
        // A timed-out take holds nothing: claiming ownership anyway would let this thread's next
        // lock() skip the real acquire, and its unlock() release a bus it never held.
        if (!spiLock->lock(timeout))
            return false;
        owner = self;
        depth = 1;
        return true;
    }

    void unlock(void) override
    {
        if (--depth == 0) {
            owner = ThreadId();
            spiLock->unlock();
        }
    }

  private:
    // Portduino builds have no FreeRTOS, but device-ui runs there too, so the
    // reentrancy has to be portable rather than an ESP32-only path.
#ifdef HAS_FREE_RTOS
    using ThreadId = TaskHandle_t;
    static ThreadId currentThread(void) { return xTaskGetCurrentTaskHandle(); }
#else
    using ThreadId = std::thread::id;
    static ThreadId currentThread(void) { return std::this_thread::get_id(); }
#endif

    ThreadId owner = ThreadId();
    uint32_t depth = 0;
};

static ReentrantSpiLock reentrantSpiLock;

#if HAS_MUI_MIRROR
namespace graphics
{
// MUI builds have no BaseUI `screen`, so the logical (rotated) geometry comes from LVGL.
bool muiDisplayInfo(uint16_t &width, uint16_t &height, bool &hasTouch)
{
    if (config.display.displaymode != meshtastic_Config_DisplayConfig_DisplayMode_COLOR)
        return false;
    lv_display_t *disp = lv_display_get_default();
    if (!disp)
        return false;
    width = (uint16_t)lv_display_get_horizontal_resolution(disp);
    height = (uint16_t)lv_display_get_vertical_resolution(disp);
#if HAS_TOUCHSCREEN
    hasTouch = true;
#else
    hasTouch = false;
#endif
    return width > 0 && height > 0;
}

// Broker and LVGL key codes disagree (LEFT/RIGHT are swapped), so map by name.
bool muiInjectInputEvent(uint32_t eventCode, uint32_t kbChar, uint32_t touchX, uint32_t touchY)
{
    if (config.display.displaymode != meshtastic_Config_DisplayConfig_DisplayMode_COLOR)
        return false;

    // arrows go in as D-pad keys; device-ui's input policy decides focus traversal per context
    switch (eventCode) {
    case INPUT_BROKER_UP:
        DisplayMirror::injectKey(LV_KEY_UP);
        break;
    case INPUT_BROKER_DOWN:
        DisplayMirror::injectKey(LV_KEY_DOWN);
        break;
    case INPUT_BROKER_LEFT:
        DisplayMirror::injectKey(LV_KEY_LEFT);
        break;
    case INPUT_BROKER_RIGHT:
        DisplayMirror::injectKey(LV_KEY_RIGHT);
        break;
    case INPUT_BROKER_SELECT:
        // with coordinates this is a touch long-press, as the physical touch driver emits it
        if (touchX || touchY)
            DisplayMirror::injectLongPress(touchX, touchY);
        else
            DisplayMirror::injectKey(LV_KEY_ENTER);
        break;
    case INPUT_BROKER_SELECT_LONG:
        DisplayMirror::injectLongPressKey(LV_KEY_ENTER);
        break;
    case INPUT_BROKER_USER_PRESS:
        DisplayMirror::injectTouch(touchX, touchY);
        break;
    case INPUT_BROKER_BACK:
    case INPUT_BROKER_CANCEL:
        DisplayMirror::injectKey(LV_KEY_ESC);
        break;
    default:
        if (kbChar)
            DisplayMirror::injectKey(kbChar);
        else
            return false;
        break;
    }
    return true;
}
} // namespace graphics
#endif

// Replace the stock boot screen texts (URL and firmware version) with our own title and subtitle
static void customizeBootScreen(void)
{
#ifdef VIEW_320x240
    lv_label_set_text(objects.meshtastic_url, "WSHTF");
    lv_obj_set_y(objects.meshtastic_url, -55); // leave room for a wrapped subtitle below

    lv_label_set_long_mode(objects.firmware_label, LV_LABEL_LONG_WRAP);
    lv_obj_set_width(objects.firmware_label, LV_PCT(95));
    lv_obj_set_style_text_align(objects.firmware_label, LV_TEXT_ALIGN_CENTER, LV_PART_MAIN | LV_STATE_DEFAULT);
    lv_label_set_text(objects.firmware_label, bootSubtitle());

    // the subtitle grows upwards: a long one gets a smaller font, the title goes up with it and when
    // there's no room left below the logo, the logo too
    lv_obj_update_layout(objects.firmware_label);
    int32_t lineHeight = lv_font_get_line_height(lv_obj_get_style_text_font(objects.firmware_label, LV_PART_MAIN));
    if (lv_obj_get_height(objects.firmware_label) > 3 * lineHeight) {
        lv_obj_set_style_text_font(objects.firmware_label, &ui_font_montserrat_12, LV_PART_MAIN | LV_STATE_DEFAULT);
        lv_obj_update_layout(objects.firmware_label);
    }
    int32_t lift = std::max<int32_t>(0, lv_obj_get_height(objects.firmware_label) - 2 * lineHeight);
    lv_obj_update_layout(objects.boot_logo);
    lv_area_t logo, title;
    lv_obj_get_coords(objects.boot_logo, &logo);
    lv_obj_get_coords(objects.meshtastic_url, &title);
    int32_t room = std::max<int32_t>(0, title.y1 - logo.y2 - 4);
    int32_t logoLift = std::min<int32_t>(std::max<int32_t>(0, lift - room), std::max<int32_t>(0, logo.y1 - 4));
    lv_obj_set_y(objects.boot_logo, lv_obj_get_style_y(objects.boot_logo, LV_PART_MAIN) - logoLift);
    lv_obj_set_y(objects.meshtastic_url, -55 - std::min(lift, room + logoLift));
#endif
}

void tft_task_handler(void *param = nullptr)
{
    while (true) {
        // No lock held here on purpose - device-ui guards its own SPI access.
        deviceScreen->task_handler();
        deviceScreen->sleep();
    }
}

void tftSetup(void)
{
#ifdef SENSECAP_INDICATOR
    RemoteStorage::setBackend(new IndicatorRemoteFS());
    // the second bus is bridged to the RP2040, keep the keyboard scan off the
    // uninitialized local Wire1
    I2CKeyboardScanner::setSecondaryBus(i2cProxy);
#endif
#ifndef ARCH_PORTDUINO
    deviceScreen = &DeviceScreen::create(reentrantSpiLock);
    PacketAPI::create(PacketServer::init());
    deviceScreen->init(new PacketClient);
#else
    if (portduino_config.displayPanel != no_screen) {
        DisplayDriverConfig displayConfig;
        static char *panels[] = {"NOSCREEN", "X11",     "FB",      "ST7789",  "ST7735",  "ST7735S",
                                 "ST7796",   "ILI9341", "ILI9342", "ILI9486", "ILI9488", "HX8357D"};
        static char *touch[] = {"NOTOUCH", "XPT2046", "STMPE610", "GT911", "FT5x06"};
#if defined(USE_X11)
        if (portduino_config.displayPanel == x11) {
            if (portduino_config.displayWidth && portduino_config.displayHeight)
                displayConfig = DisplayDriverConfig(DisplayDriverConfig::device_t::X11, (uint16_t)portduino_config.displayWidth,
                                                    (uint16_t)portduino_config.displayHeight);
            else
                displayConfig.device(DisplayDriverConfig::device_t::X11);
        } else
#elif defined(USE_FRAMEBUFFER)
        if (portduino_config.displayPanel == fb) {
            // Rotation from yaml Display.OffsetRotate: 1=90, 2=180, 3=270 deg
            displayConfig.device(DisplayDriverConfig::device_t::FB)
                .panel(DisplayDriverConfig::panel_config_t{.type = panels[portduino_config.displayPanel],
                                                           .panel_width = (uint16_t)portduino_config.displayWidth,
                                                           .panel_height = (uint16_t)portduino_config.displayHeight,
                                                           .offset_rotation = (uint8_t)portduino_config.displayOffsetRotate});
        } else
#endif
        {
            displayConfig.device(DisplayDriverConfig::device_t::CUSTOM_TFT)
                .panel(DisplayDriverConfig::panel_config_t{.type = panels[portduino_config.displayPanel],
                                                           .panel_width = (uint16_t)portduino_config.displayWidth,
                                                           .panel_height = (uint16_t)portduino_config.displayHeight,
                                                           .rotation = (bool)portduino_config.displayRotate,
                                                           .pin_cs = (int16_t)portduino_config.displayCS.pin,
                                                           .pin_rst = (int16_t)portduino_config.displayReset.pin,
                                                           .offset_x = (uint16_t)portduino_config.displayOffsetX,
                                                           .offset_y = (uint16_t)portduino_config.displayOffsetY,
                                                           .offset_rotation = (uint8_t)portduino_config.displayOffsetRotate,
                                                           .invert = portduino_config.displayInvert ? true : false,
                                                           .rgb_order = (bool)portduino_config.displayRGBOrder,
                                                           .dlen_16bit = portduino_config.displayPanel == ili9486 ||
                                                                         portduino_config.displayPanel == ili9488})
                .bus(DisplayDriverConfig::bus_config_t{.freq_write = (uint32_t)portduino_config.displayBusFrequency,
                                                       .freq_read = 16000000,
                                                       .spi{.pin_dc = (int8_t)portduino_config.displayDC.pin,
                                                            .use_lock = true,
                                                            .spi_host = (uint16_t)portduino_config.display_spi_dev_int}})
                .input(DisplayDriverConfig::input_config_t{.keyboardDevice = portduino_config.keyboardDevice,
                                                           .pointerDevice = portduino_config.pointerDevice})
                .light(DisplayDriverConfig::light_config_t{.pin_bl = (int16_t)portduino_config.displayBacklight.pin,
                                                           .pwm_channel = (int8_t)portduino_config.displayBacklightPWMChannel.pin,
                                                           .invert = (bool)portduino_config.displayBacklightInvert});
            if (portduino_config.touchscreenI2CAddr == -1) {
                displayConfig.touch(
                    DisplayDriverConfig::touch_config_t{.type = touch[portduino_config.touchscreenModule],
                                                        .freq = (uint32_t)portduino_config.touchscreenBusFrequency,
                                                        .pin_int = (int16_t)portduino_config.touchscreenIRQ.pin,
                                                        .offset_rotation = (uint8_t)portduino_config.touchscreenRotate,
                                                        .spi{
                                                            .spi_host = (int8_t)portduino_config.touchscreen_spi_dev_int,
                                                        },
                                                        .pin_cs = (int16_t)portduino_config.touchscreenCS.pin});
            } else {
                displayConfig.touch(DisplayDriverConfig::touch_config_t{
                    .type = touch[portduino_config.touchscreenModule],
                    .freq = (uint32_t)portduino_config.touchscreenBusFrequency,
                    .x_min = 0,
                    .x_max = (int16_t)((portduino_config.touchscreenRotate & 1 ? portduino_config.displayWidth
                                                                               : portduino_config.displayHeight) -
                                       1),
                    .y_min = 0,
                    .y_max = (int16_t)((portduino_config.touchscreenRotate & 1 ? portduino_config.displayHeight
                                                                               : portduino_config.displayWidth) -
                                       1),
                    .pin_int = (int16_t)portduino_config.touchscreenIRQ.pin,
                    .offset_rotation = (uint8_t)portduino_config.touchscreenRotate,
                    .i2c{.i2c_addr = (uint8_t)portduino_config.touchscreenI2CAddr}});
            }
        }
        deviceScreen = &DeviceScreen::create(&displayConfig, &reentrantSpiLock);
        PacketAPI::create(PacketServer::init());
        deviceScreen->init(new PacketClient);
    } else {
        LOG_INFO("Running without TFT display");
    }
#endif

    if (deviceScreen) {
#if HAS_MUI_MIRROR
        // LVGL is up and the UI task has not started, which DisplayMirror::start needs
        DisplayMirror::start(deviceScreen->getDisplayDriver());
        {
            lv_display_t *disp = lv_display_get_default();
            graphics::screenMirror.setMuiSource(
                []() { DisplayMirror::requestFullRefresh(); }, disp ? (uint16_t)lv_display_get_horizontal_resolution(disp) : 0,
                disp ? (uint16_t)lv_display_get_vertical_resolution(disp) : 0, DisplayMirror::pixelsByteSwapped());
        }
        DisplayMirror::setFrameObserver([](int16_t x, int16_t y, uint16_t w, uint16_t h, const uint16_t *px, uint16_t stride) {
            graphics::screenMirror.onMuiRect(x, y, w, h, px, stride);
        });
#endif
        customizeBootScreen();
        clockSetter = new ClockSetter();
        phoneLocationSetter = new PhoneLocationSetter();
        PhoneTime::offerOnly = true;
        gpsIntervalSetter = new GpsIntervalSetter();
#ifdef ARCH_ESP32
        wuiBluetoothOff = new WuiBluetoothOff();
#endif
#if defined(ARCH_ESP32) && !MESHTASTIC_EXCLUDE_BLUETOOTH && defined(CONFIG_BT_NIMBLE_ROLE_CENTRAL) &&                       \
    defined(CONFIG_BT_NIMBLE_ROLE_OBSERVER)
        bts::firmwareLink(); // the Bluetooth files app's radio; its thread made here, on the main task
#endif
#ifdef ARCH_ESP32
        if (!tftSleepObserver) {
            tftSleepObserver = new CallbackObserver<DeviceScreen, void *>(deviceScreen, &DeviceScreen::prepareSleep);
        }
        if (!endSleepObserver) {
            endSleepObserver = new CallbackObserver<DeviceScreen, esp_sleep_wakeup_cause_t>(deviceScreen, &DeviceScreen::wakeUp);
        }
        tftSleepObserver->observe(&notifyLightSleep);
        endSleepObserver->observe(&notifyLightSleepEnd);
        xTaskCreatePinnedToCore(tft_task_handler, "tft", TFT_TASK_STACK_SIZE, NULL, 1, NULL, 0);
#elif defined(ARCH_PORTDUINO)
        std::thread *tft_task = new std::thread([] { tft_task_handler(); });
#endif
    }
}

#endif
