# OpenOrbis checkpoint

The diagnostic workflow pins OpenOrbis v0.5.3 and resolves its Linux release archive from the upstream API. This is a PS4-target compile/link probe, not the finished application. It compiles an SDL2 window, controller polling and a C++ thread, then attempts to compile the actual UI model and frontend against SDK headers separately. The output is not an installable store PKG. No package is published or auto-updated.

Inspect the diagnostic artifact logs before choosing target dependency ports. Linux libtorrent and other host libraries must not be linked into the target. Remaining gates: SDK ABI compatibility, SQLite/json-c/libxml2/curl/OpenSSL and P2P target builds, persistent data paths, authorized package installer, metadata and packaging, physical console testing. The diagnostic has not yet been run on hardware. The release tag is pinned; the archive digest is logged but not yet independently pinned.

Reference: https://github.com/OpenOrbis/OpenOrbis-PS4-Toolchain/blob/master/samples/SDL2/Makefile
