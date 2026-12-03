#pragma once

#include <helpers/ui/DisplayDriver.h>
#include <helpers/CommonCLI.h>

class UITask {
  DisplayDriver* _display;
  unsigned long _next_read, _next_refresh, _auto_off;
  int _prevBtnState;
  NodePrefs* _node_prefs;
  char _version_info[48];

  void renderCurrScreen();
public:
  // 1.19: variant target.cpp defines `UITask ui_task(&board, &display)`.
  UITask(mesh::MainBoard* board, DisplayDriver* display) : _display(display) { _next_read = _next_refresh = 0; }
  void begin(NodePrefs* node_prefs, const char* build_date, const char* firmware_version);

  void loop();
};