# Глобальные имена

> Перевод [`docs/api/globals.md`](../../api/globals.md). Основной текст —
> английский: при расхождении верен он.

Эти имена есть в состоянии каждого мода без `require`. Всё **сделано**.

| Имя | Тип | Что |
|---|---|---|
| `SERVER` | `boolean` | true в состоянии сервера |
| `CLIENT` | `boolean` | true в состоянии клиента |
| `IsValid(value)` | `(any) -> boolean` | указывает ли ручка ещё на живой объект, вагон, поезд, игрока… |
| `tr(key)` | `(string) -> string` | текст мода на языке игрока |
| `trf(key, …)` | `(string, ...any) -> string` | то же, с подстановкой `{1}`, `{2}`… |
| `print(…)` | | пишет `util.Log.Info` |
| `require(path)` | | модуль движка или файл ([файлы мода](mod-files.md#require)) |
| `MOD` | `ModInfo` | сам мод, ниже |
| `Vector`, `Location` | | места ([Vector и Location](vector-location.md)) |
| `component(name)` | `(string) -> ComponentClass` | класс компонента по имени, из любого модуля (для типов в редакторе) |
| `COMPONENT` | `ComponentClass` | только в файле `components/`: класс, который этот файл заполняет ([components](components.md)) |

У поездных плагинов и скриптов дисплеев свои глобальные имена:
[поездные плагины](train-plugins.md), [скрипты дисплеев](display-scripts.md).

## `MOD`

Его тип — `ModInfo`.

| Член | Тип | Что |
|---|---|---|
| `Id` | `string` | из `mod.json5` |
| `Name` | `string` | из `mod.json5` |
| `Version` | `string` | из `mod.json5` |
| `Api` | `string` | версия API, которую он указал, `"1.0"` |
| `Side` | `ModSide`: `"server"` или `"client"` | сторона этого состояния |
| `Settings` | `{ [string]: any }` | настройки из `mod.json5`, как их задали админ или игрок; имена в PascalCase |
| `SettingsChanged` | `Event<(string)>` | настройка изменилась; её имя |
| `Unloading` | `Event<()>` | перед концом или переключением при перезагрузке: допишите, что осталось |
| `Save` | `(() -> any)?` | присвойте функцию: состояние мода, которое горячая перезагрузка передаёт новой версии |
| `Load` | `((data: any) -> ())?` | присвойте функцию: принимает это состояние в новой версии |

```luau
local count = 0
MOD.Save = function(): any
    return { Count = count }
end
MOD.Load = function(data: any)
    if data then count = data.Count end
end
```

`Save` выполняется в работающей версии, `Load` — в новой, обе до
переключения; ошибка в любой оставляет работать старую версию.
Передавайте только простые значения.

## `IsValid`

```luau
if IsValid(train) then
    print(train.Number)
end
```

Ручка исчезнувшего объекта при обращении даёт ошибку «объект удалён»;
`IsValid` говорит об этом заранее.
