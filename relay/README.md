# openRTS relay: пользовательские комнаты

Relay для комнат, которые создаёт игра хоста: реестр комнат (публичный список и вход по ID), одноразовые пропуска и пересылка игрового трафика между хостом и гостями. Игровые пакеты relay не разбирает и не хранит; физика и мир остаются на компьютере хоста.

## Как устроено

- **API комнат (HTTPS, порт 18444)** — вход по токену аккаунта dark-team.ru: relay проверяет токен через `POST https://dark-team.ru/api/launcher/validate-token` и кэширует результат на 30 с. Токен никуда не пишется и не возвращается.
- **Данные (TLS, порт 18445)** — после строки рукопожатия соединение становится прозрачным потоком байт к игре:
  - `HOST <roomId> <hostSecret>\n` — поток хоста из его пула; relay отвечает `OK\n`, когда нашёлся гость (до этого молчит), затем пересылает байты в обе стороны;
  - `JOIN <roomId> <ticket>\n` — гость с одноразовым пропуском из `/join`; relay отвечает `OK\n` при паре с потоком хоста, иначе `ERR no-host\n` через `RELAY_PAIR_TIMEOUT_MS` (5 с).
- **Родной TCP-порт игры (18446)** — тот же протокол данных без TLS: у нативного C++ клиента нет своего TLS-стека. API отдаёт его как `nativeDataPort`; клиент игры ходит через него, TLS-порт остаётся для тех, кому он нужен.
- **Приватная комната** не попадает в список и доступна только по своему 8-символьному коду (Crockford base32, генерируется CSPRNG). Ответ на несуществующую и приватную комнату одинаковый.
- **Публичная комната** видна в `GET /api/mp/rooms`, пока хост шлёт heartbeat (раз в ~10–15 с); без него комната истекает через 45 с, и relay закрывает все её потоки.
- Состояние комнат — в памяти процесса: перезапуск relay закрывает комнаты (игра увидит обычное закрытие соединения).

## API

Все ответы — JSON; ошибки: `{"error":{"code":"...","message":"..."}}`. Кроме `/api/health`, нужен заголовок `Authorization: Bearer <токен аккаунта dark-team.ru>`.

| Запрос | Ответ |
|---|---|
| `GET /api/health` | `{ok, rooms, players, tunnels, waitingHosts, waitingClients}` |
| `GET /api/mp/rooms` | `{rooms:[{roomId,visibility,title,route,host,players,maxPlayers,protocol,gameVersion,routeHash,createdAt,updatedAt}], now}` — только публичные |
| `POST /api/mp/rooms` | тело `{visibility:"private"\|"public", title, route, maxPlayers?, protocol?, gameVersion?, routeHash?}` → `201 {roomId, hostSecret, visibility, expiresAt, dataHost, dataPort, nativeDataPort}` |
| `POST /api/mp/rooms/<id>/heartbeat` | продлевает комнату; `{ok, expiresAt, players, maxPlayers}` |
| `POST /api/mp/rooms/<id>/join` | `{roomId, ticket, expiresAt, dataHost, dataPort, nativeDataPort}`; `404`, если комнаты нет; `409 full`, если мест нет (места считают и подключённых гостей, и выданные пропуска) |
| `POST /api/mp/rooms/<id>/close` | закрывает комнату и все её потоки; только хост |

`players` — подключённые гости (хост в комнате не считается, он подключается к своему серверу по loopback). `maxPlayers` по умолчанию 16, от 1 до 32 (настраивается).

## Запуск и проверка

Зависимостей нет: Node.js 20+ и встроенные модули (`https`, `tls`, `fetch`).

```sh
cd relay
npm test
```

На VPS (Debian 13, Node 20):

```sh
install -d /srv/dtre-relay
cp -r src package.json /srv/dtre-relay/
install -m 0600 deploy/relay.env.example /etc/dtre/relay.env
install -m 0644 deploy/dtre-relay.service /etc/systemd/system/
systemctl daemon-reload
systemctl enable --now dtre-relay
```

Проверка снаружи (сертификат `builds.dark-team.ru` действителен, пока DNS указывает на этот VPS):

```sh
curl --resolve builds.dark-team.ru:18444:45.9.15.46 https://builds.dark-team.ru:18444/api/health
```

## Что подключено

- Сам relay работает на VPS (`builds.dark-team.ru:18444` — API, `:18445` — данные по TLS, `:18446` — данные по родному TCP для игры).
- Сервер openRTS: `--local`, `--no-consoles`, `--host-nick` / `--host-token` (игрок-хост получает права диспетчера и остаётся игроком), `--relay <host:port> <room> <secret> <streams>` (исходящий пул потоков к relay, без входящего порта на ПК хоста).
- Клиент (`viewer` и меню): вход в комнату по коду через релей (`RtsConnection::connect` с `relay_room` / `relay_ticket`), `--mp-host`, `--mp-password`, `--mp-relay-room`, `--mp-relay-ticket`. В меню «Мультиплеер» две вкладки: «Событие» (событие сайта, общий сервер) и «Публичные комнаты» (список публичных комнат relay, вход по коду, создание комнаты и лобби хоста).
- Хост в своей комнате запускает `openrts-server.exe` рядом с игрой, сажает себя игроком с Track control и консолью диспетчера; поезда и назначения — на сервере хоста.

## Что ещё не сделано

- Сайт dark-team.ru не менялся: API комнат живёт на relay (`builds.dark-team.ru:18444`), а не на сайте; модерации публичных комнат и привязки к банам через сайт пока нет (токен аккаунта проверяется через `validate-token`).
- Сертификат и имя: используется `builds.dark-team.ru`; при появлении `relay.dark-team.ru` надо поменять `RELAY_PUBLIC_HOST`, сертификат в `/etc/dtre/relay.env` и базовый адрес API в `game/src/mp_rooms.cpp`.
- Назначение поезда через само меню Track control и приём пакетов хоста проверены сборкой и запуском, но не прокликивались вживую (проверено: создание комнаты, пул потоков relay, вход хоста-игрока и гостя по пропуску через relay, ожидание поезда гостем).
