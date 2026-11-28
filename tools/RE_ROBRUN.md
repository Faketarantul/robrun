# RE: RobRun.exe (reference) — реверс-разбор

Источник: `https://github.com/Faketarantul/robrun2` → `robrun.rar` (RAR5) →
`robrun/RobRun.exe` (1 900 544 байт). Распаковано `node-unrar-js` (WASM, /tmp/extract.js).

## 0. Тип бинарника
Нативный x64 PE (MSVC, C++), НЕ .NET, НЕ Go, НЕ PyInstaller. Секции:
.text 0xed463, .rdata 0x6529c, .data 0x6f8dc, .pdata, .rsrc, .reloc.
Импорты: d3d11, D3DCOMPILER_47, dcomp, dwmapi, WINMM (timeBeginPeriod!),
IMM32, KERNEL32 (OpenProcess/Toolhelp/DeviceIoControl/NtLoadDriver/CreateFileMapping...),
USER32 (SendInput/ClipCursor/SetCursorPos...), ntdll (NtLoadDriver/NtUnloadDriver/
NtQuerySystemInformation/RtlAdjustPrivilege), WINHTTP (лицензирование), bcrypt.

## 1. Архитектура доступа к игре (их способ; мы используем СВОЙ драйвер)
- Лоадер = **kdmapper + уязвимый Intel-драйвер iqvw64e.sys (NAL)**: `\Device\Nal`,
  `NalMmapAddressEx`, `MapDriver FAILED`, чистка PiDDB/MmUnloadedDrivers/
  WdFilter/g_KernelHashBucketList. Виден даже наш консольный вывод из NZL-Studio.
- Их собственный драйвер грузится через NtLoadDriver (реестр-сервис), IOCTL через
  `DeviceIoControl`. Чтение памяти игры — **MmCopyVirtualMemory** (строки драйвера),
  ntoskrnl-оффсеты резолвятся pattern-scan'ом (`FindPatternAtKernel`,
  `RtlFindExportedRoutineByName`, `ObReferenceObjectByName`), кэшируются
  ("driver cache... offsets no longer match").
- Маппинг физпамяти в юзер (`NalMmapAddressEx: *VirtualAddress = 0x%p (mapped to user)`).
- Named pipe `\\.\pipe\...` — IPC с локальным сервером лицензии (robrun.py).

## 2. Имена классов игры (IL2CPP) — используются для резолва
`Game.Battle.EntityModel.Player`, `Game.Battle.EntityModel.BattleCharacter`,
`GameModel`, `GlobalModel`, `IBattleEntitiesModel`, `BattleEntitiesModel`,
`BattleCharacterEntityModel`, `BattleCharacterModel`, `BattleCharacterData`,
`BattleCharacterCommonData`, `BattleCharacterPrivateData`, `BattleCharacterPublicData`,
`PlayerEntityModel`, `PlayerClientModel`, `PlayerMemberBattleDataModel`,
`PlayerRoleDescriptions`, `PlayerRoleDescription`, `CharacterTransformModel`,
`CharacterHeadManualControlView`, `DisableBattleCameraUpdater`,
`BattleCharacterSexEntityViewUpdater`, `CameraModel`, `CamerasModel`,
`CinemachineBrain`, `BattleScreenView`, `LootEntityModel`, `LootNodeEntityModel`,
`RandomLootEntityModel`, `StaticLootEntityModel`, `VehicleLootEntityModel`,
`InventoryItemsData`, `InventoryData`, `InventoryItemDescription`, `StringData`,
`BoolData`, `Models.Models.RobberInventoryCost`, `RobberInventoryCostModel`,
`Framework.Replication.Data.Primitive`, `Models.References.Battle`,
`Models.ReferencesProject.Descriptions.Battle`, `Models.References.Knockout`,
`Models.References.Inventory`, `Models.Data`, `Dictionary\`2`,
`PhysicsLinkedListData`, `PhysicsShapeLinkedListData`, `PhysicsData`, `BVHTreeData`,
`ShapesData`, `PhysicsSceneModel`.
Лог резолва: `resolve[%s] = 0x%llX`, `pool[%s] = 0x%llX`.

## 3. Обход списка персонажей (подтверждено дизассемблером, rva 0x25080+)
- Вектор указателей (begin/end) записей; для каждой записи `entry`:
  - `entry+0x10` → объект-контейнер; `(entry+0x10)+0x90` обязан указывать на
    переданный BattleEntitiesModel (перекрёстная валидация — тот же `BM+0x90→BEM`,
    что и в нашей цепочке).
  - `entry+0x30` → `BattleCharacterEntityModel` (проверка имени класса).
  - `entry+0x60` → передаётся в колбэк-сбор (0x40ca0).
- Чтение памяти — функция 0xe020 (ctx, addr, buf, len) = их scatter-read.
- Проверка класса объекта: 0x40a70/0x3c790 (obj, имя, ctx) — сверка имени класса.

## 4. Snapshot-запись сэмплера (структура 0x5a8 байт, rva 0xd500+)
- +0x08: id (int)
- +0x28: clientPos (указатель)
- +0x58: name (std::string: inline/heap, cap +0x70)
- +0x98: hp (float), +0x9c: hpMax (float), +0xa2: hpValid (byte)
- +0x45b: rig (byte — валидность рига)
- +0x588..0x590: pos xyz (float), +0x598: дистанция, +0x594/+0x5a0: флаги
- Формат лога: `details id=%d name="%s" hp=%.0f/%.0f hpValid=%d rig=%d clientPos=0x%llX`
- Доп. поля: `extra sample: firing=%d sprinting=%d crouching=%d armed=%d armor=%d
  clanSource=%d itemSource=%s itemValid=%d itemId=%s`

## 5. Кости (риг) — имена суставов (Maya-style), сэмпл по ИМЕНАМ
Полный список (в таком порядке) — использовать для построения скелета:
M_spine_1_jnt, M_spine_2_jnt, M_spine_3_jnt, M_neck_jnt, M_head_1_jnt, M_head_2_jnt,
L_eyelidUp_jnt, R_eyelidUp_jnt, L_head01_eye_jnt, R_head01_eye_jnt, L_eyelidDn_jnt,
R_eyelidDn_jnt, M_lipsUp_jnt, L_lipsUp_jnt, L_lips_jnt, L_noseWing_jnt, L_noseUp_jnt,
L_cheekUp_jnt, L_cheekDn_jnt, L_eyebrow_1..3_jnt, M_foreheadDn_jnt, R_lips_jnt,
R_lipsUp_jnt, R_noseWing_jnt, R_noseUp_jnt, R_cheekUp_jnt, R_cheekDn_jnt,
R_eyebrow_1..3_jnt, M_jaw_jnt, M_lipsDn_jnt, L_lipsDn_jnt, R_lipsDn_jnt,
M_tongue_1..3_jnt, L_arm_0..3_jnt, L_index_1..3_jnt, L_middle_1..3_jnt,
L_ring_1..3_jnt, L_pinky_1..3_jnt, L_thumb_1..3_jnt, L_armTwist_jnt,
R_arm_0..3_jnt, R_index_1..3_jnt, R_middle_1..3_jnt, R_ring_1..3_jnt,
R_pinky_1..3_jnt, R_thumb_1..3_jnt, Weapone1_jnt, Magazine1_jnt, R_armTwist_jnt,
bag_jnt, L_bag_jnt, R_bag_jnt, L_leg_1..3_jnt, L_foot_1..2_jnt, R_leg_1..3_jnt,
R_foot_1..2_jnt.
Внутренние структуры: `Chams::Pose`, `Chams::RigCache` (кэш рига), `Cache::RenderFrame`.

## 6. Камера
`CameraModel`/`CamerasModel`, `CinemachineBrain` (Unity Cinemachine), 
`BattleScreenView`. Строка рендера: `renderer: DX11 %s / wait-before-camera /
latency=1`; `presentation camera: source=%s`; fallback:
`experimental-transform-history / native-view-projection fallback`.
W2S наш — как в rev6 (перспектива из базиса+fov+aspect).

## 7. Интерфейс (Dear ImGui 1.91.7 WIP + imgui_impl_dx11, шрифт LexendDeca)
Окно: класс `ROBRUN_DCOMP` (DirectComposition поверх D3D11). Лог: `sys_log.txt`.
Вкладки (RU/EN переключаются): Аим/Combat, Визуал/Visuals, Лут/Loot, Радар/Radar,
Мир/World, Разное/Misc, Настройки/Settings.
Секции: ESP ИГРОКОВ/PLAYER OVERLAY, ПОМОЩЬ ПРИЦЕЛИВАНИЯ/AIM ASSISTANCE,
ПАРАМЕТРЫ ESP ЛУТА/ITEM OVERLAY SETTINGS, МИНИКАРТА/MINIMAP OVERLAY,
ТОЧКИ КАРТЫ/MAP POINTS, БЕТА-ФУНКЦИИ/BETA EXTRAS, МЕНЮ И УПРАВЛЕНИЕ/MENU & CONTROLS,
ПРЕДПРОСМОТР/LAYOUT PREVIEW, ЦЕЛЬ/TARGETING, КОСТЬ ПРИЦЕЛА/TARGET BONE,
ФИЛЬТРЫ ЦЕЛЕЙ/TARGET FILTERS, КАТЕГОРИИ ЛУТА/LOOT CATEGORIES, ОБЪЕКТЫ/OBJECTS,
ВИД/APPEARANCE, ПОЛОЖЕНИЕ, ОПИСАНИЕ/ABOUT, ГОРЯЧИЕ КЛАВИШИ/KEYBINDS.
Visuals: Включить, Боксы, Угловые боксы, Ники, Клан-тег, Скелет, Чамс, Дистанция,
Оружие, Макс. дистанция.
Combat: Клавиша удержания (Hold key), Радиус (%.1f deg), Плавность (%.0f ms),
Предиктор (Predict), Показывать радиус (Show FOV), Кость прицела:
Голова/Head, Шея/Neck, Грудь/Chest, Живот/Stomach, Ближайшая/Nearest.
Фильтры: Игнорировать нокаут, Игнорировать мирных, Только видимых,
Игнорировать свой клан.
Loot: Max distance, Скрыть пустые, Выпавший лут, Цена предмета, Мин. цена,
РЕДКОСТЬ (Rare/Epic/Legendary/Other), ОБЪЕКТЫ (Точки лута, Карго, Сумки, Багажники,
Камеры, Кусты), КАТЕГОРИИ (Weapons/Ammo/Armor/Equipment).
Список предметов: поиск "Search item (English letters only)", Вкл. все/Выкл. все,
"%zu items - %d on - highest price first", колонки ITEM/PRICE, "No items found".
Radar: Показывать игроков, Цвет по роли, Дальность, Размер, Прозрачность,
"Drag the radar box with the menu open" (перетаскивание, PosX/PosY в конфиге).
World: Точки сдачи (Drop-off: cargo exchangers), Точки продажи (Sale: item buyers),
Дома (owner, buildings, defence, laundering, upgrades; " · VIP", " · clan +%.2f",
" (armed ", " · raided ", " · cars ", " · cable cut", " · dirty/clean"),
"Known only inside a match".
Ключи: Меню (основная), Меню (альтернативная), Выгрузка; "Press key...",
"This key is already assigned.", "Keep at least one menu key.",
"Unload needs a key. Esc cancels."
Роли/цвета: Коп/Cop, Грабитель/Robber, Мирный/Citizen, Игрок/Player
(##role_swatch + ##role_picker). Тексты мира: "Owner #", "Owner unknown",
"World point", "%.0f m", "no wall", "[dropped]", "[empty]", "Unnamed item".

## 8. Конфиг (INI, их полный набор ключей)
[Interface] Language; [Keys] MenuPrimary, MenuSecondary, Unload;
[Combat] Enabled, IgnoreKnocked, IgnoreCivilians, VisibleOnly, IgnoreClanMember,
HoldKey, FovDegrees, Smooth, ShowFov, Hitbox;
[Visuals] Enabled, Boxes, CornerBoxes, Names, ClanTags, Skeleton, Chams, Distance,
MaxDistance;
[Radar] Enabled, Players, ColorByRole, Range, Size, Alpha, PosX, PosY;
[Loot] Enabled, HideEmpty, DroppedLoot, Price, MinPrice, DisabledItems, LootPoints,
CashLoaders, Cargo, Bags, Trunks, Cameras, Bushes, Weapons, Ammo, Armor, Equipment,
Distance, RarityRare, RarityEpic, RarityLegendary, RarityOther (FastLoot/FastLootMode
— НЕ реализуем, банится!);
[World] Dropoffs, Sales, DropoffDistance, Houses, MaxDistance;
[Colors] Citizen, Cop, Robber, ... (гол/цвета по ролям).

## 9. Предметы
Полная таблица id→название (378 пар) извлечена в `include/nzl/items.h`
(регион .rdata 0xf3528..0x105910: идентификатор + display name, напр.
"afak1"→"AFAK", "alcohol1"→"Black Pirate Bottle", "camera1"→"EOS 900 Camera").
Категории выведены по префиксам id (см. items.h ItemCat).

## 10. Прочее
- `timeBeginPeriod(1)` — используют так же, как мы (отклик ввода/таймеров).
- Анти-отладка: IsDebuggerPresent/CheckRemoteDebuggerPresent, NtSetInformationThread.
- Диагностика падений: JSON `{"version":"beta","code":"DIAG","mod":...}` — как их
  crash-логи в Dropbox.
- RTSS detect (RTSS.exe, RTSSHooksLoader64.exe) — конфликт оверлеев.
- WinHTTP + bcrypt — лицензирование (robrun.py). Не копируем.
