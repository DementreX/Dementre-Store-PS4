# Dementre Store PS4

## Target
Native PS4 homebrew storefront for GoldHEN environments, with Russian UI and controller navigation. Distribute only homebrew, freely licensed content and packages authorized by their rights holders.

## Modules
- UI: catalog, search, details, download queue, settings.
- Catalog: normalized JSON manifest, source adapters, license and provenance metadata.
- Downloads: resumable HTTPS and optional BitTorrent for authorized content; storage checks, cancellation, SHA-256 verification.
- Installation: platform adapter for supported packages, explicit confirmation and error handling.
- Updates: GitHub Releases, version comparison, signed manifest verification, staged download and rollback strategy.
- Platform: OpenOrbis toolchain candidate; validate actual SDK compatibility before packaging.

## Milestones
1. Host-testable catalog and queue core.
2. PS4 rendering and controller input.
3. Authorized source adapters and download integration.
4. Package installation and update integration.
5. CI, console testing and release.

No PS4 binary or hardware compatibility has been verified yet.
