# MAP6 (communication)

## Viewport (Phase 1, built)

Extract centered 9×9 (actor at local (4,4) of the window). The session thread stitches that window from the present leaves it touches. A window that crosses leaves is assembled from those leaves, up to four. Cells in a leaf image are leaf-local. World is local plus the leaf origin `(lx * side, ly * side)`. `ruleset6_extract_viewport` is not called with world coordinates against a leaf image. A carried player or agent is centered on the positioned holder, walking out through a holder that has no cell. The wire object list and the name table omit that carried record. Origin may be negative. The stored x and y stay that unwrapped slot. Terrain and watermark are read from the leaf that owns the coordinate after it wraps onto the world. A wrapped cell whose leaf is absent is terrain 0 and watermark 0. The wire record stays one origin and 81 cells. Preview bytes are not sent. Carry origin/offset, publisher tag, world_gen, per-cell watermarks. Viewport-only remains a supported consumption mode. Fd 16 is the read-only scaffold and fd 9 is the read-write queue slab, required when the control region is ready and `map_count` is 1.

## Team map channel (built)

This process does not keep a map. It does not allocate a square, merge a window, or write a file. It reads `root_store_location` from the game config and does not open that directory. A missing key, a second line, an empty value, a value longer than 64, or a value that is not one directory component fails startup. `flush`, `simulation_trace`, and `pause` stay unread. A repeated line of an unread key is not a startup error. Simulation still owns `flush`. The working directory is the game directory. This process does not create `<game>/comm`.

The flag is `team_map` on `player_profile` or `agent_profile`, read with the display name at login. A missing row, SQL NULL, or any value other than 1 is clear. Clear sends the centered 9×9 and does not publish or receive viewports. Set, and the login has a team, publishes each stitched window and accepts teammates' windows. Set with no team still does not publish. Chat, desire, and inspect use the bus either way.

`PROTO_VIEW_ACCOUNT` is sent when the flag is set or the login has a team name. A clear flag with a team name sends `team_map` 0 and the name. A clear flag with no team omits the frame. Types 21 and 22 are unused. A frame of either type is rejected and the session drops.

An actor that is not in a published leaf is left out of that observation. The window is not centered on world (0, 0). A player observation with no located actor sends no bundle. A caste with no located actor still sends an empty bundle. The next scaffold fingerprint sends the real window. The snapshot cells are the stitch. A missed scaffold copy reports `world_gen` 0. The session remembers the last non-zero generation it sent. After that, a generation-0 window is not sent and not published.

`PROTO_VIEW_LEAF_GRID` is sent once per session, on the first observation whose `world_gen` is non-zero, once a frame is actually written. A call that writes nothing does not count, and a later observation tries again. `leaves_wide`, `side`, and `leaf_count` come from the scaffold header. `world_gen` is that window's generation. `reserved` is zero. The 16-byte struct is followed by the `root_store_location` name: one length byte, then that many bytes. A missing store name fails the session instead of sending the frame.

The team-membership SELECT runs at login for both flag values and reads `team.name` with the id.

## Scaffold (built)

Fd 16 is the scaffold, mapped read-only after ready. Fd 9 is the queue slab, mapped read-write. The size of fd 9 is the file size. `map[0].nbytes` is the scaffold length. The session thread stitches the 9×9 from the present leaves the window touches. The sample wraps onto the world and the slot coordinate stays unwrapped. The wire snapshot is that 9×9. Message stores no map. The descriptors and the leaf index are `protocol/docs/architecture/scaffold.md`.

## Phase 3 pub/sub (built)

Two rings per game are shared by all teams. The master creates them when its role is `core_daemons=yes` and passes `--bus-read-fd` and `--bus-write-fd`. That role is what spawns this process. One bus thread posts and pulls. With no rings, publish and apply do nothing, and Phase 2 is unchanged. One of those flags without the other is a usage error.

The login SELECT is `team_id` and `team.name` with `LIMIT 2`, for both flag values. No row stores team 0 and the login continues. One row stores that id. Two rows fail the login with reason `team membership` and write no denial. A SQL error fails the login as the database being down. An id of 0, or an id that does not fit a uint32, is logged as `team id does not fit` and stored as 0. That login does not publish. A name that is empty, truncated, or not printable ASCII is logged as `team name was not sent` and the frame carries no name. The id is still stored. The account frame is sent when `team_map` is set or the login has a team name. A clear flag with a team name sends `team_map` 0. A clear flag with no team omits the frame.

That read is the last one for the seat. Bind posts a subscribe slot when the login's team is non-zero. Another slot of the same login with the same team does not post again. The last unbind of that login posts `team_id` 0. A flag-clear seat with a team is announced. The logging thread does not query `team_member` after login. A live socket keeps the team it logged in with until it disconnects. A game-master kick or destroy still closes the seat.

If `team_map` is set and the login is a team member, a stitched window whose `world_gen` is non-zero is published (`team_id` in the header) when that body's own position, name, designation, or flags changed, when terrain or flags in its window changed, or when an object that is not another admitted body of this session changed. A sibling caste move does not publish the other bodies. Watermark, generation, sim_tick, health, thirst, and hunger do not publish by themselves. Two bodies whose windows are identical post that window once in the observation. The session keeps one pending window per publisher, up to 128, and a newer copy replaces the pending one. The queue onto the ring holds 128 posts. A window that queue or the publisher table cannot take is counted, and a session logs `team windows dropped N` with the running total.

On receipt, this process packs the viewport into one or more `PROTO_VIEW_MAP_DELTA` frames and writes them on the socket. It does not keep the bytes. A generation-0 viewport is not forwarded once this session has sent a non-zero generation. Encode failure is logged and the socket stays up. A write failure drops the session. Same-login sibling sessions are copied in this process at publish time. A received viewport is not published again. A player session and an agent session both forward after the first observation.

Flag clear: ignore map traffic. The subscribe for that login still goes out, so team chat can reach the seat.

The message process stores no map.

A login may belong to at most one team.

## Persistence

This process does not write a map. The message process performs no map I/O. Simulation still owns `flush`. This process reads `root_store_location` and puts that name on `LEAF_GRID`.
