# Caste routing (communication)

Companion to protocol `phase2a-family-protocol.md` and simulation `agent-spawn.md`.

## Logins

Script login is only `PROTO_LOGIN_AGENT` (2). `PROTO_LOGIN_AGENT_FAMILY` is deleted. A type 3 frame is refused. HELLO kind is `PROTO_ACCOUNT_AGENT`. Every script socket's account is `PROTO_AGENT_ACTOR_BASE` plus `agent.id`. Sockets of one key share that account. A second socket is accepted. `close_account` still shuts only the first matching `user_id`.

`caste.id` is the only routing id. The worker slot is a reusable grid cell and is not that id. `agent.id` and `caste.id` can numerically collide. That collision does not select a socket. `LGN1` stays 32 key bytes. After HELLO the worker sends `PROTO_VIEW_CASTE` (type 15, 8 bytes). Communication checks that the socket is an agent, that the id is 0 or `1..INT32_MAX`, that `caste.agent_id` matches the HELLO account, that a `worker_slot` holds that id with a script, and that no other live socket holds it. `caste_id` 0 skips SQL. A failure closes the socket and does not delete the caste row.

A type 2 login does not `ENTER`. The session account is not a unit. Player login still `ENTER`s. Script login does not `ENTER`. Identity `family_id` stays 0.

## Routing rules

- `caste.id` selects the connection. The agenthost allocated it. The worker slot does not.
- `caste_type` names the script file. Two loads of that script are two connections and two ordinals, for example `harvest-1` and `harvest-2`.
- `actor_id` on a unit is `PROTO_UNIT_ACTOR_BASE` (`1<<33`) plus the object id. It is 1:1 with a body and is not the session account.
- Birth and death are `PROTO_VIEW_ROSTER` (type 16, 24 bytes): `uint32 op` (1 birth, 2 death), `uint32 reserved` = 0, `uint64 actor_id`, `uint64 object_id`. Communication writes them from the published objects of this `caste_id` before the snapshot or delta. The simulation does not open a socket to the worker.
- `spawnunit` is `PROTO_ACTION_SPAWNUNIT` (20), a game-master view command. No registered socket for that caste, and the simulation never sees the action. The simulation checks the cell with the same enterable-cell rule as `CREATE`.
- A Ruleset 6 observation sends that actor's centered 9×9, not the whole world. Results, affordances, and cargo for a unit go only to the socket that admitted that actor.
- An inbound command on an agent socket keeps the unit `actor_id` only when that id was admitted. Otherwise it is refused. A player command stays stamped with the session account.

## Errors

A load or attach failure is returned on the agenthost control channel. The host deletes a caste row only when that load inserted it. Unload keeps the row. `drop` deletes it. A `spawnunit` whose caste has no registered socket creates no entity.

## Player path

Player commands stay on the player socket. This cut has no message service and no desire bus.

## Done

- Script login is type 2. A second socket of the same key is accepted.
- `caste.id` picks the connection. The unit `actor_id` picks the entity. The slot does not.
- Login does not create a body.
- `spawnunit` is action 20 on the game-master view socket. Birth and death are type 16 frames from communication's generation diff. Load, unload, and drop are the agenthost channel. Unload keeps `caste.id`.
