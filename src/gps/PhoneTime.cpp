#include "PhoneTime.h"
#include "configuration.h"
#include "concurrency/LockGuard.h"

namespace PhoneTime
{

bool offerOnly = false;

static concurrency::Lock lock;
static uint32_t offeredUtc = 0;
static uint32_t offeredAtMsec = 0;
static uint32_t offerSeq = 0;
static char offeredZone[65] = "";

bool offerTime(uint32_t utc)
{
    if (!offerOnly)
        return false;
    concurrency::LockGuard guard(&lock);
    offeredUtc = utc;
    offeredAtMsec = millis();
    offerSeq++;
    LOG_DEBUG("Phone offers time %u", utc);
    return true;
}

void offerZone(const char *tzdef)
{
    if (!offerOnly || !*tzdef)
        return;
    concurrency::LockGuard guard(&lock);
    strncpy(offeredZone, tzdef, sizeof(offeredZone) - 1);
    LOG_DEBUG("Phone offers time zone %s", offeredZone);
}

bool get(uint32_t *utc, char *tzdef, size_t tzdefSize, uint32_t *seq)
{
    concurrency::LockGuard guard(&lock);
    if (!offeredUtc)
        return false;
    *utc = offeredUtc + (millis() - offeredAtMsec) / 1000;
    strncpy(tzdef, offeredZone, tzdefSize - 1);
    tzdef[tzdefSize - 1] = '\0';
    *seq = offerSeq;
    return true;
}

} // namespace PhoneTime
