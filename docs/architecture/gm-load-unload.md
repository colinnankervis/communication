# GM load / unload / slots routing

Post-Phase-1. Companion to protocol and agent `gm-load-unload.md`.

Communication receives the GM admin frame (`slots`, `load`, or `unload`, plus worker/slot/selector/`caste_id` as appropriate) and forwards it to the agenthost for that game. It does not create or destroy entities and does not interpret the slot.

The only world-visible effect is the ordinary LEAVE that already occurs when a worker connection drops on CLEAR. The `slots` query has no world effect. No new simulation frames are generated on this path.
