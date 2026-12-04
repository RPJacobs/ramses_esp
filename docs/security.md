# Security and operation

## USB console

USB accepts at most 255 bytes per command. An oversized line is discarded through the next line ending, so its prefix or suffix cannot become a separate command.

## Outgoing radio frames

Each message owns its field parser. USB, MQTT and Zigbee share the same field and payload bounds. A rejected frame never enters the transmit queue.
