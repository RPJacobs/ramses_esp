/********************************************************************
 * ramses_esp
 * ramses_network.h
 *
 * (C) 2023 Peter Price
 *
 * Network
 *
 */
#ifndef _RAMSES_NETWORK_H_
#define _RAMSES_NETWORK_H_

#include "freertos/FreeRTOS.h"
#include "esp_err.h"

uint32_t NET_get_monitor_peer(void);
esp_err_t NET_set_monitor_peer(const char *value);
void NET_lock_settings(void);
void NET_unlock_settings(void);

extern esp_err_t NET_set_mqtt_broker( const char *new_server );
extern esp_err_t NET_set_mqtt_user( const char *new_user );
extern esp_err_t NET_set_mqtt_password( const char *new_password );

extern char const *NET_get_mqtt_broker(void);
extern char const *NET_get_mqtt_user(void);
extern char const *NET_get_mqtt_password(void);

extern esp_err_t NET_set_sntp_server( const char *new_server );
extern esp_err_t NET_set_timezone( const char *new_timezone );
extern void NET_show_timezones( void);

/* Network transport mode: "zigbee" (default) or "wifi".
 * Changes are persisted to NVS and take effect after esp_restart(). */
extern esp_err_t NET_set_mode( const char *mode );
extern const char *NET_get_mode( void );

extern void ramses_network_init( BaseType_t coreID );

#endif // _RAMSES_NETWORK_H_
