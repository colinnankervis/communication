# MAP6 (communication)

## Viewport (Phase 1, built)

Extract centered 9×9 (actor at local (4,4)). Origin may be negative. Cells outside the world are empty (terrain_id 0). Carry origin/offset, publisher tag, world_gen, per-cell watermarks. Viewport-only remains a supported consumption mode.

## Local belief maps (Phase 2, built)

One belief map per login, in this process. The communication thread is the sole writer. The client and the agent receive image bytes and never a path.

The flag is `belief_map` on `player_profile` or `agent_profile`, read with the display name at login. A missing row, SQL NULL, or any value other than 1 is clear. Clear, or a ruleset other than ruleset6, allocates nothing, does not answer a system-channel request, and sends the centered 9×9 exactly as Phase 1.

Flag set and ruleset6: the map matches the published world. Every cell starts at terrain_id 0 and watermark 0. `world_gen` is copied from the published image. The per-cell watermark is `sim_tick`.

The file, when `flush=on` and the directory name can be a path, is

- `<cwd>/players/<core.users.username>/<basename>`
- `<cwd>/agents/<agent_profile.agent_name>/<basename>`

The parent sets cwd to `<game>/comm`. `<basename>` is the last path component of `root_store_location`. That value already includes `.str` when the sample config does, so this process does not append a suffix. A player directory is `core.users.username` on every login, including when `player_profile.display_name` is set. HELLO still sends that display name. This process does not follow a display-name change. The agent directory is `agent_profile.agent_name`. Two caste logins of one agent share that agent's file. A name that cannot be a path, a missing username, `flush=off`, a missing `flush` key, or a missing `root_store_location` stays in RAM. The value `objects` is not a write mode.

A missing file is created empty (temp, fsync, rename). A short or bad file is replaced with the empty image. A write error is logged and the session keeps the RAM image and the 9×9 path.

Every 9×9 built for an actor of this login is merged by world coordinate, then sent unchanged on the actor channel. Cells outside the world are not stored. An object inside the window is inserted or updated. A remembered object inside the window that this viewport does not show is dropped. Objects outside the window stay. Affordances and cargo are not stored. A window `world_gen` that differs resets the image, then the merge continues. `flush=on` writes after a generation whose merge changed the image, and again when the session ends.

A system-channel request (`PROTO_VIEW_MAP_REQUEST`, no actor_id) is answered from this image. Each frame is one slice of at most `PROTO_VIEW_MAX_CELLS` cells, with that slice's origin. `PROTO_VIEW_MORE` is set on every frame except the last. Objects travel with the slice that contains them. A request that names the current `world_gen` and a base watermark is one delta of newer cells and objects, or the chunked image when the ops would pass `PROTO_DELTA_MAX` or the base does not match. A clear flag consumes a well-formed request and sends no frames.

The team-membership SELECT runs at login for both flag values.

## Phase 3 pub/sub (not built)

Two rings per game are shared by all teams (created by the master).

If belief_map flag is set and the login is a team member:
- after local merge, publish the viewport (with team_id) to the comm→message ring,
- on receipt of a teammate viewport from the message→comm ring, merge it into the local belief map.

Flag clear: ignore map traffic.

This process remains the sole writer of its local belief map. The message process stores no map.

If a live session’s team is deleted or its membership row vanishes, write an error and force the disconnect.

A login may belong to at most one team.

## Persistence

`flush=on` writes the local belief map. `flush=off` does not. The message process performs no map I/O.
