# RAMSES ESP

[English](README.md) · **Nederlands**

## deWethouder · Live radiomonitor en eerste wifi-instelling

Deze fork bouwt voort op de ESP32-C6-firmware van IMMRMKW (v0.6.1). Open in wifi-modus `http://<gateway-ip>/` op je lokale netwerk. Het adres staat ook in de USB-console zodra de gateway een DHCP-adres heeft.

De monitor toont ontvangen RAMSES-berichten, apparaatadressen, RSSI, berichtcodes, payload en beschikbaar intern werkgeheugen. Filter op apparaat-ID of code. Bij ondersteunde temperatuur- en setpointberichten verschijnen de waarden per zone-index. De radio verstuurt hiervoor geen opdrachten. De ESP houdt acht berichten kort in RAM en schrijft geen radiolog naar flash. De browser haalt nieuwe berichten elke seconde op en bewaart maximaal honderd regels in de open pagina. Bij een onderbreking of druk radioverkeer telt de pagina hoeveel berichten zij heeft gemist. De HTTP-monitor is leesbaar voor apparaten die de gateway op je LAN kunnen bereiken.

### Wifi voor het eerst instellen

1. Start een gateway zonder opgeslagen SSID in wifi-modus. Open de USB-seriële console (115200 baud). Herstart de gateway met de console open als je de opstartmelding hebt gemist.
2. Verbind je telefoon of laptop met het tijdelijke netwerk `RAMSES-xxxxxx`. Het unieke WPA2-wachtwoord staat op de regel `# Wi-Fi setup` in de USB-console. Bij een nieuwe start krijgt het instelnetwerk een nieuw wachtwoord. Laat je telefoon verbonden als die meldt dat dit netwerk geen internet heeft.
3. Open `http://192.168.4.1/`. Vul je 2,4 GHz-netwerknaam en WPA-wachtwoord in. De gateway test de verbinding. Bij een fout kun je de gegevens opnieuw invoeren.
4. Zodra de gateway een IP-adres heeft gekregen, slaat hij de gegevens op. De pagina toont het adres. Na acht seconden start de gateway opnieuw. Verbind je telefoon weer met je eigen wifi en open het getoonde adres.

Een gateway die al wifi gebruikt, opent de monitor op zijn bestaande adres. Bij een wifi-storing blijft hij zijn ingestelde netwerk proberen. MQTT, de USB-console en de aparte Zigbee-modus blijven beschikbaar zoals in de basisfirmware. Firmware-updates voor deze fork gebruiken de releases van deWethouder.

De link **Broncode op GitHub** onder het radioverkeer opent de repository. De monitor laadt zijn pagina en scripts vanaf de ESP zelf.

Vanaf v0.7.1 controleert de gateway de handtekening van draadloze updates. De MQTT-beheeropdrachten, de toegangsinstellingen van de monitor en de procedure voor een volgende release staan in [Beveiliging en beheer](docs/security.md) en [Firmware-updates](docs/firmware-updates.md).

## Upstream project

I forked the [RAMSES_ESP](https://github.com/IndaloTech/ramses_esp/) project of [IndaloTech](https://github.com/IndaloTech) such that I could make a version which would also work with the ESP32-C6 (or other single-core ESPs), built with [ESP-IDF](https://docs.espressif.com/projects/esp-idf/). If you would like to use my board, instructions for using it are found [here](https://github.com/IMMRMKW/ramses_esp/wiki).

Improvements that I made:
  - In command, the console_readline had a bug that saved the '/n' character.
  - In command, the cmd_work had a bug that would continuously print the inserted command if it was not recognized.
  - The code can now be compiled for the IDF_TARGET_ESP32C6, most config files were changed to accomodate this.
  - The SNTP
  - In ramses_network, the net_timezone function missed the tzset() function.
  - Most notably, several changes were made to cc1101 and frame.
    - cc1101 now uses CC_IOCFG0 = 0x03. This makes the GDO0 only goes high once the buffer is full, and low at CC_FIFOTHR, which is now set at 17. As a result, the ESP32 will have much more time between the interrupts given by the CC1101.
    - Also, the ESP32 will now wait until the entire message is sent, and there is a time-out in case the sending process takes too long. This ensures the CC1101 will never go to idle mode, and if this somehow still happens, the ESP32 can recover from this situation.
    - Changed CC_PKTLEN to 0x3D. The CC1101 suffers from a known bug that if in RX mode the FIFO is full, the chip hangs. I am not sure if the code ever suffered from this, but I changed it regardlessly.
  - It should now be possible to upload the software to both single and multi-core ESPs. (But I only tested this on the ESP32-C6, feel free to try this with other processors)

## Support
Buy me a coffee or purchase the board that I made for this in my [shop](https://elecram.com/products/esp32-c6-wifi-zigbee-to-855-925mhz-wireless?variant=52605637099853) or on [Tindie](https://www.tindie.com/products/elecram/esp32-c6-wifizigbee-to-855-925mhz-wireless/).

<a href="https://www.buymeacoffee.com/immrmkw" target="_blank"><img src="https://cdn.buymeacoffee.com/buttons/default-orange.png" alt="Buy Me A Coffee" height="41" width="174"></a>
