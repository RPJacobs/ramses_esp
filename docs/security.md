# Security and operation

## USB console

USB accepts at most 255 bytes per command. An oversized line is discarded through the next line ending, so its prefix or suffix cannot become a separate command.

## Outgoing radio frames

Each message owns its field parser. USB, MQTT and Zigbee share the same field and payload bounds. A rejected frame never enters the transmit queue.

## MQTT frame validation

The gateway accepts a complete, non-retained JSON object on its exact transmit topic. The object must fit in 512 bytes and have a nonempty string field named `msg` containing one frame of at most 255 bytes. Fragmented messages and incomplete JSON are discarded.
