# CLAUDE.md — контекст проекта для LLM

Локальный медиасервер Immich на macOS с гибридным хранилищем
(диск Mac ↔ внешний диск, отданный под облако целиком) и автоматизациями macOS.

## Стек

- **Immich** — официальные образы `ghcr.io/immich-app/*`, тег `release`.
  Собственных Dockerfile нет и быть не должно: обновление = `docker compose pull`.
- **Docker Compose v2** — один `docker-compose.yml`, project name `immich`.
- **Bash** — вся логика в `scripts/`, общие функции в `scripts/lib.sh`.
- **macOS** — `osascript` (уведомления), `launchd` (слежение за `/Volumes`),
  `diskutil` (извлечение диска), Automator Quick Actions (горячие клавиши).
- **Make** — единая точка входа, цели тонкие, логики не содержат.

Сервисы: `immich-server`, `immich-machine-learning`, `redis` (valkey),
`database` (postgres с vectorchord/pgvecto.rs). Typesense из Immich удалён —
не добавлять.

## Структура

```
.env.example              шаблон конфигурации (в git; .env — нет)
docker-compose.yml        стек, все значения через ${...}
Makefile                  make start/stop/restart/update/install/doctor/...
scripts/lib.sh            общие функции, source во всех скриптах
scripts/start.sh          валидация → создание директорий → up -d → уведомление
scripts/stop.sh           дамп БД → down → sync → diskutil eject (только ssd)
scripts/update.sh         pull → up -d → prune → уведомление с версией
scripts/install-automations.sh  LaunchAgent + .app + Quick Actions (+ --uninstall)
scripts/watch-launcher.c  нативный лаунчер watcher'а (обход TCC для внешнего тома)
shim/statfs-fix.c         LD_PRELOAD-шим immich-server: f_bsize = f_frsize (.so не в git)
```

## Ёмкость диска в Immich («Хранилище»)

Immich считает место как `blocks * bsize` из Node `fs.statfs`. Docker Desktop
ломает это дважды:

1. При общей папке `/Volumes` целиком statfs отдаёт **внутренний диск Mac**.
   Лечится вручную в Docker Desktop → File sharing: `/Volumes/External` вместо
   `/Volumes` (это настройка Docker Desktop, не проекта).
2. VirtioFS отдаёт `f_bsize = 1 МиБ` при блоках в `f_frsize = 4 КиБ` →
   ×256. Лечит `shim/statfs-fix.c` через `LD_PRELOAD` в `immich-server`.
   `.so` собирает `ensure_statfs_shim()` (lib.sh) в одноразовом контейнере из
   образа immich-server (совпадает glibc) — это не сборка образа, `build:` в
   compose по-прежнему запрещён. Bind `.so` с `create_host_path: false`, поэтому
   любой новый путь к `dc up` обязан сначала вызвать `ensure_statfs_shim`.
   Проверено на этом проекте.

## Ключевая механика: пути хранилища

`UPLOAD_LOCATION` **не берётся из `.env` напрямую**. `resolve_storage()` в
`lib.sh` выбирает корень по `STORAGE_TYPE` (`LOCAL_STORAGE_PATH` или
`SSD_STORAGE_PATH`) и экспортирует:

```
STORAGE_ROOT     = <выбранный путь>
UPLOAD_LOCATION  = $STORAGE_ROOT/library
DB_VOLUME        = immich_db_local | immich_db_ssd
DB_BACKUP_DIR    = $STORAGE_ROOT/db-backup
```

### Почему БД в именованном томе, а не на диске

PostgreSQL **не работает на bind-mount в Docker Desktop на macOS**: VirtioFS не
сохраняет `chown`, initdb отрабатывает, но postmaster падает с
`data directory "..." has wrong ownership`, post-bootstrap пропускается и база
`immich` не создаётся (сервер потом крутится в рестарте с `3D000`).
Проверено на этом проекте — не пытаться вернуть bind-mount для `database`.

Имя тома привязано к `STORAGE_TYPE`, поэтому у `local` и `ssd` независимые базы,
каждая согласована со своей библиотекой. Перенос между режимами — только дампом:
`make backup-db` → `make restore-db FILE=...`.

Переменные окружения имеют приоритет над `.env` при интерполяции Compose —
на этом всё и держится. Значения в `.env` — только фолбэк для прямого вызова
`docker compose` без скриптов.

**Следствие:** любой новый скрипт или make-цель, дёргающая `docker compose`,
обязана сначала сделать `load_env; resolve_storage`, иначе тома примонтируются
не туда. В Makefile для этого есть `$(call DC,...)`.

## Правила валидации `.env`

`load_env()` падает с понятным сообщением, если:

- файла `.env` нет → подсказка `cp .env.example .env`;
- не задан `STORAGE_TYPE`, `DB_PASSWORD`, `DB_USERNAME`, `DB_DATABASE_NAME`;
- `STORAGE_TYPE` не `local` и не `ssd`.

`resolve_storage()` дополнительно требует абсолютный путь (`/...`).
`start.sh` проверяет монтирование тома и права на запись.

Все ошибки идут через `die()` — красный вывод + уведомление macOS + `exit 1`.
Не заменять на голый `echo`/`exit`.

## Особенности macOS

- Пути в Docker — только абсолютные, `~` не раскрывается. Тильда в `.env` = баг.
- Том определяется через `mount | grep " on /Volumes/ИМЯ "` (`volume_mounted()`),
  а не `[ -d ]`: директория `/Volumes/ИМЯ` может остаться после отключения диска,
  а `ls` по ней при этом отдаёт `Permission denied` / `No such file`.
- **Внешний диск — только APFS.** На macOS 26 exFAT монтируется через FSKit
  (`mount` показывает флаги `noowners, fskit`): нет POSIX-владельцев и симлинков,
  bind-mount в Docker по нему отдаёт `I/O error`. Проверено на этом проекте.
- Bind-mount библиотеки объявлен с `bind.create_host_path: false`. Это
  принципиально: иначе при отсутствующем диске Docker молча создаст пустой
  `/Volumes/<том>` и начнёт писать библиотеку на системный диск, заодно
  заблокировав монтирование настоящего тома. Не убирать.
- Перед `diskutil eject` обязательны `docker compose down` + `sync` — иначе
  «Resource busy». Диагностика занятости — `lsof +D`.
- LaunchAgent использует `WatchPaths: /Volumes` + `RunAtLoad` + `StartInterval`.
  Событие приходит и на монтирование, и на размонтирование, поэтому watcher сам
  решает, поднимать стек или гасить; `StartInterval` — самопочинка после сна и
  перезагрузки. `ThrottleInterval` защищает от дребезга, `with_lock` — от
  параллельных запусков (на одно подключение событий прилетает несколько).
- launchd запускает watcher **не голым `/bin/bash`**, а через
  `Immich Volume Watch.app` (нативный лаунчер `scripts/watch-launcher.c`,
  собирается `clang` в `make install`, ad-hoc подпись). TCC запрещает bash от
  launchd доступ к внешнему тому (`ls: Operation not permitted`), а дочернему
  процессу .app — разрешает. Лаунчер делает `posix_spawn`, не `exec`, и не
  содержит путей — иначе меняется cdhash и выданное разрешение теряется.
  Проверено на этом проекте.
- `lib.sh` дополняет `PATH` (`/usr/local/bin` и т.п.): у launchd и Quick
  Actions PATH минимальный, без `docker`.
- На подключение диска (не на тик самопочинки) watcher зовёт `start.sh --open`
  — открыть галерею в браузере; отключается `OPEN_ON_CONNECT=false`.
- Docker Desktop watcher поднимает сам (`ensure_docker` → `open -ga Docker` и
  ожидание демона), поэтому автозапуск Docker при логине включать не нужно:
  без диска контейнеры и не понадобятся.
- Ручная остановка (`stop.sh --no-eject`, то есть и `make restart`) ставит
  флаг `~/Library/Application Support/immich-homelab/paused`, чтобы watcher не
  поднял стек обратно. Снимается `start.sh` и новым монтированием тома —
  watcher сравнивает текущее состояние с `last-mount-state`.
- Горячие клавиши Quick Actions регистрируются через
  `defaults write pbs NSServicesStatus` + `pbs -flush`. Это best-effort:
  на части систем требуется ручное включение в Системных настройках.
  Не делать эту часть блокирующей.
- Уведомления — `osascript -e 'display notification ...'`, всегда с `|| true`.

## Правила разработки

1. **Никакой ручной сборки.** Не добавлять `build:` в compose. Любое изменение
   применяется через `make restart`, обновление — через `make update`.
2. **Конфигурация только в `.env`.** Хардкод путей, портов и лимитов в скриптах
   и compose запрещён — использовать `${VAR:-default}`.
3. **Легковесность по умолчанию.** У каждого сервиса есть
   `deploy.resources.limits`. Новый сервис без лимитов не добавлять.
   Concurrency фоновых джобов Immich живёт в БД (Админка → Задачи), а не в env —
   не пытаться прокинуть его переменной.
4. **Все скрипты** начинаются с `source .../lib.sh` (там `set -euo pipefail`),
   поддерживают запуск из любой директории (`PROJECT_DIR`), сообщают об успехе
   и об ошибке уведомлением.
5. **БД переносится только дампом.** `backup_db()` в `lib.sh` кладёт
   `pg_dumpall | gzip` в `$STORAGE_ROOT/db-backup` и ротирует до
   `DB_BACKUP_KEEP` файлов; его дёргают `make backup-db` и `stop.sh`.
   Копирование каталога тома руками не поддерживается.
6. **Секреты не коммитить.** `.env`, `library/`, `postgres/` — в `.gitignore`.
   Пароль в `.env.example` — заведомо публичный, README требует `make secret`.
7. **Смена `DB_PASSWORD` после инициализации** ломает БД: пароль зашит в том
   `postgres/`. Менять только до первого `make start` или с пересозданием тома.

## Команды

```bash
make start          # запуск (валидация + up -d + уведомление)
make stop           # остановка (+ eject SSD)
make restart        # применить .env / compose
make update         # pull свежих образов + перезапуск
make install        # автоматизации macOS
make uninstall      # снять автоматизации
make doctor         # диагностика окружения и путей
make backup-db      # дамп БД в $STORAGE_ROOT/db-backup
make watch-log      # лог автозапуска по подключению диска
make restore-db FILE=...  # восстановление БД из дампа
make logs / ps / status
make secret         # новый пароль БД
```

Проверка после правок:

```bash
bash -n scripts/*.sh
bash -c 'source scripts/lib.sh; load_env; resolve_storage; dc config'
```
