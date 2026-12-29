#pragma once

#include <set>
#include <string>

namespace Slic3r {

class Print;

bool        live_setting(const std::string &key);
std::string live_draft(Print &print, double z, const std::set<std::string> &changed);
std::string live_layer(const Print &print, double z);
bool        live_layers_ready(const Print &print);

}
