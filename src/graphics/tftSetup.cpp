#if HAS_TFT

#include "SPILock.h"
#include "sleep.h"

#include "api/PacketAPI.h"
#include "comms/PacketClient.h"
#include "comms/PacketServer.h"
#include "graphics/DeviceScreen.h"
#include "graphics/driver/DisplayDriverConfig.h"
#ifdef VIEW_320x240
#include "generated/ui_320x240/screens.h"
#endif

#ifdef ARCH_PORTDUINO
#include "PortduinoGlue.h"
#include <thread>
#endif
#if !MESHTASTIC_EXCLUDE_EXTERNALNOTIFICATION
#include "modules/ExternalNotificationModule.h"
#endif
#include "concurrency/OSThread.h"
#include "gps/PhoneTime.h"
#include "gps/RTC.h"
#include "main.h"
#include "mesh/MeshService.h"
#include "mesh/NodeDB.h"
#include "mesh/TypeConversions.h"
#include "modules/PositionModule.h"
#if !MESHTASTIC_EXCLUDE_GPS
#include "gps/GPS.h"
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
            meshtastic_NodeInfoLite *node = nodeDB->getMeshNode(nodeDB->getNodeNum());
            if (node) {
                node->has_position = true;
                node->position = TypeConversions::ConvertToPositionLite(p);
            }
            nodeDB->setLocalPosition(p);
            nodeDB->saveToDisk(SEGMENT_NODEDATABASE);
            if (positionModule)
                positionModule->sendOurPosition();
        } else {
            nodeDB->setLocalPosition(p);
            nodeDB->updatePosition(nodeDB->getNodeNum(), p);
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
CallbackObserver<DeviceScreen, void *> tftSleepObserver =
    CallbackObserver<DeviceScreen, void *>(deviceScreen, &DeviceScreen::prepareSleep);
CallbackObserver<DeviceScreen, esp_sleep_wakeup_cause_t> endSleepObserver =
    CallbackObserver<DeviceScreen, esp_sleep_wakeup_cause_t>(deviceScreen, &DeviceScreen::wakeUp);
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
    lv_label_set_text(objects.firmware_label, "trust in the lord and saviour son of God\nJezus Christ");
#endif
}

void tft_task_handler(void *param = nullptr)
{
    while (true) {
        spiLock->lock();
        deviceScreen->task_handler();
        spiLock->unlock();
        deviceScreen->sleep();
    }
}

void tftSetup(void)
{
#ifndef ARCH_PORTDUINO
    deviceScreen = &DeviceScreen::create();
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
            if (portduino_config.displayWidth && portduino_config.displayHeight)
                displayConfig = DisplayDriverConfig(DisplayDriverConfig::device_t::FB, (uint16_t)portduino_config.displayWidth,
                                                    (uint16_t)portduino_config.displayHeight);
            else
                displayConfig.device(DisplayDriverConfig::device_t::FB);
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
        deviceScreen = &DeviceScreen::create(&displayConfig);
        PacketAPI::create(PacketServer::init());
        deviceScreen->init(new PacketClient);
    } else {
        LOG_INFO("Running without TFT display!");
    }
#endif

    if (deviceScreen) {
        customizeBootScreen();
        clockSetter = new ClockSetter();
        phoneLocationSetter = new PhoneLocationSetter();
        PhoneTime::offerOnly = true;
        gpsIntervalSetter = new GpsIntervalSetter();
#ifdef ARCH_ESP32
        tftSleepObserver.observe(&notifyLightSleep);
        endSleepObserver.observe(&notifyLightSleepEnd);
        xTaskCreatePinnedToCore(tft_task_handler, "tft", TFT_TASK_STACK_SIZE, NULL, 1, NULL, 0);
#elif defined(ARCH_PORTDUINO)
        std::thread *tft_task = new std::thread([] { tft_task_handler(); });
#endif
    }
}

#endif