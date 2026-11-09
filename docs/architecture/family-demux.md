# Family demux (communication)

Companion to protocol `docs/architecture/family-demux.md`.

## On family login (type 3)

- Do not read `family_actor`. That table is removed.
- Do not `ENTER`. The connection starts with zero bodies.
- Accept another login of the same family key. The running daemon still refuses it.
- The slot presents `caste.id` after `LGN1`. That id selects this socket.
- Fan entity views per unit `actor_id` on that socket.

## Routing

Routing of a unit frame is by `actor_id` after the caste id has selected the connection. A frame without an `actor_id` is the system frame of that connection, not "the account is the body."

Load and unload go to the agenthost. `spawnunit` and unit death go to the simulation.
