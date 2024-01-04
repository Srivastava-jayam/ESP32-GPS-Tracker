#pragma once

typedef int SemaphoreHandle_t;

#define xSemaphoreCreateMutex()     1
#define xSemaphoreTake(s, t)        ((void)(s))
#define xSemaphoreGive(s)           ((void)(s))
