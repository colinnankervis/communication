# GM load / unload / slots routing

Companion to protocol and agent `gm-load-unload.md`.

Communication accepts the GM admin frame from a game-master account and forwards it to the agenthost. It does not choose the slot, does not write `caste` or `worker_slot`, and does not create entities.

`load`, `unload`, and `drop` are that forward. `loadagent`, `loadfamily`, `unloadagent`, and `unloadfamily` are not commands. The host dials are type 2 logins. A type 3 frame is refused. A second socket of the same key is accepted. After HELLO the worker sends `caste.id` as type 15 (8 bytes). Birth and death are type 16 (24 bytes).

`spawnunit` is not forwarded to the agenthost. It is action 20, a game-master action on the simulation queue. It takes `caste.id`. A typed display name is resolved by the client before that action is sent. Communication queues it only when a socket is registered for that caste. The birth and death frames that come back are type 16 on that connection.

The running process forwards the 108-byte admin body. `kind` is 0. It skips `ENTER` for login type 2.
