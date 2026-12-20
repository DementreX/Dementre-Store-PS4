# Результаты проверки 0.7.0 Alpha 2

**Разрешена ручная установка для испытаний. Статус 1.0.0 — BLOCKED.** Сборка для PS4 прошла проверки формата. Физических результатов для этой версии пока нет.

[Предварительный выпуск](https://github.com/DementreX/Dementre-Store-PS4/releases/tag/v0.7.0-alpha.2) · [Скачать Preview](https://github.com/DementreX/Dementre-Store-PS4/releases/download/v0.7.0-alpha.2/Dementre-Store-PS4.pkg) · [SHA256SUMS](https://github.com/DementreX/Dementre-Store-PS4/releases/download/v0.7.0-alpha.2/SHA256SUMS) · [Протокол испытаний](PS4-TESTING.md)

## Привязка к исходному коду

- Тег v0.7.0-alpha.2 указывает на [0eab36baa05678f87e28a1d21c66d30ad2e15843](https://github.com/DementreX/Dementre-Store-PS4/commit/0eab36baa05678f87e28a1d21c66d30ad2e15843). [История разработки](https://github.com/DementreX/Dementre-Store-PS4/commits/development/orbis-first) продолжена после сборки.
- [OpenOrbis 0.5.3 и LLVM 18](https://github.com/DementreX/Dementre-Store-PS4/actions/runs/50640404232) собрали [магазин](https://github.com/DementreX/Dementre-Store-PS4/actions/runs/50640404232/artifacts/17371413231). В [отчёте сборки](https://github.com/DementreX/Dementre-Store-PS4/actions/runs/50640404232/artifacts/17371228328) сохранены ревизия, SFO, перечень импортов и сведения о библиотеках. [Копия размеров и хешей архивов CI](audit/alpha2-build-info.txt) относится к этому запуску. Строка x86_64-pc-linux-gnu в выводе clang описывает среду компилятора. Целевой код прошёл компоновку для Orbis.
- [Дополнительные тесты на Linux](https://github.com/DementreX/Dementre-Store-PS4/actions/runs/50640404303/job/156259086450) прошли 15 из 15 за 5,21 с. Проверка BitTorrent использовала два локальных клиента. Для Orbis [перенос ещё заблокирован](TORRENT.md).
- [Проверка формата аппаратных отчётов](https://github.com/DementreX/Dementre-Store-PS4/commit/54607c24da25156effd3f695fc24a5944f31888a) добавлена после публикации. Четыре локальных теста на искусственных данных прошли. [Матрица](audit/alpha2-readiness.json) построена по скачанному PKG без отчётов с устройств.

## Файлы и проверка

| Файл | Байт | SHA-256 |
|---|---:|---|
| Dementre-Store-PS4.pkg | 15 532 032 | `24ad37c57fae61d539679bc2f6012f44f2e70acd635c23a7a14938d14d193525` |
| eboot.bin внутри Preview | 12 743 888 | `635ef8caca75313aa9847172434699da3512763db326d6b8a7d79c46fb36ecc1` |
| SHA256SUMS | 89 | `6e67f7bf8be302c5052220174f8ce9c2ac7c538ca6db7c2a92de111e98fe7f99` |
| Dementre-Inventory-Test.pkg, отдельный эксперимент | 6 619 136 | `9dfa5136a60fc5375a0ac26dc0245edc6f81e4de4af4e4338592c363a6c0bec1` |

Файл Preview скачан без входа в GitHub. Он побайтно совпал с артефактом CI и прошёл sha256sum -c SHA256SUMS. PkgTool.Core проверил хеши, заголовок и подписи отладочного формата. После извлечения сверены SFO, доверенные открытые ключи, данные каталога и уведомления зависимостей. Идентификатор IV0000-DMTR00700_00-DEMENTRESTORE000 и APP_VER 01.01 относятся к Preview. R37 с DMTR00600 остаётся отдельной программой. Подписанного владельцем манифеста обновления у этого выпуска нет. Контрольная сумма сама по себе не подтверждает авторство.

[Отдельная программа инвентаризации](https://github.com/DementreX/Dementre-Store-PS4/actions/runs/50640404232/artifacts/17370769800) имеет ID DMTR00701. Её проверка контейнера пройдена. При первом запуске магазина она не нужна. В четырёх [исторических журналах](HISTORICAL-LOGS.md) последняя запись относится к AppInst Initialize. До отдельной проверки на PS4 сохраняется риск вылета. В самом Preview импорта AppInstUtil нет.

## Решение о готовности

Сначала требуются [тесты на консоли](PS4-TESTING.md), включая повторный запуск, сохранение БД, работу ScePad, HTTPS, возобновление загрузки и экспорт диагностики. Fat, Slim и Pro с 12.00 и 12.02 имеют статус NOT TESTED. Исторические журналы не засчитываются для нового пакета.

Остаются [обязательные условия](RELEASE-GATES.md), включая нативный P2P, подтверждённую установку, версии установленных приложений, замеры ресурсов и полный цикл подписанного обновления. Проверенные PKG передаются в /data/pkg для ручной установки. Передача файла не означает успешную установку.
