# Family demux (communication)

Companion to protocol docs/architecture/family-demux.md.

## On family login (type 3)

- Load the family_actor roster (already supported).
- Fan views out per relevant actor_id.
- Route an inbound command or capability-request to the worker that
  owns that actor_id.

## Routing

No shared memory with the message host is required for this.
Routing is by actor_id on the frames communication already handles.
A frame without an actor_id is a singleton (the connection's account).
