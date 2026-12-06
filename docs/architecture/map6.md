# MAP6 (communication)

## Viewport (Phase 1, built)

Extract centered 9×9 (actor at local (4,4) of the window). The session thread stitches that window from the present leaves it touches. A window that crosses leaves is assembled from those leaves, up to four. Cells in a leaf image are leaf-local. World is local plus the leaf origin `(lx * side, ly * side)`. `ruleset6_extract_viewport` is not called with world coordinates against a leaf image. A carried player or agent is centered on the positioned holder, walking out through a holder that has no cell. The wire object list and the name table omit that carried record. Origin may be negative. A cell whose leaf is absent, or whose world coordinate is outside the scaffold, is terrain 0 and watermark 0. The wire record stays one origin and 81 cells. Preview bytes are not sent. Carry origin/offset, publisher tag, world_gen, per-cell watermarks. Viewport-only remains a supported consumption mode. Fd 16 is the read-only scaffold and fd 9 is the read-write queue slab, required when the control region is ready and `map_count` is 1.

## Local belief maps (Phase 2, built)

One belief map per login, in this process. The communication thread is the sole writer. The client and the agent receive image bytes and never a path.

The flag is `belief_map` on `player_profile` or `agent_profile`, read with the display name at login. A missing row, SQL NULL, or any value other than 1 is clear. Clear, or a ruleset other than ruleset6, allocates nothing, does not answer a system-channel request, and sends the centered 9×9 exactly as Phase 1.

Flag set and ruleset6: the map matches the published world. Every cell starts at terrain_id 0 and watermark 0. `world_gen` is copied from the published image. The per-cell watermark is `sim_tick`.

The store, when `flush=on` and the directory name can be a path, is one 200×200 image per seen leaf. `<name>` is the basename of `root_store_location` with one trailing `.str` removed. There is no extra `leaf/` directory.

- `<cwd>/players/<core.users.username>/<name>/<leaf>.str`
- `<cwd>/agents/<agent_profile.agent_name>/<caste.display_name>/<name>/<leaf>.str`

`<leaf>` is the leaf index. The parent sets cwd to `<game>/comm`. A player directory is `core.users.username` on every login, including when `player_profile.display_name` is set. HELLO still sends that display name. This process does not follow a display-name change. The agent directory is `agent_profile.agent_name`. The caste directory is `caste.display_name`, stored as `CONCAT(caste_type, '-', ordinal)`, for example `harvest-1`. Each instantiated caste has its own directory. A memory load, `caste_id` 0, stays in RAM. A name that cannot be a path, a missing username, `flush=off`, a missing `flush` key, or a missing `root_store_location` stays in RAM and creates nothing. The value `objects` is not a write mode. A clear flag allocates no belief image and writes no belief file. The 9×9 is the whole view.

A missing leaf file is created empty (temp, fsync, rename, parent fsync) when that leaf is first written. A short or bad file is replaced with the empty image. A write error is logged and the session keeps the RAM image and the 9×9 path. `flush=off` keeps the set in RAM.

Every 9×9 built for an actor of this login is merged by world coordinate into the leaves the window touches. Stored cells are local: the leaf origin is subtracted. Cells outside the world are not stored. An object inside the window is inserted or updated on the leaf that contains its world cell. A remembered object inside the window that this viewport does not show is dropped. Objects outside the window stay. Affordances and cargo are not stored. A window `world_gen` that differs resets the leaf set, then the merge continues. `flush=on` writes each leaf the merge changed, and again when the session ends.

A system-channel request (`PROTO_VIEW_MAP_REQUEST`, no actor_id) is answered from the seen leaves. Each frame is one slice of one leaf, at most `PROTO_VIEW_MAX_CELLS` cells, with that slice's world origin. The union does not have to be a filled rectangle from (0,0). `PROTO_VIEW_MORE` is set on every frame except the last. Objects travel with the slice that contains them, in world coordinates. A request that names the current `world_gen` and a base watermark is one delta of newer cells and objects, or the chunked leaf slices when the ops would pass `PROTO_DELTA_MAX` or the base does not match. A clear flag consumes a well-formed request and sends no frames.

The team-membership SELECT runs at login for both flag values and reads `team.name` with the id.

## Scaffold belief (built)

Fd 16 is the scaffold, mapped read-only after ready. Fd 9 is the queue slab, mapped read-write. The size of fd 9 is the file size. `map[0].nbytes` is the scaffold length. The belief set is the leaves this login has seen. Each seen leaf is one `side`×`side` image (200×200 in this fixture). A leaf never merged has no file and no RAM image. The paths are the ones in the section above. `<name>` does not include `.str`.

`flush=off`, a missing key, or a name that cannot be a path stays in RAM and creates nothing. `flush=on` writes each leaf the merge changed, temp then `fsync` then rename, and fsyncs the parent directory. It writes again when the session ends. A leaf the simulation later punches stays in this set.

The session thread stitches the 9×9 from the present leaves the window touches, then merges by world coordinate into those leaf images. The wire snapshot is still that 9×9. A map request is answered from the leaf set in slices with world origins, one leaf or one slice of a leaf. A window `world_gen` that differs resets the leaf set. Team fan-out still sends the viewport. Message still stores no map. The descriptors and the leaf index are `protocol/docs/architecture/scaffold.md`.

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
