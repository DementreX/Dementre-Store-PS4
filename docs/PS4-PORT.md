# PS4 target — implementation gap

Target: PS4 Fat/Slim/Pro with GoldHEN, FW 12.02 first. The current build is a Linux C++17 prototype, not an Orbis executable. Do not rename the Linux binary to eboot.bin or .pkg.

## Port gates

1. Install and pin the OpenOrbis toolchain and compatible libraries. Reference: https://github.com/OpenOrbis/OpenOrbis-PS4-Toolchain and its SDL2 sample. Cross-compile sqlite3, json-c, libxml2, libcurl, OpenSSL and the C++ runtime. The current Linux flock and filesystem APIs need verification/replacement on Orbis.
2. The 0.4.0 source now includes an in-process C++ store service and an SDL2 front end (`src/sdl_frontend.cpp`), with game controller polling. Adapt and verify it against OpenOrbis SDL2. Do not rely on Python or subprocesses on PS4. Map DualShock controls and implement console-safe text input, graphics, lifecycle, and writable paths. Test C++ filesystem and TLS certificate loading.
3. Evaluate the PS4-native torrent engine or a compatible port of libtorrent. Test metadata, network, disk limits, resume and shutdown. Current optional libtorrent adapter is not compiled or verified in this environment.
4. Provide a platform package installation adapter for authorized homebrew packages, validate real PKG metadata and trust before invoking the platform installer. Only mark installation complete after a confirmed platform result. Never equate four header bytes or SHA-256 with full authenticity.
5. Create Orbis executable and package using the actual SDK tools, validated SFO/GP4/assets, then test on physical PS4 12.02. Test cancel, full disk, malformed content, network interruption, sleep, shutdown, reboot, unsupported package, and background restrictions.

The first release is not complete until these gates pass. No automatic installation, persistent background service, verified PS4-native build, or PS4 package is included in this archive. The SDL2 frontend is a Linux-tested prototype. There is no own network server; HTTPS source synchronization and torrent transfer still depend on external data providers/peers.


## 0.4.0 port checkpoint

- Official upstream SDL2 Makefile: https://github.com/OpenOrbis/OpenOrbis-PS4-Toolchain/blob/master/samples/SDL2/Makefile
- The application core is now a static library. No `fork`, `exec` or Python is needed by `dementre_sdl`.
- The `DEMENTRE_ORBIS` conditional selects `/data/DementreStore`; this is an intended path only, not a validated Orbis sandbox path. No PS4 build flag or fake package is shipped.
- Run `tools/check_ps4_sdk.sh` with `OO_PS4_TOOLCHAIN` pointing to an installed SDK. It reports basic SDK availability; passing it does not prove dependencies or ABI compatibility.
- On a real SDK use the upstream SDL2 sample and its exact SDK revision as the linker/package template. Verify official headers and compile the app core against target-specific dependencies, not host `.so` files. Validate SDL game-controller mapping or implement an Orbis pad adapter. Verify SDL text entry, Cyrillic, filesystem access, certificate store, thread support and teardown before enabling network operations. Test the installer separately with authorized Homebrew.
