#include "configuration.h"

#ifdef HAS_I2S
#include "concurrency/OSThread.h"
#include "main.h" // brings AudioThread.h (included on its own it would come before main.h needs it)
#include "mesh/Throttle.h"
#include <algorithm>
#include <esp_heap_caps.h>
#include <math.h>
#include <new>

// The MUI's piano on the I2S speaker: a few voices, each a note struck at full strength that dies away by
// itself (the T-Deck keyboard reports no key releases). The samples are made here in the main thread, a
// little ahead of the speaker.

namespace
{
constexpr int pianoRate = 16000;                             // Hz
constexpr int pianoVoices = 6;                               // notes sounding at once
constexpr uint32_t pianoLeadSamples = pianoRate * 48 / 1000; // queued ahead of the speaker (< the 64 ms of DMA)
constexpr uint32_t pianoIdleMs = 3000;                       // the speaker stays on this long after the last note
constexpr uint32_t pianoPumpMs = 4;
constexpr int32_t envFull = 1 << 24, envSilent = 1 << 12;
} // namespace

struct PianoSynth {
    struct Voice {
        uint32_t phase, step; // 32-bit phase, its step per sample
        int32_t env;          // loudness, envFull when struck
        uint8_t decayShift;   // env loses env >> decayShift per sample
    } voice[pianoVoices];
    int16_t wave[256]; // one period: the fundamental and a few overtones
    uint32_t startMs, lastNoteMs;
    uint64_t written; // samples since startMs
    int16_t pending;  // a sample the speaker didn't take yet
    bool hasPending;

    void init()
    {
        float peak = 0, w[256];
        for (int i = 0; i < 256; i++) {
            float x = 2 * (float)M_PI * i / 256;
            w[i] = sinf(x) + 0.5f * sinf(2 * x) + 0.25f * sinf(3 * x) + 0.1f * sinf(4 * x);
            peak = fmaxf(peak, fabsf(w[i]));
        }
        for (int i = 0; i < 256; i++)
            wave[i] = (int16_t)(w[i] * 12000 / peak);
    }

    void strike(uint16_t hz)
    {
        uint32_t step = (uint32_t)(((uint64_t)hz << 32) / pianoRate);
        Voice *v = nullptr;
        for (auto &c : voice) // the same note again: strike it anew, without a jump in its phase
            if (c.step == step && c.env > envSilent)
                v = &c;
        if (!v) { // else the quietest voice
            v = &voice[0];
            for (auto &c : voice)
                if (c.env < v->env)
                    v = &c;
            v->phase = 0;
        }
        v->step = step;
        v->env = envFull;
        v->decayShift = hz < 350 ? 14 : 13; // half the loudness after 0.7 s, higher notes 0.35 s
    }

    int16_t next()
    {
        int32_t mix = 0;
        for (auto &v : voice) {
            if (v.env <= envSilent)
                continue;
            mix += (wave[v.phase >> 24] * (v.env >> 9)) >> 15;
            v.phase += v.step;
            v.env -= v.env >> v.decayShift;
        }
        return (int16_t)std::max<int32_t>(-32767, std::min<int32_t>(32767, mix));
    }
};

void AudioThread::pianoStrike(uint16_t hz)
{
    uint8_t head = pianoHead.load(std::memory_order_relaxed);
    if (!hz || (uint8_t)(head - pianoTail.load(std::memory_order_acquire)) >= pianoQueueSize)
        return; // full: the main thread is busy, drop the note
    pianoQueue[head % pianoQueueSize] = hz;
    pianoHead.store(head + 1, std::memory_order_release);
    setIntervalFromNow(0);
    concurrency::mainDelay.interrupt();
}

void AudioThread::pianoOff()
{
    if (!piano)
        return;
    audioOut->stop();
    setCPUFast(false);
    ampEnable(false);
    piano->~PianoSynth();
    free(piano);
    piano = nullptr;
}

int32_t AudioThread::pianoRun()
{
    uint8_t head = pianoHead.load(std::memory_order_acquire), tail = pianoTail.load(std::memory_order_relaxed);
    if (tail != head) {
        if (!piano && i2sRtttl == nullptr) {
            void *mem = heap_caps_malloc(sizeof(PianoSynth), MALLOC_CAP_SPIRAM);
            if (!mem)
                mem = malloc(sizeof(PianoSynth));
            if (mem && !i2sHasRoom()) {
                free(mem);
                mem = nullptr;
            }
            if (mem) {
                memset(mem, 0, sizeof(PianoSynth));
                piano = new (mem) PianoSynth();
                piano->init();
                ampEnable(true);
                setCPUFast(true);
                audioOut->SetRate(pianoRate);
                if (audioOut->begin()) {
                    playLeadIn();
                    piano->startMs = millis();
                } else {
                    LOG_WARN("Piano: no I2S output");
                    pianoOff();
                }
            }
        }
        for (; tail != head; tail++)
            if (piano)
                piano->strike(pianoQueue[tail % pianoQueueSize]);
        pianoTail.store(tail, std::memory_order_release);
        if (piano)
            piano->lastNoteMs = millis();
    }
    if (!piano)
        return AUDIO_THREAD_INTERVAL_MS;
    if (!Throttle::isWithinTimespanMs(piano->lastNoteMs, pianoIdleMs)) {
        pianoOff();
        return AUDIO_THREAD_INTERVAL_MS;
    }

    // keep the speaker pianoLeadSamples ahead of where it plays (catching up when the main thread was late)
    uint64_t due = (uint64_t)(millis() - piano->startMs) * pianoRate / 1000;
    if (piano->written < due)
        piano->written = due;
    while (piano->written < due + pianoLeadSamples) {
        int16_t s = piano->hasPending ? piano->pending : piano->next();
        int16_t frame[2] = {s, s};
        if (!audioOut->ConsumeSample(frame)) {
            piano->pending = s;
            piano->hasPending = true;
            break;
        }
        piano->hasPending = false;
        piano->written++;
    }
    return pianoPumpMs;
}
#endif
