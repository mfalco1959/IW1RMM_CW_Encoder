#pragma once
#include <esp_http_server.h>

namespace WebManage {
void txtListChanged();
bool busy();
esp_err_t start(httpd_req_t *req, uint32_t peer);
bool readMacro(unsigned index, char *out, size_t capacity);
bool saveMacro(unsigned index, const char *text);
bool playTxt(uint32_t peer, const char *text);
}
