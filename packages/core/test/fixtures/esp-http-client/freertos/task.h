#pragma once
#include "FreeRTOS.h"
using TaskHandle_t = void *;
using TaskFunction_t = void (*)(void *);
void vTaskDelay(TickType_t ticks);
