# v0.2 build provenance
SDK recovered from official devkitPro container pinned to linux/amd64 manifest
sha256:15b79ce75822c289538d8153da5fa7aafe5e6adc32ad8a575a197beca0f0761b.
Both downloaded SDK layers verified by SHA256:
- ea5d3216df1fb580c54c016ee13ff58eb965c0a0b0ef08afd8dfd5a1c03e95a8
- 3c5026e520aeec9e208399f6d0a62098d5ee4c13d8cca97cdb9adbc6bb56a1c0

Clean ARM build with devkitARM r68, GCC 16.1.0, libnds 2.0.2,
Calico 1.2.0, libfat 2.1.0 and ndstool 2.3.1. Default Calico ARM7.
GBA SRAM persistence test compiled with the same SDK, linked to libgba.
Logs: build-v02.log, gba-test-build.log, tests-v02.log, artifacts-v02.log.
No hardware or emulator result is asserted.
