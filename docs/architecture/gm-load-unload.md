# GM load / unload / slots routing

Companion to protocol and agent `gm-load-unload.md`.

Communication accepts the GM admin frame from a game-master account and forwards it to the agenthost. It does not choose the slot, does not write `caste` or `worker_slot`, and does not create entities.

`loadagent` and `loadfamily` are that forward. The host dials are the later type 2 or type 3 logins. A type 3 login of a family that already has a connection is accepted. The slot then presents `caste.id`.

`spawnunit` is not forwarded to the agenthost. It is a game-master action on the simulation queue, the same path as `CREATE` and `DESTROY`. The birth and death frames that come back are routed by `caste.id` onto the system frame.

The running process still parses the old admin body, still `ENTER`s an agent or family login, and still closes a second family login. Those three behaviors change with this cut.
