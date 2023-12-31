#pragma once

#include <stdio.h>

#define FAKE_LOG(tag, ...)  ((void)(tag), (void)snprintf(NULL, 0, __VA_ARGS__))

#define ESP_LOGE FAKE_LOG
#define ESP_LOGW FAKE_LOG
#define ESP_LOGI FAKE_LOG
