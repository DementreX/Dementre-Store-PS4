# Dementre-Store-PS4
Магазин игр для PS4

## Статус разработки

0.5.0 Alpha — переносимый прототип на C++17. Linux CI: 7/7 тестов, SDL2 и libtorrent 2.0.10 успешно компилируются. Реальная P2P-загрузка и сборка PS4 PKG ещё не подтверждены.

- [Документация исходной версии](docs/ALPHA-0.5.0.md)
- [Перенос на PS4](docs/PS4-PORT.md)
- [Критерии релиза](docs/RELEASE-GATES.md)
- [GitHub Actions](https://github.com/DementreX/Dementre-Store-PS4/actions)

Каталог предназначен для авторизованных пакетов. Целевой режим работы — без обязательного внешнего сервера.

## Автообновление (0.6.0 Alpha)

[GitHub Releases updater](docs/AUTO-UPDATE.md): проверка при запуске, отдельный Ed25519 ключ, контроль SHA-256 и staging PKG. Установка на PS4 ещё не реализована. Приватный репозиторий требует отдельного публичного канала релизов или авторизации; токены в приложение не включаются.

## PS4 target checkpoint

[OpenOrbis diagnostic](docs/ORBIS-DIAGNOSTIC.md) — separate target toolchain workflow. Diagnostic binaries are not a store release.
