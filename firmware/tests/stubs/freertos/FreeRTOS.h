#pragma once
// Minimal host stub for freertos/FreeRTOS.h
#include <cstdint>
using TickType_t = uint32_t;
constexpr TickType_t portMAX_DELAY = 0xFFFFFFFFu;
