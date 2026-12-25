# bench.openrts.dev

The openRTS benchmark's results site: the launcher's **Send to the site**
button posts a result here, the site checks it, keeps it and gives back the
page's link and a delete key (docs/benchmark.md, "The site"). A Cloudflare
Worker in plain JavaScript with a D1 database, on the free plan.

The game does not send its result file (`openrts-bench/2`, every frame:
0.5-6 MB). It sends `openrts-bench-upload/1`: the same keys, each part's
`frames` replaced by `series`, the frame times in bins of 0.1-10 s (at most
300 a part) that the game works out: a bin's frame count, fastest, slowest
and mean frame, the processor's and the video card's means, the frames with
the video card's time and with loading. The page's graph is those bins; the
frames stay on the player's computer. `/r/<id>.json` gives back the upload
as it came. `test/to-upload.mjs` makes the same upload from a result file
(the tests' input; the end-to-end check compares it with the game's).

| file | what |
|---|---|
| `src/index.js` | the routes: upload, delete, the pages, the raw JSON, the list |
| `src/validate.js` | the JSON checked key by key (`openrts-bench-upload/1`), path-like text cut out, the nick cleaned |
| `src/pagedata.js` | what a page draws, worked out once at upload (the bins as the graphs' columns) |
| `src/render.js`, `src/chart.js`, `src/i18n.js`, `src/html.js` | the pages (Russian, `?lang=en`), the inline SVG graph |
| `src/discord.js` | the post to the channel's webhook (if set) and its delete |
| `schema.sql` | the database (safe to run again) |
| `test/run-tests.mjs` | the tests against `wrangler dev --local` |
| `test/to-upload.mjs` | the game's upload made of a result file, for the tests |

## Run it locally

```
cd services/bench-site
npm install
npm run db:local          # the schema into the local database (.wrangler/)
npm run dev               # http://127.0.0.1:8787
```

The game against it: `openrts_game --bench-site http://127.0.0.1:8787`
(or `OPENRTS_BENCH_SITE=http://127.0.0.1:8787`); the game sends plain http
only to this computer. `npm test` starts its own `wrangler dev` on a free
port with a fresh database in `test/.out/` and a stand-in Discord on
127.0.0.1, and stops both.

Nothing here touches Cloudflare's servers: `--local` everywhere, and the
database id in `wrangler.toml` is a placeholder.

## Limits, and why

| limit | value | why |
|---|---|---|
| JSON | 256 KB unpacked, 256 KB sent | the game's upload does not grow with the FPS: an ordinary 90 s run ~8 KB, a full 6 × 40 s ~45 KB, the most the game can make (6 parts × 300 bins, every time 7 digits) ~150 KB |
| parts, bins | 8 parts, 400 bins a part | the game makes 6 and 300 |
| frames | 10 000 000 a part (counted in the bins, not sent) | 600 s at 16 000 FPS |
| uploads | 5 a minute from one place (`UPLOAD_LIMIT`) | a script cannot fill the database |
| deletes | 20 a minute from one place (`DELETE_LIMIT`) | guessing keys is pointless (32 random bytes) but still limited |
| uploads in all | 120 an hour (`UPLOADS_PER_HOUR`) | a brake on a flood from many places |
| Discord | 6 posts a minute in all (`DISCORD_POSTS_PER_MINUTE`) | a webhook's own limit is about 30 a minute; the channel stays readable |
| the nick | 32 characters: letters, digits, spaces, `-`, `_` | no markdown, mentions or links in the page or in Discord |

"From one place" is keyed by a SHA-256 of the client's address with the day
and the action. The address is never stored: not in the database, not in
`console.log`, and the Worker's logs are off (`observability.enabled =
false`). The tests check the local database's files and the local logs for
the addresses they used.

CPU time: a free Worker has 10 ms a request. `npm test` measures the
upload's work in Node (gunzip, `JSON.parse`, the checks, the page data) for
the largest upload the cap lets in: 8 parts × 296 bins of the longest
numbers, 64 passes and 8 notes a part, 262 KB: about 1.0 ms on the
developer's PC (9800X3D); and for the most JSON tokens under the cap (256 KB
of single digits, refused): about 0.5 ms. A real full run (6 × 40 s,
~45 KB) is a fraction of that. The test fails above 5 ms.

The free plan's D1 database holds 500 MB. A result keeps its upload
gzip-packed (2-10 KB) and its page data (the same numbers as JSON text,
not packed: 5-45 KB): some 10 000 results or more. If it fills, the raw
JSON moves to R2 (the `raw_chunks` table is the only place it lives). A
flood at the hourly cap (120 of the largest) would add about 60 MB an hour,
so watch the size (`wrangler d1 info`) and lower `UPLOADS_PER_HOUR` if
needed.

## Deploy (not done yet: the developer decides)

Run from `services/bench-site`, logged in with `npx wrangler login`. The
zone openrts.dev must be in the same Cloudflare account.

1. Create the database:

   ```
   npx wrangler d1 create openrts-bench
   ```

   It prints a `database_id`: put it in place of
   `REPLACE-WITH-THE-ID-FROM-wrangler-d1-create` under
   `[[env.production.d1_databases]]` in `wrangler.toml` (the id is not a
   secret, but keep the top-level placeholder as it is).

2. Apply the schema:

   ```
   npx wrangler d1 execute openrts-bench --remote --env production --file schema.sql
   ```

3. The Discord webhook (optional; without it nothing is posted), in a
   separate terminal so the URL stays out of any log or file:

   ```
   npx wrangler secret put DISCORD_WEBHOOK --name openrts-bench
   ```

   and paste the webhook's URL when asked. (On a first deploy wrangler may
   ask to create the Worker first: then run step 4 and come back.)

4. Deploy:

   ```
   npx wrangler deploy --env production
   ```

5. The custom domain: `routes = [{ pattern = "bench.openrts.dev",
   custom_domain = true }]` under `[env.production]` makes Cloudflare create
   the DNS record and the certificate on deploy. Check it:

   ```
   curl -sI https://bench.openrts.dev/
   ```

   If the record was not made (the zone in another account), add the
   custom domain in the dashboard: Workers & Pages → openrts-bench →
   Settings → Domains & Routes → Add → Custom domain → `bench.openrts.dev`.

After a change: `npm test`, then step 4 again. The schema only grows
(`CREATE ... IF NOT EXISTS`): run step 2 again after adding a table.
