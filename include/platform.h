#pragma once

/**
 * Small portability layer between the ESP32 (Arduino-ESP32) and ESP8266
 * builds. Include this instead of <WiFi.h>.
 */

#include <Arduino.h>

#if defined(ESP8266)
#include <ESP8266WiFi.h>
/** No FreeRTOS: everything runs cooperatively on the Arduino loop. */
#define PLANE_RADAR_HAS_RTOS 0
#else
#include <WiFi.h>
#define PLANE_RADAR_HAS_RTOS 1
#endif
