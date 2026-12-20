> Архивное состояние 0.6.0. Актуальный статус находится в [DEVELOPMENT-STATUS](DEVELOPMENT-STATUS.md), сборка в [BUILD](BUILD.md).

# Codex handoff — Dementre Store PS4

## Mission
Continue the existing project in DementreX/Dementre-Store-PS4 from main, not a rewrite. Current version 0.6.0 Alpha. Target: PS4 Fat/Slim/Pro with GoldHEN, initially firmware 12.02. Standalone native homebrew catalog, direct HTTPS and P2P downloads of authorized packages, local SQLite, HTML metadata providers, controller UI, verified package installation and signed GitHub Releases self-update. No mandatory external backend, accounts, or cloud DB. Keep source repository private. Do not embed tokens or private signing keys. No unrelated repository changes.

## Verified baseline
Base code commit 6000f59f62bef9897a4ff8ddeb3feb9cb9ee491c. Linux CI compiled SDL2 and libtorrent 2.x and passed 8/8 test suites including signed update. OpenOrbis v0.5.3 with LLVM 18 builds diagnostic ELF/OELF/eboot.bin and actual UI objects. SQLite 3.50.4, json-c 0.18 and libxml2 2.15.4 target libraries compiled and linked in separate diagnostics (https://github.com/DementreX/Dementre-Store-PS4/actions/runs/50220306668). No hardware execution, complete native store executable, installable store PKG or native P2P validation yet.

## Immediate blocker
Latest checked run https://github.com/DementreX/Dementre-Store-PS4/actions/runs/50221770056 failed in OpenSSL 3.5.10: include/openssl/byteorder.h:62 fatal error 'sys/endian.h' file not found (job 154890764603). The earlier strerror_r compile failure is past this point. OpenSSL treats the compiler target as FreeBSD, but SDK lacks that header. Inspect the pinned upstream source and SDK; prefer guarding the optimized BSD endian branch on header availability so the library's existing portable bytewise fallback remains active (or use verified equivalent). Do not globally undefine platform macros, suppress type errors or weaken cryptography. Verify known endian test vectors and crypto correctness. Preserve existing checksum verification of downloaded archives and reproducibility.

## Work sequence
1. Inspect main, CI logs and existing docs. Fix target OpenSSL build in tools/orbis_net_probe.sh with narrowly scoped, auditable patches. Preserve secure RNG, TLS peer/hostname checks, Ed25519 and SHA-256. No predictable entropy fallback. Initial target is IPv4 HTTPS over TCP, no DTLS/QUIC.
2. Build target libcurl and diagnose remaining SDK ABI/symbol issues. Confirm static link of net_probe.c; distinguish compile/link from hardware execution. Include a maintained CA bundle with documented source/license/checksum and proper console path. Test real DNS, TLS, invalid certificate rejection and entropy on physical hardware when available.
3. Link actual core and SDL frontend via tools/orbis_store_probe.sh. Resolve target filesystem, lock, network initialization and runtime differences. Keep Linux regression tests passing.
4. Port libtorrent and dependencies to Orbis; test transfers with controlled legal/homebrew fixtures, including integrity verification, interrupted downloads, safe paths and queue recovery. Do not label disabled torrent builds complete.
5. Implement a native installer adapter for authorized PKGs and self-update installation/restart with verified signed manifest, SHA-256, version, app identity, compatibility and safe recovery. Preserve catalog and settings. Add native UI, localization, and real package identity/assets as needed.
6. Build a genuine installable store PKG using OpenOrbis packaging tools, not just diagnostic eboot.bin. Maintain separate test builds and release artifacts. Add automated CI and release gates; do not publish stable v1.0.0 without physical PS4 validation. A private GitHub Releases channel cannot be accessed anonymously; use a separate public release-only repo after owner authorization or an approved authenticated approach, no embedded secrets.
7. Document exact reproducible commands, actual CI results, hardware test instructions and remaining blockers. Continue through independent steps without repeated confirmations; use normal review/merge flow and request user input only for unavoidable external access or hardware validation. No fake success or fabricated releases.

## Relevant files
.github/workflows/orbis-probe.yml, .github/workflows/build.yml, tools/orbis_probe.sh, tools/orbis_data_probe.sh, tools/orbis_xml_probe.sh, tools/orbis_net_probe.sh, tools/orbis_store_probe.sh, ps4/net_probe.c, src/store.cpp, src/site_parser.cpp, src/torrent.cpp, src/updater.cpp, src/ui_model.cpp, src/sdl_frontend.cpp, docs/ORBIS-DIAGNOSTIC.md, docs/AUTO-UPDATE.md, docs/RELEASE-GATES.md.

## Completion criteria
Verified native complete application build; actual PKG artifact; successful Linux CI; documented physical PS4 tests for launch, controller, storage, metadata, HTTPS and P2P, verified installation and signed updates. If hardware or credentials are unavailable, report the exact remaining gate and do not claim a stable release.
