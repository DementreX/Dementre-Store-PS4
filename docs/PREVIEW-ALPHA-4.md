# Проверка 0.7.0 Alpha 4

[Тестовый выпуск](https://github.com/DementreX/Dementre-Store-PS4/releases/tag/v0.7.0-alpha.4) · [Ревизия 93d4bd5](https://github.com/DementreX/Dementre-Store-PS4/commit/93d4bd5ef0c3e557e78722356533beae3db69b79) · [Матрица устройства](audit/alpha4-readiness.json) · [Проверка на консоли](PS4-TESTING.md)

**Статус 1.0.0 — BLOCKED.** Alpha 4 предназначена для ручной установки. Тестовая сборка DMTR00700 с APP_VER 01.03 не проверена на физической консоли. Прохождение сборки не подтверждает установку. Сохраняйте имеющиеся данные Preview.

## Основание для повторного прогона

На PS4 Slim с 12.00 и GoldHEN 2.4b18.10 в [предыдущей Alpha 3](PREVIEW-RESULTS.md#аппаратный-прогон-alpha-3) успели завершиться 12 проверок. Из них 11 прошли, а для свободного места не удалось получить данные. Пользователь сообщил о вылете. До остановки сохранён идентификатор tls_ca, точная причина пока неизвестна. На экране было видно окно в центре с широкими полями.

| Изменение | Что проверить на PS4 |
|---|---|
| [Размер окна](https://github.com/DementreX/Dementre-Store-PS4/commit/6ce4998) | Изображение до краёв, видны подсказки, в журнале совпадают размер дисплея и вывод |
| [Системная запись и свободное место](https://github.com/DementreX/Dementre-Store-PS4/commit/aa6a942) | В отчёте space указаны свободные МиБ или код отказа |
| [Доступ к данным](https://github.com/DementreX/Dementre-Store-PS4/commit/5eecb55) | Проверить права рабочих файлов, mode-errors и mode-skipped. Режим 0777 допускает изменение данных другими процессами |
| [Поток libkernel](https://github.com/DementreX/Dementre-Store-PS4/commit/431aa90) | Сохраняется отзывчивость кнопок, видна метка worker-sce либо код выбора альтернативного пути |
| [Диагностика CA](https://github.com/DementreX/Dementre-Store-PS4/commit/6012003) | После проверки есть итоговый JSON. При сбое сверить active_test и active_step |
| [Сеть](https://github.com/DementreX/Dementre-Store-PS4/commit/308cebe) | Системный запрос GitHub, ETag, пауза и возобновление разрешённой загрузки, метки fetch-sce или fetch-curl |

## Проверки сборки

- [Сборка ветки](https://github.com/DementreX/Dementre-Store-PS4/actions/runs/50845193541) и [сборка тега](https://github.com/DementreX/Dementre-Store-PS4/actions/runs/50845366371) относятся к одной ревизии. Применяются OpenOrbis 0.5.3, LLVM 18 и целевые статические библиотеки. [Системные вызовы](NATIVE-API.md) и [зависимости](PS4-PORT.md).
- [Дополнительные проверки по тегу](https://github.com/DementreX/Dementre-Store-PS4/actions/runs/50845366553/job/156928074034) включали 18 тестов CTest и 6 проверок обработки отчётов. Отдельно проверены полноэкранные окна 1280×720 и 1920×1080 в виртуальных дисплеях, на программной поверхности проверено заполнение всех пикселей. На локальном стенде рассмотрены главная, поиск, диагностика и карточка OpenTyrian. Покрытие экрана проверялось без подключения телевизора.
- Тест сетевых ответов использует подготовленные данные. Контроль TLS, отклонение неверного сертификата и имени, перенаправления, обрывы и диапазоны libcurl проверены на локальном сервере. Тест передачи BitTorrent выполнен на хосте. Доступность протокола на PS4 остаётся BLOCKED.

## Публичный пакет

[Скачать PKG](https://github.com/DementreX/Dementre-Store-PS4/releases/download/v0.7.0-alpha.4/Dementre-Store-PS4.pkg) · [SHA256SUMS](https://github.com/DementreX/Dementre-Store-PS4/releases/download/v0.7.0-alpha.4/SHA256SUMS) · [Журнал публикации](https://github.com/DementreX/Dementre-Store-PS4/actions/runs/50845366371/job/156929837796)

| Файл | Байт | SHA-256 |
|---|---:|---|
| Dementre-Store-PS4.pkg | 15 597 568 | `2b5d5f679ab34c6f3bc340f60fee53095ab60b677a5c322c2c083865fa03d0a6` |
| SHA256SUMS | 89 | `5be9c38be45c279e2768f2235b17e743c897f767880f4bbaf92add8457707c32` |
| Встроенный eboot.bin | 12 829 264 | `dd87e403abde00d581ef6520b9b809240f2a97b51cab038c1e1b761027541532` |

Оба вложения скачаны без входа в GitHub. Проверены контрольные суммы архивов Actions. Публичный пакет побайтно совпал с пакетами [сборки ветки](https://github.com/DementreX/Dementre-Store-PS4/actions/runs/50845193541/artifacts/17455679752) и [сборки тега](https://github.com/DementreX/Dementre-Store-PS4/actions/runs/50845366371/artifacts/17457731870). Контрольные суммы библиотек и обоих исполняемых файлов совпали в двух отчётах CI. Предварительная локальная сборка с ранее скомпилированными зависимостями имеет другой хеш. Для проверки на консоли используется только опубликованный пакет.

После загрузки выполнены pkg_validate и повторная распаковка. Сверены идентификаторы SFO, ревизия и версия в SELF, хеш SELF, значок, открытые ключи, данные каталога, лицензионный текст и модули SDK. Отдельно проверены подпись Ed25519 встроенного каталога и загрузка 145 сертификатов из извлечённого файла на стенде. Проверка контейнера и SHA-256 не удостоверяет личность издателя. Это предварительный выпуск без подписанного владельцем манифеста обновления. На момент проверки Latest указывал на v0.6.31.

[Отчёт CI](https://github.com/DementreX/Dementre-Store-PS4/actions/runs/50845366371/artifacts/17456393239) · [Архивы библиотек и их размеры](audit/alpha4-build-info.txt) · [Импорты магазина](audit/alpha4-store-imports.json) · [Импорты отдельного теста](audit/alpha4-inventory-imports.json)

У магазина 183 импорта, из них 134 из libkernel, 16 из libSceHttp, 9 из libSceVideoOut, 5 из libScePad. Импорта AppInstUtil в магазине нет. У [Inventory Test](https://github.com/DementreX/Dementre-Store-PS4/actions/runs/50845366371/artifacts/17456983732) 131 импорт. Проверена контрольная сумма отдельного контейнера из Actions (6 619 136 байт, SHA-256 `7e1f0cfeb7fd206b55b5b17a1cede40ab3ab69620b6e45b72d895a2bf46f3b3b`). При прогоне Preview отдельное приложение не требуется.

До [выполнения критериев](RELEASE-GATES.md) остаются проверка на телевизоре и физической консоли, повтор диагностики, проверка прав, нативной сети, паузы и выхода. Прямая установка, управление установленными приложениями, P2P на Orbis, подписанное обновление и сон остаются открытыми задачами.
