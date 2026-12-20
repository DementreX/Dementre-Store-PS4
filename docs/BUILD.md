# Сборка для PS4

Основной маршрут — [OpenOrbis PS4 Preview](../.github/workflows/orbis-probe.yml) на Ubuntu 24.04. Нужен исходный репозиторий с историей Git для определения SHA и времени. Сборка использует LLVM 18 и OpenOrbis 0.5.3. Скрипты сверяют SHA-256 скачиваемых архивов и набора сертификатов.

```bash
set -euo pipefail
bash tools/prepare_orbis.sh
set -a
source build-orbis-probe/host/paths
set +a
python3 tools/native_api.py > openorbis.json
bash tools/orbis_data_probe.sh
bash tools/orbis_xml_probe.sh
bash tools/orbis_net_probe.sh
bash tools/orbis_store_probe.sh
python3 tools/orbis_package.py
python3 tools/orbis_package.py --inventory
(cd build-orbis-probe/package && sha256sum -c SHA256SUMS)
(cd build-orbis-probe/inventory-package && sha256sum -c SHA256SUMS)
```

Команды запускаются из корня проекта в чистом каталоге. Версии пакетов хоста и необходимые утилиты указаны в workflow. PkgTool.Core требует совместимую с его .NET библиотеку SSL хоста, изолированную в каталоге сборки. Она не линкуется с приложением. Исходники SQLite, json-c, libxml2, OpenSSL и libcurl компилируются для x86_64-pc-freebsd12-elf с sysroot OpenOrbis. CMake из корня создаёт лишь вспомогательную сборку хоста.

Конвейер проверяет архитектуру ELF, тип Orbis OELF, SELF eboot.bin, системные импорты, SFO, перечень GP4, подпись списка homebrew, контейнер и хеш каждого извлечённого файла. Сохраняются два артефакта с PKG и отчёт. Время GP4 берётся из Git. Полная побайтовая воспроизводимость независимых запусков PkgTool не подтверждена. Пользуйтесь SHA256SUMS конкретной сборки.

Веточная сборка не публикует релиз. Только тег v0.7.0-alpha.3 в основном репозитории допускает отдельное задание предварительной публикации с правом записи. Стабильного автоперехода нет. Отдельный физический прогон с фиксацией результата обязателен для оценки готовности.

## Вспомогательные тесты

```bash
cmake -S . -B build -DDEMENTRE_SDL=ON -DDEMENTRE_TORRENT=ON
cmake --build build --parallel 2
ctest --test-dir build --output-on-failure
```

Для HTTPS и двух сеансов libtorrent нужен локальный loopback. Набор не является условием успешной компоновки Orbis. Матрица и формат фактических проверок приведены в [PS4-TESTING](PS4-TESTING.md).

После Alpha 3 в tools/orbis_package.py добавлен контроль всех динамических импортов ELF. Для каждой цели создаётся imports.json с SHA-256 ELF, SELF и распределением имён по заглушкам SDK. Проверка отклоняет неоднозначные и отсутствующие имена, а также несовпадение встроенной Git-ревизии ELF и SELF с текущим HEAD. После смены ревизии запустите компиляцию заново. Отчёт сохраняется в артефактах сборки. Он не подтверждает ABI прошивки.

При сравнении двух сборок 6a6f728 в GitHub Actions обнаружено разное значение built on в OpenSSL. В рабочей ветке после Alpha 3 скрипт tools/orbis_net_probe.sh задаёт SOURCE_DATE_EPOCH по времени коммита и проверяет метку в итоговом архиве libcrypto.a. Это метаданные компилятора. Источник случайных чисел приложения и проверка срока сертификатов от этой метки не зависят. Для сравнения используйте чистые рабочие каталоги с одинаковым путём, одинаковые инструменты, одну ревизию и разные запуски.
