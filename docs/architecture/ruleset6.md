# Ruleset 6 (communication)

## Phase 1

Current. The extract is `map6.md` in this directory.

## Phase 2

Built. One belief map per login. The file, the merge, and the system-channel reply are `map6.md` in this directory.

The membership SELECT runs at login and the row is discarded. This phase does not publish or receive. Team tables are `message/docs/architecture/team-maps.md`.

## Phase 3

Not built. When membership test returns true:
- belief-map responses are read from the shared map,
- after local write, enqueue viewport to the team queue.
Communication never writes the shared map.

World flush is `ruleset/docs/architecture/ruleset6.md`. Belief-map flush is the phase 2 section of `map6.md` in this directory.
