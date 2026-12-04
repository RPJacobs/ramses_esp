/********************************************************************
 * ramses_esp
 * network_cmd.h
 *
 * (C) 2023 Peter Price
 *
 * General Network Commands
 *
 */
#include "cmd.h"
#include "network_cmd.h"

#include "esp_system.h"
#include "esp_log.h"
#include "ramses_network.h"

static const char* TAG = "NETWORK_CMD";

/*********************************************************
 * MQTT Server commands
 */

static int mqtt_cmd_broker( int argc, char **argv ) {

  return argc == 2 ? NET_set_mqtt_broker(argv[1]) : ESP_ERR_INVALID_ARG;
}

static int mqtt_cmd_user( int argc, char **argv ) {

  return argc == 2 ? NET_set_mqtt_user(argv[1]) : ESP_ERR_INVALID_ARG;
}

static int mqtt_cmd_password( int argc, char **argv ) {

  return argc == 2 ? NET_set_mqtt_password(argv[1]) : ESP_ERR_INVALID_ARG;
}

static esp_console_cmd_t const mqtt_cmds[] = {
  {
    .command = "broker",
    .help = "Set MQTT <Broker>",
    .hint = NULL,
    .func = &mqtt_cmd_broker,
  },
  {
    .command = "user",
    .help = "Set MQTT <User>",
    .hint = NULL,
    .func = &mqtt_cmd_user,
  },
  {
    .command = "password",
    .help = "Set MQTT <Password>",
    .hint = NULL,
    .func = &mqtt_cmd_password,
  },
  // List termination
  { NULL_COMMAND }
};

static int mqtt_cmd( int argc, char **argv ) {
  return cmd_menu( argc, argv, mqtt_cmds, argv[0] );
}

/*********************************************************
 * SNTP Server commands
 */

static int sntp_cmd_server( int argc, char **argv ) {

  return argc == 2 ? NET_set_sntp_server(argv[1]) : ESP_ERR_INVALID_ARG;
}

static esp_console_cmd_t const sntp_cmds[] = {
  {
    .command = "server",
    .help = "Set SNTP <Server>",
    .hint = NULL,
    .func = &sntp_cmd_server,
  },
  // List termination
  { NULL_COMMAND }
};

static int sntp_cmd( int argc, char **argv ) {
  return cmd_menu( argc, argv, sntp_cmds, argv[0] );
}

/*********************************************************
 * Timezone
 */

static int timezone_cmd( int argc, char **argv ) {

  if( argc>1 )
    return argc == 2 ? NET_set_timezone(argv[1]) : ESP_ERR_INVALID_ARG;
  else
	NET_show_timezones();

  return 0;
}

/*********************************************************
 * Network mode commands
 */

static int net_cmd_mode_show(int argc, char** argv)
{
    printf("# Network mode: %s\n", NET_get_mode());
    return 0;
}

static int net_cmd_mode_zigbee(int argc, char** argv)
{
    ESP_LOGI(TAG, "Setting network mode to zigbee, restarting...");
    esp_err_t err = NET_set_mode("zigbee");
    if (err != ESP_OK) return err;
    esp_restart();
    return 0;  /* unreachable */
}

static int net_cmd_mode_wifi(int argc, char** argv)
{
    ESP_LOGI(TAG, "Setting network mode to wifi, restarting...");
    esp_err_t err = NET_set_mode("wifi");
    if (err != ESP_OK) return err;
    esp_restart();
    return 0;  /* unreachable */
}

static esp_console_cmd_t const network_mode_cmds[] = {
    {
        .command = "zigbee",
        .help = "Switch to Zigbee mode (saves to NVS and restarts)",
        .hint = NULL,
        .func = &net_cmd_mode_zigbee,
    },
    {
        .command = "wifi",
        .help = "Switch to WiFi+MQTT mode (saves to NVS and restarts)",
        .hint = NULL,
        .func = &net_cmd_mode_wifi,
    },
    {
        .command = "show",
        .help = "Show current network mode",
        .hint = NULL,
        .func = &net_cmd_mode_show,
    },
    { NULL_COMMAND }
};

static int net_cmd_network(int argc, char** argv)
{
    return cmd_menu(argc, argv, network_mode_cmds, argv[0]);
}

/*********************************************************
 * Top Level commands
 */

static int monitor_cmd(int argc, char **argv)
{
    return argc == 2 ? NET_set_monitor_peer(argv[1]) : ESP_ERR_INVALID_ARG;
}

void network_register(void) {
  static esp_console_cmd_t const net_cmds[] = {
    {
      .command = "monitor",
      .help = "Monitor access: lan, off or a trusted IPv4 address",
      .func = monitor_cmd,
    },
    {
      .command = "network",
      .help = "Network mode commands, enter 'network' for list",
      .hint = NULL,
      .func = &net_cmd_network,
    },
    {
      .command = "mqtt",
      .help = "MQTT commands, enter 'mqtt' for list",
      .hint = NULL,
      .func = &mqtt_cmd,
    },
    {
      .command = "sntp",
      .help = "SNTP commands, enter 'sntp' for list",
      .hint = NULL,
      .func = &sntp_cmd,
    },
    {
      .command = "timezone",
      .help = "timezone <tz string>",
      .hint = NULL,
      .func = &timezone_cmd,
    },
    // List termination
    { NULL_COMMAND }
  };

  cmd_menu_register( net_cmds );
}
