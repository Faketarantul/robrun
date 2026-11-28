# assets/ref — данные, извлечённые из референсного ПО (robrun2 / robrun5)

Скопировано из официального дистрибутива (FOCUS.rar, репозиторий Faketarantul/robrun5).
Форматы разобраны в `tools/RE_FOCUS.md` (§6–§8). Назначение — функциональность
«как в оригинале» через наш драйвер.

- `robrun_maps.txt` — проекция world→pixel для 6 карт (радар/миникарта).
- `robrun_icons.idx` — id предмета → прямоугольник в атласе иконок
  (`robrun_icons.png`, 4 МБ — кладётся в релиз-zip, не в git).
- `robrun_skins.txt` / `robrun_skins.idx` / `robrun_modelpics.idx` — скины моделей.
- `robrun_skin_*.map` — маппинг костей моделей на игровые суставы
  (`M_spine_1_jnt` …): основа для скелета/чамсов.
- `robrun_assets.txt` — индекс остальных ассетов (модели/сцены/оружие/машины).
