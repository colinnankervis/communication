# Ruleset 6 (communication)

## Phase 1

Current. The extract is `map6.md` in this directory.

## Phase 2

Not built. The next map cut is `map6.md` in this directory. One belief map per player and per instantiated caste, under `comm/players` and `comm/agents`.

The membership test in this phase returns false. A placeholder shared-map handle and enqueue point stay unused. Team tables are `message/docs/architecture/team-maps.md`.

## Phase 3

Not built. When membership test returns true:
- belief-map responses are read from the shared map,
- after local write, enqueue viewport to the team queue.
Communication never writes the shared map.

World flush is `ruleset/docs/architecture/ruleset6.md`. Belief-map flush is the phase 2 section of `map6.md` in this directory.
