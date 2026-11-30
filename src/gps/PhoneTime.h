#pragma once

#include <Arduino.h>

/**
 * The time (and time zone) a connected phone sends. With MUI on the screen it isn't applied by
 * itself: it's kept here as an offer, and MUI asks the user whether to take it. Without MUI the
 * phone's time is applied right away, like in stock firmware.
 */
namespace PhoneTime
{

/// true with MUI on the screen (set by tftSetup): the phone's time waits for the user
extern bool offerOnly;

/// the phone sent its time (seconds since 1970, UTC); false if it should be applied as usual
bool offerTime(uint32_t utc);

/// the phone wrote a time zone (POSIX TZ string) to the device config
void offerZone(const char *tzdef);

/**
 * the phone's time now (counted on from when it came in) and its time zone ("" if it wrote none);
 * false while the phone hasn't sent its time yet. Each new time from the phone raises *seq.
 */
bool get(uint32_t *utc, char *tzdef, size_t tzdefSize, uint32_t *seq);

} // namespace PhoneTime
