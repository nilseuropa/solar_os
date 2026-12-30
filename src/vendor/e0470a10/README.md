# E0470A10 driver reference

Imported from the board-supplied E0470A10_Driver_Reference, including the
E0470_epdw.bin waveform data. The scan engine uses the reference LCDCAM,
RMT, DMA and PIE implementation. Its PMIC I²C transactions and logic supply
control are delegated to SolarOS to share the existing bus and XL9535 driver.
Each complete waveform phase is prepared in PSRAM, written back to memory,
and transferred directly by S31 AXI DMA using 64-byte bursts. The driver
waits for both DMA completion and the display's final latch. This avoids
relying on interrupt-driven four-line refills during a scan.

The 6.1.1 build uses the reference AXI GDMA reset fix through a build-local
SDK overlay in patches/e0470a10. The installed SDK is not modified.
