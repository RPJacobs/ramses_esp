# Security and operation

## USB console

USB accepts at most 255 bytes per command. An oversized line is discarded through the next line ending, so its prefix or suffix cannot become a separate command.

## Outgoing radio frames

Each message owns its field parser. USB, MQTT and Zigbee share the same field and payload bounds. A rejected frame never enters the transmit queue.

## MQTT frame validation

The gateway accepts a complete, non-retained JSON object on its exact transmit topic. The object must fit in 512 bytes and have a nonempty string field named `msg` containing one frame of at most 255 bytes. Fragmented messages and incomplete JSON are discarded.

## Credentials and diagnostic output

USB input is never echoed. MQTT connection diagnostics omit the URI and credentials. Command replies contain a fixed operation label and the return status, without user-supplied arguments. The RAMSES `!V` handshake retains its original reply format.

## MQTT task ownership

Network initialisation starts the MQTT state machine once in Wi-Fi mode. The USB host task starts independently. This removes one 4 KiB task stack and duplicate reconnect attempts.

## Persistent network settings

Network setters commit NVS before reporting success. A failed write preserves the active configuration. Timezone changes apply immediately. A restart picks up the saved time server, broker credentials and network mode. USB and MQTT serialize changes, including while a new MQTT client copies its credentials.

## OTA source and version

The release repository and application filename are fixed at build time. Versions use three numeric components (0–255). Wi-Fi checks the embedded project and firmware version, and Zigbee additionally matches its container version. Both transports reject downgrades. USB recovery can reinstall earlier releases. The USB console permits repeating the current signed version with `ota force`.
