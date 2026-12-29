#pragma once

#include <cstdint>
#include <string>

namespace Slic3r {
class PrintObject;
}

namespace Slic3r::Nonplanar {

constexpr const char *LoopFanTag     = ";_LOOP_FAN:";
constexpr const char *LoopFanEndTag  = ";_LOOP_FAN_END";
constexpr uint32_t    LoopPileRoadId = UINT32_MAX - 1;

bool   loop_pile_enabled(const PrintObject &object);
double loop_pile_reach(const PrintObject &object);

std::string add_loop_pile(PrintObject &object);

}
