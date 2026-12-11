#pragma once
#include "PowerFSM.h"
#include "SPILock.h"
#include "UptimeClock.h"
#include "concurrency/OSThread.h"
#include "configuration.h"
#include "main.h"
#include "mesh/Throttle.h"
#include "sleep.h"
#include <atomic>
#include <memory>

#ifdef HAS_I2S
#include <esp_heap_caps.h>
#include <AudioFileSourcePROGMEM.h>
#include <AudioGeneratorRTTTL.h>
#include <AudioOutputI2S.h>
#include <ESP8266SAM.h>

// A board with an I2S amplifier opts in by defining AUDIO_AMP_ENABLE(on) in its variant.h to power the
// amp on/off around playback (e.g. an enable pin on an I/O expander). The includes below expose the
// expander instances (io / mcpIoExpander) those macros typically reference.
#ifdef USE_PCA95X5
#include PCA95X5_INC
extern PCA95X5_CLS io;
#endif

#ifdef USE_MCP23017
#include "platform/esp32/ExtensionIOMCP23017.h"
#endif

#define AUDIO_THREAD_INTERVAL_MS 100

#ifndef AUDIO_OUTPUT_GAIN
#define AUDIO_OUTPUT_GAIN 0.2f
#endif

class AudioThread : public concurrency::OSThread
{
  public:
    AudioThread() : OSThread("Audio") { initOutput(); }

    // The I2S driver takes its DMA buffers (8 x 512 bytes) from internal RAM and ESP8266Audio doesn't check
    // that this worked: with no room left it went on into i2s_set_pin() on a null driver and the T-Deck
    // rebooted (LoadProhibited) on every incoming message that plays the ringtone. So check first.
    static bool i2sHasRoom()
    {
        const size_t need = 8 * 1024; // 4 KB of buffers + the driver's own allocations
        const size_t block = heap_caps_get_largest_free_block(MALLOC_CAP_DMA | MALLOC_CAP_INTERNAL);
        if (block >= need)
            return true;
        LOG_WARN("No internal RAM for I2S audio (largest free block %u bytes), skipping the sound", (unsigned)block);
        return false;
    }

    void beginRttl(const void *data, uint32_t len)
    {
        pianoOff(); // a ringtone takes the speaker from the piano
        if (!i2sHasRoom())
            return;
        ampEnable(true);
        setCPUFast(true);
        rtttlFile = std::unique_ptr<AudioFileSourcePROGMEM>(new AudioFileSourcePROGMEM(data, len));
        i2sRtttl = std::unique_ptr<AudioGeneratorRTTTL>(new AudioGeneratorRTTTL());
#ifdef AUDIO_RTTTL_SAMPLE_RATE
        i2sRtttl->SetRate(AUDIO_RTTTL_SAMPLE_RATE);
#endif
        if (i2sRtttl->begin(rtttlFile.get(), audioOut.get()))
            playLeadIn();
    }

    // Also handles actually playing the RTTTL, needs to be called in loop
    bool isPlaying()
    {
        if (i2sRtttl != nullptr) {
            return i2sRtttl->isRunning() && i2sRtttl->loop();
        }
        return false;
    }

    void stop()
    {
        pianoOff();
        if (i2sRtttl != nullptr) {
            i2sRtttl->stop();
            i2sRtttl = nullptr;
        }

        rtttlFile = nullptr;

        setCPUFast(false);
        ampEnable(false);
    }

    void readAloud(const char *text)
    {
        pianoOff();
        if (i2sRtttl != nullptr) {
            i2sRtttl->stop();
            i2sRtttl = nullptr;
        }

        if (!i2sHasRoom())
            return;
        ampEnable(true);
        if (audioOut->begin())
            playLeadIn();
        auto sam = std::unique_ptr<ESP8266SAM>(new ESP8266SAM);
        sam->Say(audioOut.get(), text);
        setCPUFast(false);
        audioOut->stop();
        ampEnable(false);
    }

    // The MUI's piano (called from the UI task): strike a note of hz Hz; it is played from runOnce and
    // rings out by itself (AudioPiano.cpp)
    void pianoStrike(uint16_t hz);

  protected:
    int32_t runOnce() override
    {
        canSleep = true; // Assume we should not keep the board awake
        if (piano || pianoTail.load(std::memory_order_relaxed) != pianoHead.load(std::memory_order_acquire)) {
            canSleep = false;
            return pianoRun();
        }

        // if (i2sRtttl != nullptr && i2sRtttl->isRunning()) {
        //     i2sRtttl->loop();
        // }
        return AUDIO_THREAD_INTERVAL_MS;
    }

  private:
    // Amps like the NS4150 need time to leave shutdown, longer when the enable is an I/O expander write.
    // Without a variant's AUDIO_AMP_SETTLE_MS the short system tones are over before any audio gets out.
    static void ampEnable(bool on)
    {
#ifdef AUDIO_AMP_ENABLE
        AUDIO_AMP_ENABLE(on);
#ifdef AUDIO_AMP_SETTLE_MS
        if (on)
            delay(AUDIO_AMP_SETTLE_MS);
#endif
#else
        (void)on;
#endif
    }

    // A codec that swallows its first frames after power-up defines AUDIO_TAKE_LEAD_IN_MS() (consume-once).
    void playLeadIn()
    {
#ifdef AUDIO_TAKE_LEAD_IN_MS
        const uint32_t leadInMs = AUDIO_TAKE_LEAD_IN_MS();
        if (!leadInMs)
            return;
        const uint32_t until = Time::timerEndsAtMillis(leadInMs);
        int16_t silence[2] = {0, 0};
        while (!Throttle::deadlinePassed(until)) {
            if (!audioOut->ConsumeSample(silence))
                delay(1);
        }
#endif
    }

    void initOutput()
    {
        audioOut = std::unique_ptr<AudioOutputI2S>(new AudioOutputI2S(1, AudioOutputI2S::EXTERNAL_I2S));
        audioOut->SetPinout(DAC_I2S_BCK, DAC_I2S_WS, DAC_I2S_DOUT, DAC_I2S_MCLK);
        audioOut->SetGain(AUDIO_OUTPUT_GAIN);
    };

    // the piano: the notes the UI task struck, and the synth while it sounds (in PSRAM, made on the first
    // note and freed again when it has been quiet a while, so it takes no internal RAM at boot)
    static constexpr uint8_t pianoQueueSize = 8;
    uint16_t pianoQueue[pianoQueueSize] = {};
    std::atomic<uint8_t> pianoHead{0}, pianoTail{0};
    struct PianoSynth *piano = nullptr;
    int32_t pianoRun();
    void pianoOff();

    std::unique_ptr<AudioGeneratorRTTTL> i2sRtttl = nullptr;
    std::unique_ptr<AudioOutputI2S> audioOut = nullptr;

    std::unique_ptr<AudioFileSourcePROGMEM> rtttlFile = nullptr;
};

#endif
