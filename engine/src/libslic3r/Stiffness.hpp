#pragma once

#include <functional>
#include <optional>

namespace Slic3r {

class PrintObject;

std::optional<double> stiffness_against_solid(const PrintObject &object, const std::function<void()> &throw_if_canceled);

} // namespace Slic3r
