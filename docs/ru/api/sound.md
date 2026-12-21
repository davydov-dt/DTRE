# sound

> Перевод [`docs/api/sound.md`](../../api/sound.md). Основной текст —
> английский: при расхождении верен он.

`local sound = require("@openrts/sound")`. Клиент. Всё **сделано**.
Файлы берутся из папок мода (как пути `ui.Open`) и играют через микшер
игры.

| Член | Сигнатура | Что |
|---|---|---|
| `At` | `(target: Car, path: string, options: SoundOptions?) -> (SoundHandle?, string?)` | звук, который следует за вагоном |
| `AtPoint` | `(point: Vector, path: string, options: SoundOptions?) -> (SoundHandle?, string?)` | звук в месте |
| `Play` | `(path: string, options: SoundOptions?) -> (SoundHandle?, string?)` | звук 2D |

Каждый даёт nil и причину, если звук не играет (звук выключен, нет такого
файла).

`SoundOptions`: `Volume?` (0..4, 1), `Loop?`, `Range?` (на сколько метров
слышен, 0..10000; 0 — 200 м).

`SoundHandle`: `Id`, `Playing`, `Volume` (чтение и запись), `Stop()`,
`IsValid()`.

У мода играет не больше 32 звуков (у мода сервера — 16); когда начинается
ещё один, самый старый останавливается.

```luau
local bell, why = sound.AtPoint(crossing, "sounds/bell.wav", { Loop = true, Range = 300 })
if not bell then util.Log.Warn(why) end
```
