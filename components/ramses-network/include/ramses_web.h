#pragma once

#include <stdbool.h>
#include <stdint.h>

typedef enum {
    SETUP_OFF, SETUP_READY, SETUP_TESTING, SETUP_FAILED, SETUP_SAVED
} wifi_setup_state_t;

typedef struct {
    uint8_t ssid[32];
    uint8_t password[64];
} wifi_credentials_t;

wifi_setup_state_t wifi_setup_state(void);
bool wifi_setup_submit(const wifi_credentials_t *credentials);
void ramses_web_start(void);
void ramses_web_rx(const char *line);
