# MAP6 (communication)

Companion to protocol docs/architecture/map6.md.

## Viewport

Ruleset 6 arm: extract the centered 9×9 from the published world, actor at local (4,4). Origin may be negative. Cells outside the world are empty, terrain 0. Fill origin, publisher, `world_gen`, and per-cell watermarks. Honor `PROTO_VIEW_MORE` for chunks. An `OBJECT_REPLACE` whose new cell is outside that window is sent as `OBJECT_REMOVE`, so the body leaves the observer's view. An `OBJECT_ADD` outside the window is dropped. A change of origin sends a fresh snapshot. The Ruleset 5 arm still sends that ruleset's own image. Movement and affordances are `ruleset/docs/architecture/ruleset6.md`.

## Belief maps

Not built. No program writes these files. This is the next map cut. One sparse MAP6 belief map per player and per instantiated caste (`caste.id`). The directory name is that observer's persisted display name. `<mapname>` is the `root_store_location` key in `<gamename>.conf`.

- /home/gamed/<gamename>/comm/players/<display_name>/<mapname>.str
- /home/gamed/<gamename>/comm/agents/<display_name>/<mapname>.str

There is no `families/` directory. A family is not an observer.

On first connection this process creates the in-memory map, every cell terrain 0. If `flush` is on and the file is absent, it writes that empty file. If the file exists, it loads it. The initial load is a system-channel request with no `actor_id`, answered by chunked snapshots (`PROTO_VIEW_MORE` until the final frame). The client reports that load on stdout and stderr. The agent writes success to `agent_log`.

After the 9×9 is sent, this process merges that window into the observer's belief map. It is the only writer. The merged window is what goes out on the actor channel. The client and the worker keep an in-memory copy and do not flush. A belief-map delta names `world_gen` and the highest watermark the receiver holds. A mismatch falls back to a chunked full.

Team maps are the message process, in `message/docs/architecture/team-maps.md`.

## Persistence (`flush`)

Later. Not built. When those files exist, the intended switch is the same `flush` key as the world store:

- flush=off: no belief-map flush thread. The maps would stay in RAM and disappear with the session or game.
- flush=on: a flush thread would write the belief maps to the paths above.

On login the server-side belief map would be loaded when present and the geometry matches. Client and agent local files are never authoritative. World flush is `ruleset/docs/architecture/ruleset6.md`.

## Snapshot path

The viewport section above is the current send. Belief-map load and flush in the persistence section are the later phase. Client and agent files are never authoritative.
