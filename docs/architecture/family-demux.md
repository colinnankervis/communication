# Caste demux (communication)

Companion to protocol `docs/architecture/family-demux.md`.

## On script login (type 2)

- There is no `family` table and no `family_actor`. Do not read either.
- Do not `ENTER`. The connection starts with zero bodies. Nothing in this cut spawns a body.
- Accept another login of the same agent key. Sockets of that key share `PROTO_AGENT_ACTOR_BASE` plus `agent.id`. `close_account` still shuts only the first matching `user_id`.
- A type 3 frame is refused. `PROTO_LOGIN_AGENT_FAMILY` is deleted.
- This cut does not send `caste.id` after `LGN1`. `caste.id` is still the routing id. The worker slot is not that id.
- Fan entity views per unit `actor_id` on that socket.

## Routing

Routing of a unit frame is by `actor_id` after the caste id has selected the connection. A frame without an `actor_id` is the system frame of that connection, not "the account is the body." Frame widths stay TBD.

Load and unload go to the agenthost. `spawnunit` and unit death go to the simulation. `spawnunit` is not built. It takes `caste.id`.
