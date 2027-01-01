+++
id = "meshtastic"
title = "Meshtastic messaging"
section = "service"
summary = "Meshtastic channel text and node discovery over a local LoRa packet radio"
aliases = ["meshtastic.job", "command.meshtastic"]
keywords = "meshtastic lora radio messages chat contacts channel aes psk"
packages_any = ["service_radio"]
+++
# Meshtastic messaging

Install the optional [Meshtastic bundle](https://github.com/vulcanlogic/solaros-meshtastic)
on supported ESP32-S3, ESP32-P4 and ESP32-S31 devices with PSRAM and an attached
LoRa packet radio. The bundle includes a `meshtastic` command, a `meshtastic`
background job and a discoverable `messaging-meshtastic` provider library.
Firmware builders can enable the `meshtastic` flavor group to compile the same
components into flash using the sibling module checkout.

In Messages, choose **Add instance → Meshtastic radio**. Select the radio,
regional radio profile, channel name, display name and optional base64 channel
PSK. The node number is generated at creation and saved with the instance.
Start its worker from Connections, or use the shell.

```text
pkg install meshtastic
messages add meshtastic field radio0 meshtastic-eu868 LongFast
job start meshtastic
messages join field #LongFast
messages conversations
messages send <conversation-id> hello
meshtastic status
job stop meshtastic
```

The module supplies the `meshtastic-eu868` LongFast preset (869.525 MHz, 250 kHz,
SF11, CR 4/5, preamble 16, sync word 0x2b and 14 dBm). Other compatible LoRa
settings can be supplied as saved SolarOS radio profiles. Use a profile allowed
in your region and matching your peers. Meshtastic owns the selected radio
until its worker is stopped.

Use Messages settings to change the channel PSK. The public default key is
used when the PSK is empty. Private channels accept base64 16- or 32-byte
keys. `messages configure NAME RADIO PROFILE [CHANNEL] [PSK]` changes a
stopped instance. Use the GUI secret field for private keys. NodeInfo appears
in Contacts and legacy shared-channel direct conversations can be opened via
`messages query NAME !12345678` or a discovered contact.

This provider supports ordinary channel text and NodeInfo. Send up to 233
UTF-8 bytes. Sent status indicates completion at the radio. Legacy AES-CTR
channel packets do not authenticate the sender. The provider does not yet
implement PKI direct messages, AEAD channels, compressed text, routing/repeating,
telemetry, MQTT or a BLE companion transport.

## Quick reference

| Command | Effect |
| --- | --- |
| `pkg install meshtastic` | Install the Meshtastic provider bundle. |
| `messages add meshtastic NAME RADIO PROFILE [CHANNEL] [PSK]` | Save a radio instance. |
| `messages configure NAME RADIO PROFILE [CHANNEL] [PSK]` | Change a stopped instance. |
| `job start meshtastic` | Start configured radio workers. |
| `messages join NAME #CHANNEL` | Open the configured channel. |
| `messages query NAME !NODE` | Open a compatible shared-channel direct conversation. |
| `meshtastic status` | List the radio instances and their state. |
| `job stop meshtastic` | Stop workers and release their radios. |
