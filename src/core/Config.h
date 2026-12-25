#pragma once
#include "Types.h"
#include <string>

namespace osyn {

// INI-like text config, read/written identically on both platforms.
// [app] role=, name=, listen=, networkInterface=, port=, serverHost=, serverPort=, backend=, clipboard=0/1, clipboardMaxMB=
// [screen "Name"] x= y= w= h= ip= port= host=0/1
bool loadConfig(const std::string& path, AppConfig& out, std::string& err);
bool saveConfig(const std::string& path, const AppConfig& cfg, std::string& err);
AppConfig defaultConfig();

}  // namespace osyn
