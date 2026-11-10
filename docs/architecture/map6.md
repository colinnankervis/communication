# MAP6 (communication)

Companion to protocol docs/architecture/map6.md.

## Belief maps

Communication threads maintain the authoritative per-observer belief maps. After building and sending a centered 9×9 (or delta) they merge the same data into:

- /home/gamed/<gamename>/players/<playername>/<mapname>.str
- /home/gamed/<gamename>/agents/<agentname>/<mapname>.str
- /home/gamed/<gamename>/families/<familyname>/<mapname>.str

The `families/` path is a leftover name. STR, MAP, and OBJ still store family fields. Leave them. The MAP6 pass is what removes them.

Maps start empty/sparse. Team maps are owned by the message process (later cut).

## Persistence (`flush`)

- flush=off: no flush threads. Belief maps are RAM-only and disappear with the session or game.
- flush=on: flush threads write the belief maps to the paths above.

On login the server-side belief map is loaded when present and geometry matches. Client/agent local files are never authoritative.

## Snapshot path

Ruleset6 arm only: extract 9×9 centered on the entity, fill origin/offset, publisher tag, geometry id, and per-cell watermarks, honor PROTO_VIEW_MORE for chunks. Ruleset5 path unchanged. Pass header fields through; do not interpret them beyond placement into the belief map.
