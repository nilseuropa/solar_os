# MeshCore for SolarOS

Use MeshCore in Chat, Messages, and Contacts on supported ESP32-S3 builds with
PSRAM. The `meshcore` job uses a configured LoRa packet radio and also supports
peer-bound byte streams. The `meshcore-ble` job connects to a separate MeshCore
companion device over BLE.

Install the module with `pkg install meshcore`. Start the radio job with
`job start meshcore RADIO PROFILE` or the BLE job with
`job start meshcore-ble ADDRESS TYPE`. The available jobs depend on the board
and firmware flavor.

See the [MeshCore manual](../../doc/manual/meshcore.md) for radio profiles,
companion pairing, named instances, and stream setup.
