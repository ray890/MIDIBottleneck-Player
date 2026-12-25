// Plain sentences for the error codes of Android's native MIDI interface (AMidi, API 29+).
//
// AMidi calls report a negative number: an AMEDIA_ERROR_* code of the NDK's media layer (-10000 and below, for example
// AMEDIA_ERROR_UNKNOWN is -10000) or, for a send on the pipe to the device, a negated errno (for example -32 when the other
// end is gone). The user used to see only the number. Now the sentence says what it means in plain words and the number
// follows in brackets as "(native error N)"; app::explain_error (error_text.h) puts the sentence first and the number under
// "Details:". No Android header is needed (the numbers are written out), so a plain C++ test can run this file.
#pragma once

#include <string>

namespace midibn {
namespace android {

// The plain meaning of a negative AMidi / media status ("" never: an unknown code still gets an honest sentence).
inline std::string amidi_error_meaning(long status)
{
    switch (status) {
    // the NDK media layer (NdkMediaError.h)
    case -10000: return "Android's MIDI service reported a failure it gave no reason for.";
    case -10001: return "Android's MIDI service received data it could not read.";
    case -10002: return "This phone's MIDI service does not support that.";
    case -10003: return "The MIDI device is no longer valid. It may have been unplugged.";
    case -10004: return "Android's MIDI service refused the request as not valid.";
    case -10005: return "Android's MIDI service refused that action in the present state of the device.";
    case -10006: return "The MIDI connection has ended.";
    case -10007: return "Android's MIDI service had a read or write problem.";
    case -10008: return "The MIDI device is busy right now.";
    // the pipe to the device (negated Linux error numbers)
    case -2:  return "The MIDI device is no longer there.";
    case -5:  return "The MIDI device had a read or write problem. It may have been unplugged.";
    case -9:  return "The MIDI connection is closed.";
    case -11: return "The MIDI device is busy right now.";
    case -12: return "The phone ran out of memory for the MIDI connection.";
    case -13: return "This app is not allowed to use the MIDI device.";
    case -16: return "The MIDI device is in use by another app.";
    case -19: return "The MIDI device is no longer there. It may have been unplugged.";
    case -22: return "Android's MIDI service refused the request as not valid.";
    case -32: return "The MIDI device closed the connection. It may have been unplugged.";
    default:  break;
    }
    return "Android's MIDI service reported a failure it gave no plain reason for.";
}

// "<what failed> <meaning> (native error N)" - the sentence first, the number last (error_text.h splits it off).
inline std::string amidi_error_text(const std::string& whatFailed, long status)
{
    return whatFailed + " " + amidi_error_meaning(status) + " (native error " + std::to_string(status) + ")";
}

} // namespace android
} // namespace midibn
