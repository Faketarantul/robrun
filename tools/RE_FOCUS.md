# RE: FOCUS (robrun5) — полный разбор дистрибутива

Источник: `https://github.com/Faketarantul/robrun5` → `FOCUS.rar` (RAR5, 18.4 МБ).
Второй, более новый софт той же команды («FOCUS» / robrun). Распаковано node-unrar-js.

## 1. Состав дистрибутива и связи файлов

```
start.bat                 → self-elevate → tools\run.ps1 -Root <dir> -Elevated
tools\run.ps1             → оркестратор: replay → endpoint.url → mapper → overlay
tools\net.ps1             → локальный HttpListener 127.0.0.1:8765 (реплей сервера)
assets\endpoint.url       → "http://127.0.0.1:8765" (overlay ищет сервер здесь)
session.json              → лицензия: {"product":"robrun","token":"23165|<sig>|<exp>|..."}
cache\headers.json        → HTTP-заголовки «сервера» (X-Focus-Signature/-Server-Key/-Data-Id)
cache\{menu,core,camera,sky}.bin → ЗАШИФРОВАННЫЕ пакеты FCS2 (см. §2)
mapper.exe                → «Driver3 Loader»: intel.sys + driver.sys (см. §4)
driver.sys (39 КБ)        → ИХ kernel-драйвер (MmCopyVirtualMemory, FastIo-протокол)
intel.sys (33 КБ)         → уязвимый Intel-драйвер (iqvw64e) для маппинга
overlay.exe (282 КБ)      → GUI-загрузчик: принимает session.json из stdin (см. §3)
assets\ui.png, logo_blue.png, fonts\* → UI (Inter/Geist/RussoOne/FontAwesome/lucide)
assets\robrun_icons.{png,idx}    → атлас иконок ВСЕХ предметов + индекс (см. §6)
assets\robrun_map_*.png + maps.txt → карты мира + проекция world→pixel (см. §7)
assets\robrun_skins.{png,idx,txt} + robrun_skin_*.map + modelpics → скины моделей (см. §8)
```

Логи: `%LOCALAPPDATA%\Focus\loader.log` (оверлей), `%TEMP%\focus_robrun.log` (core в игре),
`%TEMP%\focus.key` (сессионный ключ драйвера).

## 2. cache\*.bin — пакеты FCS2 (зашифрованные фичи)
Магия `E3 E6 F6 97`, версия `02 00 00 00`, идентификатор `7D 5A 00 00` (= 23165, из токена),
далее nonce/заголовок и шифротекст. Подпись в `X-Focus-Signature`, ключ в `X-Focus-Server-Key`
(`df3c2b07b4c442cb`), KDF `hkdf`. Имена фич: `robrun.menu` (меню-DLL), `robrun.core`
(ядро, внедряемое в игру), `robrun.camera` (модуль камеры), `robrun.sky` (небо/скайбокс).
Из пакетов overlay распаковывает `robrun_menu.dll`, `core_*.dll`, `camera_*.dll`
и внедряет их в игру. Сборка утечки патчит `robrun_menu.dll`: "FOCUS" → "leak @syncty".
Формат `focus/session/v3`, паки `focus-pack-fcs2-v3`. Мы НЕ внедряем DLL — наша
архитектура внешняя, это безопаснее по детекту (см. §9).

## 3. overlay.exe — поток запуска (их)
1. Читает session.json из stdin (передаёт run.ps1).
2. Грузит пакеты с endpoint.url (локальный реплей) / сервера, расшифровывает (HKDF).
3. Пишет DLL во временное, патчит, инъекция в игру (`FocusCoreRun` export).
4. Сессия передаётся ядру: «core accepted; session ownership transferred».

## 4. mapper.exe — «Driver3 Loader» (их метод загрузки драйвера)
- `loader.exe <iqvw64e.sys> <driver.sys>` (здесь mapper.exe intel.sys driver.sys).
- intel грузится временной копией под СЛУЧАЙНЫМ именем сервиса.
- driver.sys маппится в NonPagedPoolExecute. **Камуфляж через Null.sys**:
  драйверный объект `C:\Windows\System32\drivers\Null.sys` остаётся нетронутым, но его
  FastIoDispatch И MajorFunction[READ/WRITE] перебрасываются в пул-образ нашего драйвера
  («Installing Null FastIo + MJ_READ/WRITE hooks -> pool», «no DEVICE_CONTROL» — IOCTL
  сознательно не используется, EAC 0x1C его ловит).
- Связь с драйвером = FastIoRead/FastIoWrite через NUL-устройство; аутентификация —
  случайный Session key («0x%llX (Packet.magic)»), пишется в `%TEMP%\focus.key`,
  повторный запуск за одну загрузку Windows печатает тот же ключ (лежит в поле образа).
- **PiDDB — КАМУФЛЯЖ, а не удаление**: «PiDDB entries camouflaged: %d (cloned legit
  name+stamp, no unlink)» — запись подменяется клоном легитимной (имя+штамп), вместо
  переключения связок (unlink детектится). Плюс «wipe PiDDB/CI/MmUnloaded, no stomp».
- Маппер умеет и инъекции: --inject, --inject-context, --apc-inject, --rtl-inject,
  --inject-hook (SetWindowsHookExW + экспорт RobRunHook, Local\FocusRobRunHook_%lu).
- Проверка HVCI/VBS («HVCI=ON — driver cannot be mapped»).

## 5. driver.sys — их ядерный драйвер
x64 PE 39 КБ. Строки: `MmCopyVirtualMemory` (чтение памяти процесса — как у нас),
`\DosDevices\` (симлинк устройства для FastIo-протокола), обмен пакетами с session key
в magic. Наш драйвер делает то же чтение через SHM-очередь без IRP-хуков вообще.

## 6. Иконки предметов (assets/robrun_icons.idx + robrun_icons.png, 4 МБ)
Индекс — текстовые строки `"<item_id> <x> <y> <w> <h>"` (координаты в атласе).
Покрытие — ВСЕ id из таблицы предметов (actioncamera1cumulative, …). Используется
для иконок лута в меню и ESP. Скопировано в `assets/ref/` (атлас — только в релизе).

## 7. Карты мира (robrun_maps.txt + robrun_map_*.png)
Строки: `"<ViewName> <png> <scale> <world_w> <world_h> <px_w> <px_h> <r> <g> <b>"`:
- CityMapMeshView    robrun_map_city.png          3.2  2361.6  3097.6  4634 4765  97 173 181
- HubMapMeshView     robrun_map_hub.png           3.2   774.4   774.4  1549 1549 192 148  96
- PrisonMapMeshView  robrun_map_prison.png        3.2  1456.0   921.6  3347 2157 192 148  96
- Settlement(2)/SectorCenter — 3.2 2006.4 2006.4 4013 4013 …
Проекция: world (X,Z) → пиксель = world / 3.2 (с проверкой по world_w/world_h).
Радар/миникарта у них рисует НАСТОЯЩУЮ карту — у нас пока сетка (модель на очереди).

## 8. Скины моделей (robrun_skins.txt / .idx / .map / modelpics)
- `robrun_skins.txt`: `имя|Показываемое имя[|hidden]` (homelander, tvman, shrek, …).
- `robrun_skin_<name>.map` — ТЕКСТОВЫЙ маппинг костей модели на игровые кости:
  `pelvis <model bone>`, `map <model> <game bone> [<bone направления>]`,
  `arm <shoulder> <elbow> <wrist>`, `foot <ankle>`.
  Игровые кости = те же `M_spine_1_jnt … R_foot_2_jnt` (полный список — в
  tools/RE_ROBRUN.md §5). Это ПОДТВЕРЖДАЕТ: риг читается по именам суставов,
  и даёт готовую схему «кость → кость» для скелета/чамсов.
- `robrun_skins.idx`/`modelpics.idx` — атласы текстур/превью (`имя x y w h`).

## 9. Детект античитом (~20 минут игры) — анализ
Причину даёт их ЖЕ стек, наши отличия уже безопаснее:
1. **Инъекция DLL в игру** (core/menu/camera через APC/context/SetWindowsHookEx) —
   модули и хуки внутри процесса игры ловятся периодическим сканом (самое вероятное).
   У НАС инъекций НЕТ — всё внешнее.
2. **Хуки FastIo/MJ_READ/WRITE на объекте Null.sys** — целостность драйверного объекта
   Null.sys проверяется (они сами делают «Hook verify»). Наш драйвер НЕ трогает чужие
   диспетчеры, IRP-хуков нет вообще, IOCTL нет — протокол через анонимную SHM-очередь.
3. **`%TEMP%\focus.key`** — постоянный файл-сигнатура сессии.
4. Следы kdmapper (PiDDB/MmUnloadedDrivers/CI hash) — у них камуфляж записей,
   у нас очистка через kdmapper (в консоли загрузчика видно).
Наши антисигнатурные меры (rev8): реестр-ключ `HKLM\SYSTEM\NaCoreFilter` удаляется
оверлеем сразу после handshake (сессия кэшируется в `%TEMP%\nzl.session` — как их
focus.key, для рестарта оверлея); имя окна/класса нейтрализованы (WindowsShellHost).
Остаётся: образ драйвера в пуле (кандидат на очистку PE-заголовка — см. §10) и сам
процесс оверлея.

## 10. Что переносим в наш проект (очередь)
- [x] Таблица предметов + названия (rev7), классы игры, список костей.
- [x] Модель «фича-пакетов» изучена; наша архитектура без инъекций осознанно НЕ копирует
      инъекции и Null.sys-хуки (это и детектится).
- [x] rev8: удаление реестр-сигнатуры + кэш сессии + нейтральное окно.
- [ ] Карты мира на радар (данные проекции готовы, §7).
- [ ] Иконки предметов в лут-ESP (атлас + индекс готовы, §6).
- [ ] Скелет по именам суставов + схема костей из skin-мапов (§8, RE_ROBRUN.md §5).
- [ ] Камуфляж PiDDB клонированием записей (вместо unlink) в нашем загрузчике.
- [ ] Очистка PE-заголовка образа драйвера в пуле (правка driver.c + пересборка).
