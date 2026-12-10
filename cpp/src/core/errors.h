#pragma once
// Exceptions of the engine (Python: instrument.CoraError, NotArmed, hardware.HardwareError).
#include <stdexcept>
#include <string>

namespace lr {

struct Error : std::runtime_error {                // CoraError
    using std::runtime_error::runtime_error;
};
struct NotArmed : Error {                          // laser refused: not armed / compartment open
    using Error::Error;
};
// The refusal of an unarmed laser, one wording for every instrument: "Not armed: <what to do>". The status
// strip's laser tile says ○ NOT ARMED with the same instruction (kArmHint…).
inline constexpr char kNotArmedCora[] = "Not armed: press ARM on the instrument (needed after every opening).";
inline constexpr char kNotArmedMolly[] = "Not armed: arm the laser on Molly, then measure again.";
inline constexpr char kArmHintCora[] = "press ARM on the instrument";
inline constexpr char kArmHintMolly[] = "arm the laser on Molly";
struct HardwareError : Error {                     // a device did not answer as expected
    using Error::Error;
};
struct Stopped : Error {                           // the user pressed Stop
    Stopped() : Error("stopped") {}
};

}  // namespace lr
