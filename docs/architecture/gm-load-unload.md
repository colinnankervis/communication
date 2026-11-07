# GM load / unload routing

Post-Phase-1. Companion to protocol and agent `gm-load-unload.md`.

Communication receives the GM admin frame (worker, slot, selector, `caste_id`, load/unload) and forwards it to the agenthost for that game. It does not create or destroy entities and does not interpret the slot.

The only world-visible effect is the ordinary LEAVE that already occurs when a worker connection drops on CLEAR. No new simulation frames are generated on this path.
