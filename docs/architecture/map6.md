# MAP6 (communication)

## Viewport (Phase 1, built)

Extract centered 9×9 (actor at local (4,4)). A carried player or agent is centered on the positioned holder, walking out through a holder that has no cell. The wire object list and the name table omit that carried record. Origin may be negative. Cells outside the world are empty (terrain_id 0). Carry origin/offset, publisher tag, world_gen, per-cell watermarks. Viewport-only remains a supported consumption mode.

## Local belief maps (Phase 2, built)

One belief map per login, in this process. The communication thread is the sole writer. The client and the agent receive image bytes and never a path.

The flag is `belief_map` on `player_profile` or `agent_profile`, read with the display name at login. A missing row, SQL NULL, or any value other than 1 is clear. Clear, or a ruleset other than ruleset6, allocates nothing, does not answer a system-channel request, and sends the centered 9×9 exactly as Phase 1.

Flag set and ruleset6: the map matches the published world. Every cell starts at terrain_id 0 and watermark 0. `world_gen` is copied from the published image. The per-cell watermark is `sim_tick`.

The file, when `flush=on` and the directory name can be a path, is

- `<cwd>/players/<core.users.username>/<basename>`
- `<cwd>/agents/<agent_profile.agent_name>/<caste.display_name>/<basename>`

The parent sets cwd to `<game>/comm`. `<basename>` is the last path component of `root_store_location`. That value already includes `.str` when the sample config does, so this process does not append a suffix. A player directory is `core.users.username` on every login, including when `player_profile.display_name` is set. HELLO still sends that display name. This process does not follow a display-name change. The agent directory is `agent_profile.agent_name`. The caste directory is `caste.display_name`, stored as `CONCAT(caste_type, '-', ordinal)`, for example `harvest-1`. Each instantiated caste has its own file. A memory load, `caste_id` 0, stays in RAM. A name that cannot be a path, a missing username, `flush=off`, a missing `flush` key, or a missing `root_store_location` stays in RAM. The value `objects` is not a write mode.

A missing file is created empty (temp, fsync, rename). A short or bad file is replaced with the empty image. A write error is logged and the session keeps the RAM image and the 9×9 path.

Every 9×9 built for an actor of this login is merged by world coordinate, then sent unchanged on the actor channel. Cells outside the world are not stored. An object inside the window is inserted or updated. A remembered object inside the window that this viewport does not show is dropped. Objects outside the window stay. Affordances and cargo are not stored. A window `world_gen` that differs resets the image, then the merge continues. `flush=on` writes after a generation whose merge changed the image, and again when the session ends.

A system-channel request (`PROTO_VIEW_MAP_REQUEST`, no actor_id) is answered from this image. Each frame is one slice of at most `PROTO_VIEW_MAX_CELLS` cells, with that slice's origin. `PROTO_VIEW_MORE` is set on every frame except the last. Objects travel with the slice that contains them. A request that names the current `world_gen` and a base watermark is one delta of newer cells and objects, or the chunked image when the ops would pass `PROTO_DELTA_MAX` or the base does not match. A clear flag consumes a well-formed request and sends no frames.

The team-membership SELECT runs at login for both flag values and reads `team.name` with the id.

## Scaffold belief (unbuilt)

The built belief image stays one file the size of the published world. The scaffold phase stores the leaves this login has seen. Each seen leaf is one 200×200 image. A leaf never merged has no file and no RAM image.

The directory name is the basename Phase 2 uses as the single file name, including `.str` when `root_store_location` has that suffix. The leaf file is `<leaf>.str` under it:

- `<cwd>/players/<core.users.username>/<basename>/<leaf>.str`
- `<cwd>/agents/<agent_profile.agent_name>/<caste.display_name>/<basename>/<leaf>.str`

`<leaf>` is the leaf index. `flush=off`, a missing key, or a name that cannot be a path stays in RAM and creates nothing. `flush=on` writes each leaf the merge changed, temp then `fsync` then rename, and writes again when the session ends. A leaf the simulation later punches stays in this set.

The session thread stitches the 9×9 from the present leaves the window touches, then merges by world coordinate into those leaf images. The wire snapshot is still that 9×9. A map request is answered from the leaf set in slices with world origins. A window `world_gen` that differs resets the leaf set. Team fan-out still sends the viewport. Message still stores no map. The descriptors and the leaf index are `protocol/docs/architecture/scaffold.md`.

## Phase 3 pub/sub (built)

Two rings per game are shared by all teams. The master creates them when its role is `core_daemons=yes` and passes `--bus-read-fd` and `--bus-write-fd`. That role is what spawns this process. One bus thread posts and pulls. With no rings, publish and apply do nothing, and Phase 2 is unchanged. One of those flags without the other is a usage error.

The login SELECT is `team_id` and `team.name` with `LIMIT 2`, for both flag values. No row stores team 0 and the login continues. One row stores that id. Two rows fail the login with reason `team membership` and write no denial. A SQL error fails the login as the database being down. An id of 0, or an id that does not fit a uint32, is logged as `team id does not fit` and stored as 0. That login does not publish. A name that is empty, truncated, or not printable ASCII is logged as `team name was not sent` and the frame carries no name. The id is still stored. The account frame is sent when the cache was opened. It is also sent when the cache was not opened and the login has a team name, with `belief_map` 0. A clear flag with no team omits the frame.

That read is the last one for the seat. Bind posts a subscribe slot when the login's team is non-zero. Another slot of the same login with the same team does not post again. The last unbind of that login posts `team_id` 0. A flag-clear seat with a team is announced. The logging thread does not query `team_member` after login. A live socket keeps the team it logged in with until it disconnects. A game-master kick or destroy still closes the seat.

If the belief map is set and the login is a team member:
- after each local actor merge that changes the image, publish that viewport (`team_id` in the header) to the comm→message ring. A clock tick alone does not publish. A second body on the same cell does not publish that window again.
- on receipt from the message→comm ring, merge it into the local belief map when this session's team matches.

Same-login sibling sessions are updated in this process at publish time. A received viewport is not published again. Affordances and cargo are not put on the ring. A changed receipt is flushed when `flush=on`. After this session has answered a map request, that window is also sent as a `MAP_DELTA`, so the client's cache updates while it stays connected. The login image is not interrupted by that delta.

Flag clear: ignore map traffic. The subscribe for that login still goes out, so team chat can reach the seat.

This process remains the sole writer of its local belief map. The message process stores no map.

A login may belong to at most one team.

## Persistence

`flush=on` writes the local belief map. `flush=off` does not. The message process performs no map I/O.
