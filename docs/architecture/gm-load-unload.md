# GM load / unload / slots routing

Companion to protocol and agent `gm-load-unload.md`.

Communication accepts the GM admin frame from a game-master account and forwards it to the agenthost. It does not choose the slot, does not write `caste` or `worker_slot`, and does not create entities.

`load` and `unload` are that forward. `loadagent`, `loadfamily`, `unloadagent`, and `unloadfamily` are not commands. The host dials are later type 2 logins. A type 3 frame is refused. A second socket of the same key is accepted. This cut does not send `caste.id` after `LGN1`.

`spawnunit` is not forwarded to the agenthost. It is not built. It takes `caste.id`. It is a game-master action on the simulation queue, the same path as `CREATE` and `DESTROY`. The birth and death frames that come back are routed by `caste.id` onto the system frame.

The running process forwards the 108-byte admin body. `kind` is 0. It skips `ENTER` for login type 2. System-frame widths stay TBD.
