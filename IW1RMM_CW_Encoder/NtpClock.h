#pragma once

void ntpLoad();
bool ntpEnabled();
bool ntpSetEnabled(bool enabled);
void ntpRequestSync();
void ntpLoop(bool connected, bool textLogs);
const char *ntpStatus();
