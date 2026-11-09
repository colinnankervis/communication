# Family routing (communication)

Companion to protocol `phase2a-family-protocol.md` and agent `phase2b-worker-demux.md`.

## Logins

A type 2 agent key has one live connection. A second login of that key is closed.

A type 3 family key has as many live connections as scripts loaded under it. Each connection is one slot on some `agentworker`. Several workers may hold connections for the same family. The compiled limit is 8 connections from one worker. There is no separate cap that forces the family onto one socket.

The daemon today closes a second login of the same family. The rule in this note replaces that refusal for type 3. Type 2 keeps it.

## Routing rules

- Connections that authenticated with the same family key are related. `family_membership` names the family. It does not select the connection.
- `caste_id` selects the connection. It is the integer from `load <worker> <slot> <caste_type> <caste_id>`, and it is unique among live connections of that family. The slot presents it when it logs in. Communication refuses a second connection that presents a `caste_id` this family already holds. The first connection stays up. Another family's `caste_id` 1 is not a collision.
- `caste_type` names the underlying script. Two slots may run the same script. They are different `caste_id`s, and they are different connections. An army each.
- `actor_id` selects the entity frame on the connection that `caste_id` already picked. It is 1:1 with a body.
- A frame with no `actor_id` is the system frame of that connection. Spawn, death, desires, and inspection use it. An over-mind has only this frame.
- Spawn and death are delivered on the matching connection before that body's first entity view, so the worker can update the roster.
- Entity snapshots and deltas are per `actor_id`, from that body's location, on that same connection.
- An inbound command for an `actor_id` goes to the connection whose roster contains it.

## Errors

A load or attach failure on the worker is propagated so the simulation can LEAVE the bodies of that `caste_id`. A birth whose `caste_id` has no live connection is the same kind of error. It does not open a connection.

## Player path

Inspection and supervisory desire pushes arrive from the message service and are forwarded to the target connection. Only the designated over-mind receives desire pushes from a player. The over-mind's roster stays 0. Leaders and multi-unit scripts receive desires from a leader or the over-mind on their system frame.

## Done

- Type 2 is one connection per key. Type 3 is many connections per key.
- `caste_id` picks the connection. `actor_id` picks the entity on it.
- Spawn, death, and views for one script share that script's socket.
- Caps are the worker's slot count, not one socket per family.
- Errors propagate back to the simulation.
