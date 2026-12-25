#pragma once
#include "task.h"
BaseType_t xTaskCreateWithCaps(TaskFunction_t code, const char *name, std::uint32_t stack, void *parameters,
                               UBaseType_t priority, TaskHandle_t *created, std::uint32_t caps);
