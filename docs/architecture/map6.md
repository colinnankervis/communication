# MAP6 (communication)

## Viewport (Phase 1, built)

Extract centered 9×9 (actor at local (4,4)). Origin may be negative. Cells outside the world are empty (terrain_id 0). Carry origin/offset, publisher tag, world_gen, per-cell watermarks. Viewport-only remains a supported consumption mode.

## Local belief maps (Phase 2, not built)

One authoritative MAP6 per player and per instantiated caste, living in this process.
Paths:
- /home/gamed/<gamename>/comm/players/<display_name>/<mapname>.str
- /home/gamed/<gamename>/comm/agents/<stored-display-name>/<mapname>.str

On first connection allocate empty map (terrain_id 0). flush=on loads existing file or writes empty file; flush=off is RAM-only.
Per-account belief_map flag (read at login): clear → do not allocate, viewport only.
System-channel request returns chunked snapshot of the map. Thereafter every viewport is merged here (sole writer) then sent on the actor channel.
Client and agent caches are never authoritative.

## Phase 3 pub/sub (not built)

If belief_map flag is set and the login is a team member:
- after local merge, publish the viewport to the team channel,
- on receipt of a teammate viewport, merge it into the local belief map.
Flag clear: ignore map traffic (other bus messages still possible).
This process remains the sole writer of its local belief map. The message process stores no map.

## Persistence

flush=on writes the local belief map; flush=off does not. Message process performs no map I/O.
