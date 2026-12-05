# Документация Micro OS / Micro OS documentation

Micro OS — переносимое Linux-подобное ядро (чистый C11) для нескольких машин.
Плата M5Stack StickC Plus2 — один из портов, не проект. Канонический язык
документации — английский; русские переводы лежат в `ru/` и в `*_ru.md` и могут
отставать (если расходятся — верен английский). Текущая версия ядра — **2.8.0**
(см. `components/kernel/include/kernel/config.h`).

## Архитектура

| Документ | Описание |
|---|---|
| [architecture.md](architecture.md) ([ru](ru/architecture_ru.md)) | Устройство ядра, граница порта, загрузка, подсистемы и инварианты. |
| [memory.md](memory.md) ([ru](ru/memory_ru.md)) | Модель памяти: слэбы, куча, бюджеты SRAM/PSRAM. |
| [roadmap.md](roadmap.md) | План ядра и открытые пункты (источник правды о «что дальше»). |
| [debts.md](debts.md) | Технический долг и известные ограничения. |
| [achievements.md](achievements.md) | Достижения/вехи, которые можно увидеть (не блокируют релиз). |
| [release-names.md](release-names.md) | Имена версий. |
| [review.md](review.md) | Заметки по ревью переносимости. |
| [../CHANGELOG.md](../CHANGELOG.md) | Изменения по релизам. |
| [../SECURITY.md](../SECURITY.md) | Модель безопасности и как сообщить о проблеме. |
| [migration.md](migration.md) | Переход машины с 0.x на 1.0+. |

## ABI

| Документ | Описание |
|---|---|
| [syscall-abi.md](syscall-abi.md) ([ru](ru/syscall-abi_ru.md)) | ABI системных вызовов: номера (заморожены), аргументы, ошибки. |
| [libc.md](libc.md) ([ru](ru/libc_ru.md)) | Подмножество libc поверх ABI. |
| [porting-programs.md](porting-programs.md) | Как портировать/собирать пользовательские программы и SDK. |

## Порты

| Документ | Описание |
|---|---|
| [porting.md](porting.md) | Как добавить новый порт (контракт `kernel/port/*.h`). |
| [ports-table.md](ports-table.md) | Таблица портов и их состояние. |
| [ports/esp32/](ports/esp32/README.md) | Порт платы M5Stack StickC Plus2 (ESP32, ESP-IDF). |
| [ports/x86_64/](ports/x86_64/README.md) | Порт x86-64 bare metal в QEMU. |
| [ports/host/](ports/host/README.md) | Host-субстрат (Linux): тесты и симулятор. |
| [ports/null/](ports/null/README.md) | Null-субстрат: доказательство границы контракта. |
| [ports/x86/](ports/x86/) | Заметки по железу/драйверам x86 (GPU, WiFi, NVMe и т.д.). |

## Планы

| Документ | Описание |
|---|---|
| [roadmap-to-3.0.md](roadmap-to-3.0.md) | Что считается вратами к 3.0. |
| [plan-1.8.md](plan-1.8.md), [plan-1.9.md](plan-1.9.md), [plan-2.0.md](plan-2.0.md) | Исторические планы линии к 2.0. |
| [plan-2.1.md](plan-2.1.md) | План линии 2.1. |
| [plan-2.8.md](plan-2.8.md) | План релиза 2.8. |
| [plan-3.0.md](plan-3.0.md) | План релиза 3.0. |
| [plan-gpu.md](plan-gpu.md) | План графики/GPU. |
| [plan-wifi.md](plan-wifi.md) | План WiFi на ноутбуке. |
| [autopilot.md](autopilot.md) | Заметки об автопилоте разработки. |

## ADR

| Документ | Описание |
|---|---|
| [adr/](adr/) | Architecture Decision Records — по одному файлу на решение (ADR 0001+). |

## Wiki

| Документ | Описание |
|---|---|
| [wiki/](wiki/README.md) | Руководство пользователя: сборка, шелл, файлы, программы, порты, troubleshooting. |

## Релизы и история

| Документ | Описание |
|---|---|
| [releases/](releases/) | Заметки по релизам (1.0 … 2.8). |
| [phases/](phases/) | Отчёты фаз 0–6 (история). |
| [cleanroom/](cleanroom/) | Отчёты cleanroom-проверок. |
| [lanes/](lanes/) | Отчёты рабочих веток/лейнов (исторические). |

## Прочее

| Документ | Описание |
|---|---|
| [install.md](install.md) | Установка на ноутбук (USB → диск), повседневная работа. |
| [desktop.md](desktop.md) | Десктоп/окна/композитор. |
| [bench.md](bench.md) | Производительность и сравнение релизов. |
| [licensing.md](licensing.md) | Лицензии компонентов в дистрибутиве. |
| [porting-gpl.md](porting-gpl.md) | Заметки о переносе GPL-кода (границы). |
