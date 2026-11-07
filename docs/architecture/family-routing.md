# Family routing (communication)

Companion to protocol `phase2a-family-protocol.md` and agent `phase2b-worker-demux.md`.

## Concurrent logins

Communication accepts any number of concurrent TCP connections that authenticate with the same family key (up to the cap declared in `agenthost.conf`). The key identifies the family. After login, routing is by `actor_id`.

## Routing rules

- `family_membership` selects the set of connections that belong to the family.
- `caste_type` (and `caste_id`) select the lane / owning worker.
- Every routing frame carries `actor_id`.
- Spawn and death frames from simulation are delivered to the appropriate family connection(s) so the worker C-layer can update its roster before the first view.
- Ordinary snapshots/deltas are per-`actor_id`, based on location.
- Inbound commands are routed to the connection that currently owns that `actor_id`.

## Errors

Load failures or attachment errors on the worker are back-propagated so simulation can issue LEAVE.

## Player path

Inspection requests and supervisory desire pushes arrive from the message service (not from the public client path) and are forwarded on the wire to the target family connection. Only the designated over-mind receives desire pushes.

## Done

- Multiple connections per family key.
- Spawn/death and views route correctly by family + `actor_id`.
- Caps enforced.
- Errors propagate back to simulation.
