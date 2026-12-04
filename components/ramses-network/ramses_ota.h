/********************************************************************
 * ramses_esp
 * ramses_ota.h
 *
 * (C) 2023 Peter Price
 *
 * Over The Air upgrade
 *
 */
#ifndef _RAMSES_OTA_H_
#define _RAMSES_OTA_H_

#include "freertos/FreeRTOS.h"

#include <stdbool.h>
#include "esp_err.h"

bool ota_parse_version(const char *text, uint32_t *numeric);
esp_err_t ota_set_version(const char *version);
esp_err_t ota_start_version(const char *version, bool force);

extern void ramses_ota_init( BaseType_t coreID );

#endif // _RAMSES_OTA_H_
