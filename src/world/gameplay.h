// The numbers of the game's loop (find a world, light its gate, build there), all in one place so
// that they can be tuned together. Nothing here depends on graphics; the server reads it too.
#pragma once
#include <cstdint>

namespace wx::play {

// ---- Fuel -------------------------------------------------------------------------------------
inline constexpr double kTank = 100.0;                  // units, full when a game starts
inline constexpr double kJumpBase = 1.0;                // any jump, and all that one inside a system costs
inline constexpr double kJumpPerLy = 0.1;               // and for each light-year
inline constexpr double kGiantFuelPerS = 5.0;           // skimming a gas giant, slowly...
inline constexpr double kGiantRadii = 2.0;              // ...closer to its centre than this
inline constexpr double kGiantSlowRadiiPerS = 0.02;     // slowly: at most this much of its radius a second
inline constexpr double kIceFuelPerS = 2.0;             // landed on a world of ice
inline constexpr double kCityFuelRangeM = 3000.0;       // landed this near a living city: filled at once
// The emergency coil, when the tank holds too little for any jump: one free, short and slow to charge.
inline constexpr double kCoilLy = 10.0;
inline constexpr double kCoilChargeSeconds = 30.0;

// ---- Gates and energy cores -------------------------------------------------------------------
inline constexpr uint32_t kOneGateLitIn = 100;          // gates already lit when a universe begins: one in so many
inline constexpr int kCoresPerGate = 3;
inline constexpr int kCoresHeld = 3;                    // what the hold takes
inline constexpr int kCoresMin = 4, kCoresMax = 6;      // lying in the system of a dormant gate

// ---- Materials --------------------------------------------------------------------------------
inline constexpr double kMaterialsHeld = 200.0;
inline constexpr double kDeposit = 50.0;                // units in a deposit
inline constexpr double kMinePerS = 1.0;
inline constexpr double kRefundShare = 0.5;             // of a module's cost, when it is removed

// ---- What is taken ----------------------------------------------------------------------------
inline constexpr uint64_t kReturnSeconds = 24 * 3600;   // a core or a deposit comes back after this, in real time
inline constexpr double kReachM = 3.0;                  // how near a walker picks up or mines

// ---- Names ------------------------------------------------------------------------------------
inline constexpr int kWorldNameMax = 32;                // characters

}  // namespace wx::play
