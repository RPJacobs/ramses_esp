/********************************************************************
 * ramses_esp
 * ota_cmd.c
 *
 * (C) 2023 Peter Price
 *
 * OTA Commands
 *
 */
#include "cmd.h"
#include "ota_cmd.h"
#include "ramses_ota.h"

/*********************************************************
 * Version command
 */
static int ota_cmd_version( int argc, char **argv ) {

  return argc == 2 ? ota_set_version(argv[1]) : ESP_ERR_INVALID_ARG;
}

/*********************************************************
 * Start command
 */
static int ota_cmd_start( int argc, char **argv ) {

  return ota_start_version(NULL, 0);
}

static int ota_cmd_force( int argc, char **argv ) {

  return ota_start_version(NULL, 1);
}

/*********************************************************
 * Top Level command
 */
static esp_console_cmd_t const ota_cmds[] = {
  {
    .command = "version",
    .help = "Set OTA <version>",
    .hint = NULL,
    .func = ota_cmd_version,
  },
  {
    .command = "start",
    .help = "Start OTA",
    .hint = NULL,
    .func = ota_cmd_start,
  },
  {
    .command = "force",
    .help = "Force OTA",
    .hint = NULL,
    .func = ota_cmd_force,
  },
  // List termination
  { NULL_COMMAND }
};

static int ota_cmd( int argc, char **argv ) {
  return cmd_menu( argc, argv, ota_cmds, argv[0] );
}

void ota_register(void) {
  const esp_console_cmd_t ota[] = {
    {
      .command = "ota",
      .help = "OTA commands, enter 'ota' for list",
	  .hint = NULL,
	  .func = &ota_cmd,
    },
	{ NULL_COMMAND }
  };

  cmd_menu_register( ota );
}
