# E0470A10 driver reference

Imported from the board-supplied E0470A10_Driver_Reference, including the
E0470_epdw.bin waveform data. The scan engine uses the reference LCDCAM,
RMT, DMA and PIE implementation. Its PMIC I²C transactions and logic supply
control are delegated to SolarOS to share the existing bus and XL9535 driver.
The scan buffer is sized to the streaming ring for ordinary refreshes. The
S31 AXI DMA uses eight-byte bursts on ESP-IDF 6.1.1.

The 6.1.1 build uses the reference AXI GDMA reset fix through a build-local
SDK overlay in patches/e0470a10. The installed SDK is not modified.
