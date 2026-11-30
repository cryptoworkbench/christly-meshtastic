#pragma once

#include "mesh/generated/meshtastic/mesh.pb.h"
#include <Arduino.h>

/**
 * The time (and time zone) and the location a connected phone sends. With MUI on the screen they
 * aren't applied by themselves: they're kept here as an offer, and MUI asks the user whether to take
 * them. Without MUI they're applied right away, like in stock firmware.
 */
namespace PhoneTime
{

/// true with MUI on the screen (set by tftSetup): the phone's time and location wait for the user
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

/// the phone sent its location (a position with latitude and longitude); false if it should be applied as usual
bool offerPosition(const meshtastic_Position &p);

/// the phone's last location; false while it hasn't sent one yet. Each new location from the phone raises *seq.
bool getPosition(meshtastic_Position *p, uint32_t *seq);

} // namespace PhoneTime
