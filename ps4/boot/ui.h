// The settings screen (tabs, fields, Play button). Never returns: the console leaves the app through the PS button.
#pragma once
#include "settings.h"

void ui_run(const Schema& schema, Settings& settings);
