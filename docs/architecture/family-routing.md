# Caste routing (communication)

Companion to protocol `phase2a-family-protocol.md` and simulation `agent-spawn.md`.

## Logins

Script login is only `PROTO_LOGIN_AGENT` (2). `PROTO_LOGIN_AGENT_FAMILY` is deleted. A type 3 frame is refused. HELLO kind is `PROTO_ACCOUNT_AGENT`. Every script socket's account is `PROTO_AGENT_ACTOR_BASE` plus `agent.id`. Sockets of one key share that account. A second socket is accepted. `close_account` still shuts only the first matching `user_id`.

`caste.id` is the only routing id. The worker slot is a reusable grid cell and is not that id. `agent.id` and `caste.id` can numerically collide. That collision does not select a socket. This cut does not send `caste.id` after `LGN1`. `LGN1` stays 32 key bytes. Frame widths stay TBD.

A type 2 login does not `ENTER`. The session account is not a unit. Player login still `ENTER`s. Script login does not `ENTER` and does not write `proto_comp_identity.family_id`.

## Routing rules

- `caste.id` selects the connection. The agenthost allocated it. The worker slot does not.
- `caste_type` names the script file. Two loads of that script are two connections and two ordinals, for example `harvest-1` and `harvest-2`.
- `actor_id` selects the entity frame on the connection the caste id already picked. It is 1:1 with a body and is not the session account.
- A frame with no `actor_id` is the system frame. Spawn, death, desires, and inspection use it.
- A script that should not own a body is never the target of `spawnunit`.
- Spawn and death arrive on the system frame before the first entity view of that body, and before that view stops. `spawnunit` is not built. It takes `caste.id`.
- Entity snapshots and deltas are per unit `actor_id`, on that same connection.
- An inbound command for a unit `actor_id` goes to the connection whose roster contains it.

## Errors

A load or attach failure is returned on the agenthost control channel. The host deletes a caste row it just inserted. A `spawnunit` whose caste has no live connection creates no entity.

## Player path

Inspection and desire pushes from a player arrive from the message service and are forwarded to the caste loaded to receive them. This cut does not enforce one over-mind. A script that should not own a body is the shape that receives those pushes.

## Done

- Script login is type 2. A second socket of the same key is accepted.
- `caste.id` picks the connection. The unit `actor_id` picks the entity. The slot does not.
- Login does not create a body.
- `spawnunit` and unit death are simulation frames. Load and unload are the agenthost channel. `spawnunit` is not built.
