# Family routing (communication)

Companion to protocol `phase2a-family-protocol.md` and simulation `agent-spawn.md`.

## Logins

A type 2 agent key has one live connection. A second login of that key is closed.

A type 3 family key has one live connection per loaded caste. The running daemon still closes the second login of a family. This note replaces that refusal. The sockets share the family account and are distinguished by `caste.id`, which the slot presents after `LGN1`. `LGN1` stays 32 key bytes.

A type 2 or type 3 login does not `ENTER`. The session account is not a unit. Player login still `ENTER`s.

## Routing rules

- `family_membership` names the family. It does not select the connection.
- `caste.id` selects the connection. The agenthost allocated it. A second registration of an id already held closes the new socket and leaves the first up.
- `caste_type` names the script file. Two armies of that script are two connections and two ordinals.
- `actor_id` selects the entity frame on the connection the caste id already picked. It is 1:1 with a body and is not the session account.
- A frame with no `actor_id` is the system frame. Spawn, death, desires, and inspection use it.
- A `none` caste has only that frame. `spawnunit` does not create a body for it.
- Spawn and death arrive on the system frame before the first entity view of that body, and before that view stops.
- Entity snapshots and deltas are per unit `actor_id`, on that same connection.
- An inbound command for a unit `actor_id` goes to the connection whose roster contains it.

## Errors

A load or attach failure is returned on the agenthost control channel. The host deletes a caste row it just inserted. A `spawnunit` whose caste has no live connection creates no entity.

## Player path

Inspection and desire pushes from a player arrive from the message service and are forwarded to the caste loaded to receive them. That caste is the one the family loaded for the role. This cut does not enforce one over-mind per family. A script loaded `none` is the shape that receives those pushes and has no body.

## Done

- Type 2 is one connection per key. Type 3 is one connection per caste.
- `caste.id` picks the connection. The unit `actor_id` picks the entity.
- Login does not create a body.
- `spawnunit` and unit death are simulation frames. Load and unload are the agenthost channel.
