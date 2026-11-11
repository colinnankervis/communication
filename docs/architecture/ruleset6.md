# Ruleset 6 (communication)

## Phase 1
Extract centered 9×9 viewport (indices 0–8, actor at local (4,4)) from the published Ruleset 6 image into the existing per-actor bundle slot.
Origin/offset may be negative. Cells outside the world are empty (terrain_id 0).
Carry world_gen, per-cell watermarks, and publisher tag (0 for player, actor_id for agent body).

## Phase 2
Own one local belief map per player and per instantiated caste.
Paths use persisted display name and root_store_location from <gamename>.conf.
On first connection: allocate empty map (terrain_id 0). If flush=on, load existing file or write empty file.
System-channel request returns chunked belief map.
Merge every viewport into the local belief map (sole writer) before sending on the actor channel.
Client/agent copies are non-authoritative and never flushed by communication.
Empty team tables exist; membership test returns false.
Placeholder shared-map handle and enqueue point are present but unused.

## Phase 3
When membership test returns true:
- belief-map responses are read from the shared map,
- after local write, enqueue viewport to the team queue.
Communication never writes the shared map.

flush semantics unchanged.
