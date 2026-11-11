# Caste demux (communication)

Companion to protocol `docs/architecture/family-demux.md`.

## On script login (type 2)

- There is no `family` table and no `family_actor`. Do not read either.
- Do not `ENTER`. The connection starts with zero bodies. Login does not spawn a body.
- Accept another login of the same agent key. Sockets of that key share `PROTO_AGENT_ACTOR_BASE` plus `agent.id`. `close_account` still shuts only the first matching `user_id`.
- A type 3 frame is refused. `PROTO_LOGIN_AGENT_FAMILY` is deleted.
- After HELLO the worker sends `PROTO_VIEW_CASTE` (type 15, 8 bytes). `caste.id` is the routing id and is not inside `LGN1`. The worker slot is not that id.
- Each generation is one view bundle on that socket. Birth and death are type 16 (24 bytes) and are stored before the bundle. The bundle has one entry per admitted actor, addressed by `actor_id`. Each entry carries that body's afford row and cargo.

## Routing

A caste capability is CAP1 plus the s-expression. The header actor must be admitted on that socket. That actor's annex stores the s-expression alone. One unacknowledged command is accepted per actor. A frame without an `actor_id` is the system frame of that connection, not "the account is the body."

Load, unload, and drop go to the agenthost. `spawnunit` and unit death go to the simulation. `spawnunit` is action 20 and takes `caste.id`.
