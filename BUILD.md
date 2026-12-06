# Подготовка сборки

Это исходники платформенной части сборки 179 для ZX Evolution VDAC4.
Сторонний движок и игровые данные в Git не включены; автоматической загрузки
игровых ассетов нет.

## Внешние компоненты

- OpenHMM2 / fheroes2 1.1.17 с используемыми изменениями PortBridge.
- Xtensa ESP32-S3 GCC, ESP-IDF и SDK VDAC4.
- SDL2 headers; MSVC и Windows SDK для инструментов и стендов ПК.
- zlib, PIC runtime GCC и прочие компоненты, перечисленные в `THIRD_PARTY.md`.
- Собственные игровые данные для локального формирования DAT и заставки.

`tools/compile_probe.py` принимает пути через переменные среды:

```powershell
$env:HMM2_OPENHMM2_SRC = 'E:/external/OpenHMM2/src'
$env:HMM2_XTENSA_BIN = 'E:/tools/xtensa-esp32s3-elf/bin'
$env:HMM2_SDL_INCLUDE = 'E:/external/SDL2/include'
$env:HMM2_STAGE1_BASE = 'E:/build/hmm2-stage1'
```

Другие скрипты содержат пути существующего Windows-окружения; перед первым
запуском настройте пути к SDK VDAC4, MSVC, Windows SDK и PIC runtime в скриптах.

## Основные этапы

1. Предоставить внешнюю копию OpenHMM2 и остальные зависимости.
2. Сгенерировать `main/hmm_objects.inc` из определений объектов внешнего движка:
   `python tools/build_stage1_object_table.py`. Это генерируемая таблица, в Git её нет.
3. Подготовить платформенные изменения и скомпилировать:
   `python tools/build_stage1.py --packed --compile-only`.
4. Связать ELF: `$env:HMM2_MODULE_ON_USB = '1'`, затем
   `python tools/link_stage1.py --lto-partitions 6 --lto-jobs 1 --compact-branches`.
   ELF больше кэша модулей ESP; без переменной проверка размера остановит связывание.
5. Загрузчик Z80 и DAT подготавливаются отдельно соответствующими инструментами
   из `tools/`. Для загрузочной картинки `tools/make_loader_picture.py` нужны
   локальные изображения и палитра; они намеренно не опубликованы.

Из-за зависимости от внешней копии движка и установленного SDK этот репозиторий
не является самостоятельным комплектом всех входных файлов сборки.
Готовые ELF/SPG и структура SD-карты опубликованы в `_SD/`.
DAT, отдельные игровые изображения и журналы стендов остаются локальными.

## Проверки повторного использования фона и запросов SD

После настройки MSVC, Windows SDK и SDK VDAC4:

```powershell
$env:HMM2_STAGE1_BASE = 'E:/build/hmm2-checks'
python tests/test_ring_copy.py
python tests/test_graphics_requests.py
```

Проверки собирают действующие `hmm_ring_copy.inc` и `hmm_io.c`: завершение
копирования, освобождение страниц при исключении, неверный источник, границы
пересылок и номера ответов. Для сравнения с прежним IO можно задать
`HMM2_GRAPHICS_IO_REFERENCE_SOURCE` — путь к версии `hmm_io.c` с запросами 8 КиБ.
Z80-проверка `tests/test_fix5_graphics.py` требует предварительно собранного
загрузчика и FAT32-стенда в `HMM2_STAGE1_BASE`.

## Проверки изменений 135–138

```powershell
$env:HMM2_STAGE1_BASE = 'E:/build/hmm2-checks'
python tests/test_build138_units.py
python tests/test_ring_copy.py
python tests/test_graphics_requests.py
```

Первый тест собирает реальные реализации транзакций сохранения, ожидания
FT812, слияния потоков, очереди карты и кэша описаний монстров. Файловые
отказы и прерывания моделируются только в памяти; файлы игрока не открываются.
Результаты сборки и исполняемые тесты остаются в `HMM2_STAGE1_BASE`.

Для проверки транзакций через машинный код загрузчика и FAT32 сначала
подготовьте загрузчик в `HMM2_STAGE1_BASE/launcher`, затем выполните:

```powershell
python tests/test_save_transactions_z80.py
```

`tools/patch_save_transactions.py` включает явное подтверждение сохранения в
подготовленном `game_io.cpp`; исходник внешнего движка в Git не добавляется.
При окончательной линковке `hmm_files.c` участвует в LTO для соблюдения
предела размера ELF. Проверенные данные упаковки 138 и SHA256 приведены в
[docs/BUILD138.md](docs/BUILD138.md).

## Подготовка сборки 179 и загрузчика 180

`prepare_stage1.py` применяет платформенные изменения к внешним исходникам.
`patch_build179.py` проверяет SHA-256 подготовленных файлов перед применением
правок из `build179_engine_edits.json`.

Страницы 14 и 15 SPG — драйвер FAT32 e728390 (он же в DOOM VDAC4,
`third_party/fat32`) с исправлениями автора драйвера из
`launcher/fat32_driver_e728390.diff`. Примените патч к копии драйвера,
соберите её штатным `build.py` и укажите путь в `HMM2_FAT32_DRIVER`, затем
выполните `python tools/build_stage1_launcher.py`. Символы порта SD для
страницы 2 (`sd_symbols.inc`) берутся из той же сборки.

Опубликованный SD-комплект содержит готовые ELF и SPG. Для русского режима
нужны локальные языковые ресурсы и совместимый DAT. Проверенные версии
и контрольные суммы приведены в [документации 179](docs/BUILD179.md).
