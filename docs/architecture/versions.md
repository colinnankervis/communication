# World-version and agent-version (communication)

Companion to protocol `docs/architecture/versions.md`.

## Rule

Pass `world_version` and `agent_version` through on the snapshot and
on the RESULT. Do not interpret them. Do not reject on their values.

## Done

- The fields that simulation stamps arrive unchanged on the wire.
