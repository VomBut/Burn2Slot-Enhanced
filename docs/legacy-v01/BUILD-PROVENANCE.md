# Build provenance
- SDK extracted from the official devkitPro container, repository devkitpro/devkitarm, image manifest (linux/amd64): sha256:15b79ce75822c289538d8153da5fa7aafe5e6adc32ad8a575a197beca0f0761b.
- SDK content extracted after verifying these SHA-256 layer digests:
  - ea5d3216df1fb580c54c016ee13ff58eb965c0a0b0ef08afd8dfd5a1c03e95a8
  - 3c5026e520aeec9e208399f6d0a62098d5ee4c13d8cca97cdb9adbc6bb56a1c0
- devkitARM r68 / GCC 16.1.0, libnds 2.0.2, Calico 1.2.0, libfat-nds 2.1.0, ndstool 2.3.1.
- The top-level Makefile is adapted from the SDK's NDS hello_world template. The original custom ARM7 code is retained but not compiled; the default Calico ARM7 is used. The unused legacy BootGbaARM9 function is not compiled. Bus ownership is brokered with gbacartOpen/Close.
- Build linker uses SDK libraries. Their upstream sources and licenses: https://github.com/devkitPro/libnds , https://github.com/devkitPro/calico , https://github.com/devkitPro/libfat , https://github.com/devkitPro/buildscripts . Where available, the SDK license notices are copied to upstream/sdk-notices.
- The supplied ROM was built with make clean; make -j4, no EXPERIMENTAL_WRITE define.
- The diagnostic image only is delivered. No physical or emulator runtime result is claimed.
