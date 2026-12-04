# Security and operation

## USB console

USB accepts at most 255 bytes per command. An oversized line is discarded through the next line ending, so its prefix or suffix cannot become a separate command.

## Outgoing radio frames

Each message owns its field parser. USB, MQTT and Zigbee share the same field and payload bounds. A rejected frame never enters the transmit queue.

## MQTT frame validation

The gateway accepts a complete, non-retained JSON object on its exact transmit topic. The object must fit in 512 bytes and have a nonempty string field named `msg` containing one frame of at most 255 bytes. The gateway limits JSON nesting to eight levels before calling the parser and rejects embedded NULs, fragmented messages and incomplete JSON.

## Credentials and diagnostic output

USB input is never echoed. MQTT connection diagnostics omit the URI and credentials. Command replies contain a fixed operation label and the return status, without user-supplied arguments. The RAMSES `!V` handshake retains its original reply format.

## MQTT task ownership

Network initialisation starts the MQTT state machine once in Wi-Fi mode. The USB host task starts independently. This removes one 4 KiB task stack and duplicate reconnect attempts.

## Persistent network settings

Network setters commit NVS before reporting success. A failed write preserves the active configuration. Timezone changes apply immediately. A restart picks up the saved time server, broker credentials and network mode. USB and MQTT serialize changes, including while a new MQTT client copies its credentials.

## OTA source and version

The release repository and application filename are fixed at build time. Versions use three numeric components (0–255). Wi-Fi checks the embedded project and firmware version, and Zigbee additionally matches its container version. Both transports reject downgrades. USB recovery can reinstall earlier releases. The USB console permits repeating the current signed version with `ota force`.

## Remote management and MQTT permissions

Use a non-retained payload on `<gateway-topic>/cmd/cmd`. The supported commands are `!V`, `sntp server <host>`, `timezone <zone>`, `reset`, `ota check` and `ota install <version>`. USB provides local provisioning and radio maintenance. Home Assistant's existing radio TX and update entity remain available.

Give the gateway and Home Assistant separate authenticated broker accounts. On Mosquitto the following ACL fragment scopes a gateway account and the corresponding permissions for its HA client. Substitute the actual MQTT gateway ID and discovery object ID. Merge these topics into the HA user's existing permissions for other devices. Read-only monitors need only the RX topic; restrict publishing to TX, commands and install to the HA management account.

```text
user ramses_gateway
topic read RAMSES/GATEWAY/<id>/tx
topic read RAMSES/GATEWAY/<id>/cmd/cmd
topic read RAMSES/GATEWAY/<id>/update/install
topic write RAMSES/GATEWAY/<id>
topic write RAMSES/GATEWAY/<id>/rx
topic write RAMSES/GATEWAY/<id>/info/+
topic write RAMSES/GATEWAY/<id>/cmd/result
topic write RAMSES/GATEWAY/<id>/update/state
topic write homeassistant/update/<object_id>/config

user homeassistant
topic read RAMSES/GATEWAY/<id>/#
topic read RAMSES/GATEWAY/<id>
topic read homeassistant/update/<object_id>/config
topic write RAMSES/GATEWAY/<id>/tx
topic write RAMSES/GATEWAY/<id>/cmd/cmd
topic write RAMSES/GATEWAY/<id>/update/install
```

## MQTT memory and latency

Radio reception builds each message in a fixed stack buffer and queues QoS 1 delivery on the MQTT worker. The MQTT outbox has a 16 KiB limit. During prolonged congestion it can drop new frames so the radio task can continue. The gateway subscribes to its management topic without publishing an empty command on connection.

## Radiomonitor access

The default `monitor lan` accepts RFC 1918 IPv4 and link-local clients, plus unique-local and link-local IPv6 clients. On USB, `monitor 192.168.1.10` limits both the page and its live feed to that exact IPv4 peer. Substitute your management host or authenticated reverse proxy. `monitor off` closes both routes. Changes persist across reboots. Wi-Fi setup on the temporary access point has its own access checks. The HTTP monitor has no individual user login; other clients on an allowed network can read the radio frames. Keep the gateway off public reverse proxies unless they enforce authentication.

## Radio message pool

The free-message pool and transmit queue protect both insertion and removal with the same short critical section. Interrupt and task scheduling cannot split a queue pointer update. Clearing a returned message happens while its previous owner still has exclusive access.

## Home Assistant discovery under memory pressure

The gateway queues firmware discovery and update state only after all required JSON fields have been allocated. Home Assistant retains its last complete discovery record if the gateway temporarily runs short of memory.
