# Delta snapshots (communication)

Companion to protocol `docs/architecture/deltas.md`.

## Rules

- Pass delta frames through. Do not interpret the ops.
- Honor a "request full" from the client or agent by asking simulation
  for a full snapshot on the next publish.

## Done

- Deltas reach the observer unchanged.
- A full request produces a full snapshot.
