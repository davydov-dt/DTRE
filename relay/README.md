# openRTS relay: пользовательские комнаты

Relay для комнат, которые создаёт игра хоста: реестр комнат (публичный список и вход по ID), одноразовые пропуска и пересылка игрового трафика между хостом и гостями. Игровые пакеты relay не разбирает и не хранит; физика и мир остаются на компьютере хоста.

## Как устроено

- **API комнат (HTTPS, порт 18444)** — вход по токену аккаунта dark-team.ru: relay проверяет токен через `POST https://dark-team.ru/api/launcher/validate-token` и кэширует результат на 30 с. Токен никуда не пишется и не возвращается.
- **Данные (TLS, порт 18445)** — после строки рукопожатия соединение становится прозрачным потоком байт к игре:
  - `HOST <roomId> <hostSecret>\n` — поток хоста из его пула; relay отвечает `OK\n`, когда нашёлся гость (до этого молчит), затем пересылает байты в обе стороны;
  - `JOIN <roomId> <ticket>\n` — гость с одноразовым пропуском из `/join`; relay отвечает `OK\n` при паре с потоком хоста, иначе `ERR no-host\n` через `RELAY_PAIR_TIMEOUT_MS` (5 с).
- **Приватная комната** не попадает в список и доступна только по своему 8-символьному коду (Crockford base32, генерируется CSPRNG). Ответ на несуществующую и приватную комнату одинаковый.
- **Публичная комната** видна в `GET /api/mp/rooms`, пока хост шлёт heartbeat (раз в ~10–15 с); без него комната истекает через 45 с, и relay закрывает все её потоки.
- Состояние комнат — в памяти процесса: перезапуск relay закрывает комнаты (игра увидит обычное закрытие соединения).

## API

Все ответы — JSON; ошибки: `{"error":{"code":"...","message":"..."}}`. Кроме `/api/health`, нужен заголовок `Authorization: Bearer <токен аккаунта dark-team.ru>`.

| Запрос | Ответ |
|---|---|
| `GET /api/health` | `{ok, rooms, players, tunnels, waitingHosts, waitingClients}` |
| `GET /api/mp/rooms` | `{rooms:[{roomId,visibility,title,route,host,players,maxPlayers,protocol,gameVersion,routeHash,createdAt,updatedAt}], now}` — только публичные |
| `POST /api/mp/rooms` | тело `{visibility:"private"\|"public", title, route, maxPlayers?, protocol?, gameVersion?, routeHash?}` → `201 {roomId, hostSecret, visibility, expiresAt, dataHost, dataPort}` |
| `POST /api/mp/rooms/<id>/heartbeat` | продлевает комнату; `{ok, expiresAt, players, maxPlayers}` |
| `POST /api/mp/rooms/<id>/join` | `{roomId, ticket, expiresAt, dataHost, dataPort}`; `404`, если комнаты нет; `409 full`, если мест нет (места считают и подключённых гостей, и выданные пропуска) |
| `POST /api/mp/rooms/<id>/close` | закрывает комнату и все её потоки; только хост |

`players` — подключённые гости (хост в комнате не считается, он подключается к своему серверу по loopback). `maxPlayers` по умолчанию 16, от 2 до 32 (настраивается).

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

## Что ещё не подключено

Сам relay уже работает и проверен тестами (комнаты, приватность, пропуска, туннель). В игре и на сайте пока нет: встроенного сервера в игре хоста, моста «пул потоков relay ↔ локальный сервер», UI комнат и вызовов этого API. Токен аккаунта в API — тот же, что уже хранит меню игры (`account.ini`).
