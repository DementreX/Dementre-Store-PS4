# OpenOrbis target status

Dementre Store 0.6.0 Alpha — target integration, not a released PS4 PKG.

## Verified build checkpoints

- OpenOrbis v0.5.3 with LLVM 18. The downloaded SDK archive is checked against the SHA-256 recorded from the successful extraction run. This is a fixed digest, not a separate verification of publisher identity.
- SDL2 and C++17: diagnostic ELF, OELF and eboot.bin generated; actual UI model and SDL frontend object files compiled.
- SQLite 3.50.4 and json-c 0.18: target static libraries compiled and linked into a diagnostic executable.
- libxml2 2.15.4: target static library compiled and linked into the HTML diagnostic.
- Successful data/HTML build: https://github.com/DementreX/Dementre-Store-PS4/actions/runs/50220306668

None of these binaries has been executed on physical PS4 hardware yet.

## HTTPS target

OpenSSL 3.5.10 and libcurl 8.24.0 are built from version-pinned archives with SHA-256 checks in tools/orbis_net_probe.sh. Initial OpenSSL build failed in bss_dgram.c due to incompatible IPv6 structure macros in the SDK. The revised configuration excludes datagram BIO, DTLS, QUIC and async engine support; libcurl is configured for IPv4 HTTP/HTTPS only. This deliberately does not enable HTTP/3. TLS peer and hostname verification, cryptographically secure entropy, SHA-256 and Ed25519 must remain enabled.

The diagnostic invokes RAND_bytes and tests Ed25519 signing/verification and TLS initialization when run; CI currently compiles and links but cannot execute an Orbis binary. Real entropy, DNS, sockets, HTTPS and certificate failures must be checked on the console. Do not work around failures by disabling verification or substituting a predictable random source.

The final package must contain a maintained CA trust bundle at the configured path /app0/ssl/cacert.pem (or an explicitly validated equivalent path). Its origin, license, checksum and renewal process must be recorded before release. Missing or invalid CA data must fail closed.

## Store integration

tools/orbis_store_probe.sh compiles the actual store, site_parser, updater, ui_model and sdl_frontend sources using target static libraries only. The first target integration is intentionally built without DEMENTRE_TORRENT. It must not be distributed as the complete store. No native package installer or restart/update installation backend exists yet.

Remaining gates: native TLS and store link, writable data path and filesystem locking, real network and controller execution, native P2P backend, authorized PKG installation, package metadata/assets and physical PS4 testing. The private development repository is not an anonymous release channel. No package is published or automatically installed.

Reference: https://github.com/OpenOrbis/OpenOrbis-PS4-Toolchain/blob/master/samples/SDL2/Makefile
