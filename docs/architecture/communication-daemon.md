Communication daemon
====================

The communication daemon is the public face of a game. The master
spawns it as one of the core_daemons and tells it the port, the database,
and the file descriptors. It does not choose those itself. It does
not detach, and it does not spawn further daemons. A line on
stderr starts with the local time, `communication`, and the catalog config name from the `--config` file stem: `communication testgame5:`. The name is absent until that path is accepted.
When the master is writing `/var/log/gamed`, this process's stdout
and stderr are `communication.<host_id>.<game_id>.log` in that
directory. host_id comes from the topology file. game_id is the
catalog id.

The other half is the simulation daemon. They share the memory the
master allocated. They do not talk to each other by socket.


Spawn
-----

`--control-fd` is the control region, fd 4. `--queue-fd` is the
queue slab on fd 9. `--scaffold-fd` is the scaffold memfd on fd 16.
The listener is fd 6. `--map-fd` is not a flag. `--supervisor-fd`
is the unix socket back to the master, fd 3.
`--config` is the game config. This daemon reads `ruleset_name`
and `root_store_location` from it. A missing key, a second line,
an empty value, a value longer than 64, or a value that is
not one directory component fails startup. `flush`, `simulation_trace`, and `pause` are left
unread, and a repeated line of an unread key is not an error.
The parent sets this
process's working directory to the game directory before it runs.
It does not create `<game>/comm`.
`/etc/gamed/communication.cnf`
is described in `docs/etc-gamed.txt`.

In its own main it sets PR_SET_PDEATHSIG to SIGTERM. If getppid is
1, the parent is already gone and it exits 1 before it starts. It
blocks SIGHUP, SIGTERM, SIGINT, and SIGCHLD before it creates
threads, and it ignores SIGPIPE. One thread waits in sigwait.
SIGTERM stops the connection threads and exits. A missing flag
prints a usage line and exits 2.

Once the arguments are accepted, it writes one line per ruleset
export this binary links: `ruleset: <name> abi <version>`. The
name and the version come from that export. It then writes the
same layout magics and versions as the simulation daemon, and
`PROTO_LOGIN_MAGIC` after `PROTO_VIEW_MAGIC`. A magic is the
four characters of its value. Stdout and stderr are
line-buffered, so those lines reach the log as they are written.


Shared memory
-------------

It maps the control memfd read-write. It acquire-loads the ready
word and starts no connection thread before that word is visible.
The simulation is the initializer. This daemon does not initialize
the locks.

When that region says ready and `map_count` is 1, fd 16 and fd 9
are required. Fd 16 is mapped read-only for `map[0].nbytes` bytes.
That length is the scaffold. `map[0].front_offset` stays 0 and is
not a cursor. This process does not take `map[0]`'s rwlock. Fd 9
is the queue slab. Its size is the file size from `fstat`, and the
mapping is read-write. `map_count` 0 maps neither file. `map_count`
above 1 is a bad region.

It stitches a 9×9 for each actor from the present leaves that
window touches. A cell whose leaf is absent, or whose world
coordinate is outside the scaffold, is terrain 0 and watermark 0.
Cells in a leaf image are leaf-local. The wire record is still one
origin and 81 cells. Preview bytes are not sent. It receives actions and queues them on the leaf that
publishes the actor, under that leaf's mutex, then wakes the worker
named by the leaf's owner. An ENTER with `spawn_len` 0, including
a world suggestion (`have_spawn` 1), is posted on leaf 0. CLAIM and LEAVE
with no published cell use leaf 0. An ENTER whose spawn string is
set stays on the actor's published leaf. Simulation chooses the
leaf for a world suggestion. An observation that cannot find
the actor in a published leaf does not stitch a window.
A player sends no bundle until that leaf publishes. A caste with
no located actor still sends an empty bundle. The ENTER annex, the capability annex, and the scan
text stay on the session. The leaf queue's `session_id` is the
control-region session index. `actor_id` stays on the slot.
`reserved1` stays the annex index, or the owner account for
SPAWNUNIT and CLAIM. It does not own the map or the game loop.
Connection threads do not share a session mutex and do not take
the map lock.

This version does not add a map after startup. There is no map
daemon and no lock daemon.

A completed crossing records `PROTO_RESULT_OK` on the leaf the
body left. That result is not resent. A command that reached a
leaf the actor has already left, with no `PROTO_RESULT_OK`, is
not a view result. After that leaf publishes (its sequence
advances and is even), a posted seq with no `PROTO_RESULT_OK`
whose published cell names another leaf is resent there. The
layout is `protocol/docs/architecture/scaffold.md`. The viewport
and the team map channel are `map6.md`.


Login
-----

A client connects and presents the raw key as the login frame in the
protocol repository. Type 1 is a player. Type 2 is a script login.
`PROTO_LOGIN_AGENT_FAMILY` is deleted. A type 3 frame is refused. This
daemon hashes the 32 raw key bytes with SHA-256 and compares the
64 lowercase hex characters in a length-safe way. It is not
`password_hash`. A player login finds the unexpired row in this
game's active-player table. A non-expiring row, or a row with no
expiry, is a denial. It re-reads the role from `core` and attaches
the role it found. The client does not name a database or a role.
Before the connection row, it reads `player_profile` for
`display_name`, `team_map`, `spawn_x`, and `spawn_y`. A missing
row is a successful login with an empty HELLO name and no
suggestion. `spawn_len` stays 0. When both coordinates are set,
they are copied onto the ENTER annex as one absolute world cell.
A null, or only one of the two set, leaves the suggestion clear.
An empty annex still plants on leaf 0. A database error on that
read is a denial and does not write the connection. On success it logs the
connection with `user_id` set and `agent_id` null. There is no
`family_id`. The team-map flag is read with that profile. HELLO
still sends the display name. `core.users.username` is the name
used when the profile has no display name.
One account has one live socket. A second login
for that account is closed and logged as disconnect_second_login.
The display name is copied only when it is a letter followed by
letters, digits, or underscore, at most 32 bytes. Anything else
leaves the HELLO name empty and the login still succeeds.

An agent login looks up the same hash in this game's `agent`
table. It skips every expiry check. On a match it reads
`agent_profile.agent_name` and `team_map` for that agent before it logs the connection.
A missing profile uses `agent.agent_name`. `spawn_len` stays 0.
A database error on that read is a denial and does not write the
connection. The connection row has `user_id` null and `agent_id`
set to the table id. The session account id is
`PROTO_AGENT_ACTOR_BASE` plus that id, and the HELLO kind is
`PROTO_ACCOUNT_AGENT`. `expires_unix` is 0. An id of 0 or an id
at or above the base is a denial. The
slot records an agent flag, so player 1 and agent 1 can both be
online. A second socket of that agent key is accepted. It does
not delete the agent row. Sockets of one key share the account
`PROTO_AGENT_ACTOR_BASE` plus `agent.id`. `close_account` still
shuts only the first matching `user_id`.
A second player login likewise leaves the active-player row in
place, and the first socket stays up.

There is no `family` table. HELLO kind for a script login is
`PROTO_ACCOUNT_AGENT`. `PROTO_ACCOUNT_FAMILY` is deleted. Nothing
issues `1<<30` plus an id. `expires_unix` is 0. The HELLO name is
the agent display name. The logging thread does not load a roster.
A type 2 login does not `ENTER`. Script login does not `ENTER`
and does not write `proto_comp_identity.family_id`. Login does
not spawn a body. After HELLO the worker sends `PROTO_VIEW_CASTE`
(type 15, 8 bytes). Birth and death are `PROTO_VIEW_ROSTER`
(type 16, 24 bytes). `caste.id` is not inside `LGN1`.
The player table
holds `PROTO_CONTROL_REGION_SESSION_CAP` (64) seats. Unfinished
hellos are a separate budget of 16. A stranger address may hold 4.
An address in `core.hosts` has no per-address cap and still counts
toward the 16. An address that cannot be named shares one bucket,
also capped at 4. That set is loaded once before accept. A full
handshake budget is one stderr line, `handshake full` and the
running refusal count, and the socket is closed. That refusal does
not insert `communication_log`. A valid key that then finds the
player table full is still `server full` on that connection's
thread. The login bytes must finish within 5 seconds of accept.
Each login `recv` is limited to the time left on that clock. An envelope longer than the ring payload
closes the socket and is not drained. One stderr line says `bad
size`. The disconnect row does not store that cause.

A refused connection is one line on stderr, written before the
socket is closed. The line names the peer, from getpeername, and
the check that failed: timeout, short read, bad magic, bad
version, bad type, bad size, bad reserved, unknown key, expired,
non-expiring, not a member, team membership, agent id, database
down, caste, already connected, server full, or handshake full.
The account id is included when the
key had already matched. An unknown agent key has no account id.
A bad frame has no account id. A handshake-budget refusal has
none either. The key and the hash stay off
the line. The log row stores the dotted address in `ip`. A denial
stores that cause in `reason`. A handshake-budget refusal does
not. `already connected` stays
`disconnect_second_login` with `reason` null. The stderr line is
unchanged. A quit, an idle close, an expiry close, and a kick stay
in the communication log.

A free slot claims that session index. A player login, with a
published map, queues ENTER for that account and waits until
the simulation has applied it. Under the session mutex, and before
the slot and `write_index` advance, it writes one `proto_enter`
on that session. The annex carries the spawn string, `have_spawn`,
`world_x`, `world_y`, the identity
kind (player, agent, or family), and the wire actor id. Caste
length and singleton stay 0. Script login does not `ENTER` and
does not write `family_id`. A later
command on that session does not rewrite the annex. It then speaks
first, with a view HELLO, one snapshot, and one actions message.
HELLO is 104 bytes. `name_len` is 0 through 32. The counted bytes
are the display name. Bytes past that length are 0, and
`token.bytes` stay 0. A game master stays kind 2. The snapshot includes
the player object. Until a map is published, the cell count, the
object count, and the action count are zero, and it does not read
a command or a heartbeat. The idle limit below still applies. A
published map fills the snapshot from that chunk. The published
image has spare object slots, and `object_count` is the live count.
The actions message is `legal_actions` on the published image.
This daemon reads `ruleset_name` from `--config` and calls
`sim_ruleset6_export` when the name is `ruleset6`. A missing key
exits the process. Any other name exits the process. A later
ruleset is another export beside that call. ruleset6 offers an id
only when the published affordance block has a target for this
observer. W, A, S, and D are 5, 6, 7, and 8: up, left, down, and
right. The frame nbytes is the actions record. The uint16 ids
follow and pad to 4 bytes. A command is queued when its id is in
that list. A cardinal absent from the list is still queued when the
wrapped step leaves the actor's leaf onto a cell that can take a
body. Water, a mountain, and a positioned body refuse that step. A
carried body leaves the cell open. A step that stays on the actor's
leaf still requires the published id. The admission check copies
the actor's leaf, then calls `legal_actions` on that copy, and
reads the destination leaf for that extra cardinal. HARVEST (9) is present when the published block lists that entity.
DEPOSIT (10) is present for this account when the block lists at
least one carried item. The snapshot header carries `ruleset_id` 6
and `sim_tick`. HELLO does not. It does not send a hint. After the
sequence check, the map copy starts at the published `front_offset`.
Zero is the base of the mapping. The copy accepts magic `MAP6`.
The wire view is the centered 9×9: `proto_view6_window`, then 81
`proto_map6_cell` records, then the objects in that window. The
trailer symbols are `proto_map6_*`. When `ruleset_id` is 6, the
bytes after the object list are
a name table: a count, then each positioned object's id and name.
The affordance sets follow that table. `send_affords` takes the
observer and omits another actor's entire DEPOSIT action, targets
included. TRACE_MODE and TRACE_TARGET are omitted the same way.
If that leaves no actions, the actor is omitted.
`proto_view_afford_actor.action_count` is the number of action
records written, not the cache count. Count the survivors, write
that count, then write those actions. The owner's `action_count`
stays the cache count. `actor_count` is the number of actor headers
written. The owning account still receives its own deposit targets.
Movement and harvest of other actors stay. After those sets, this
daemon writes this observer's cargo section, including the empty
16-byte header. It does not write another account's pack. It still
does not write `pub.quantity` or `pub.inventory_count` on the
object records. This daemon does not decide which of the remaining
targets are legal.
Before that snapshot, this daemon sends one `PROTO_VIEW_RESULT`
frame for each applied action of this account in the published
tick. A result is success or a gameplay failure. `PROTO_VIEW_REJECT`
stays the admission failure and is not that record.

A spoken line is `PROTO_VIEW_CHAT`. This daemon posts that payload
unchanged on the comm→message ring and writes a returned copy to
the destination socket. It does not read the scope. A bad length
or a text byte that is not printable ASCII is
`PROTO_VIEW_REJECT_BAD_FIELD` and closes the socket. A spoken
line refreshes the idle clock and does not move the login
deadline. It is not queued, it is not a ruleset action, and it is
not written to the map or to `communication_log`.
`docs/architecture/chat.md`.

With a published map the connection thread polls the socket. About
every 100 milliseconds, if the map generation it last sent has
changed, it sends a snapshot and the same legal actions. That push
is how other players' moves arrive. A heartbeat is not a request
for it. The client reads a stream of view frames.
The snapshot generation on that stream is the highest leaf
generation in the bundle. When that value would not move past the
generation last sent on this socket, the daemon sends one past
that last value. A cross onto a leaf with a lower counter still
replaces the view. Belief storage keeps the leaf counter.

A HEARTBEAT frame is view type 7, `nbytes` 0, and `reserved` 0.
There is no payload. The client may send it after the view HELLO.
This daemon treats that frame as activity. It does not queue it,
it does not send a reply because of it, and it does not write a
communication-log row. For a player, the logging thread sets that user's
`active_player.expires_at` to `COMM_IDLE_SEC` (10 minutes) from now.
The same write is done when the player login is accepted, so HELLO
reports that window. The connection's in-memory deadline moves by
the same amount on a heartbeat. An agent heartbeat refreshes the
idle clock only. It does not write `active_player`, and the
deadline stays 0. A command is also activity, and it does not
change that expiry. The client sequence is 0. This daemon assigns
the sequence and writes the authenticated account into `actor_id`.
An id in the actions list occupies one slot on that session's
queue. A full queue refuses that session only. This daemon does not
move an object. It waits until the simulation has applied that
slot, then sends a new snapshot and the same actions. ruleset6 sends the
result frames described above, then that snapshot. A ruleset6 tick
publishes once, so one observation carries every result for this
account from that tick. Any other id, including ENTER and LEAVE, is
REJECT NOT_ALLOWED, the queue is unchanged, and no snapshot follows.
The connection stays up. A bad frame, including a HEARTBEAT whose
`nbytes` is not 0, is BAD_FIELD and ends the connection. A full
queue is QUEUE_FULL and ends the connection.

On disconnect the daemon queues LEAVE, waits until it is applied,
then logs the disconnect reason. A player row deletes that user's
`active_player` row. An agent row logs `agent_id` as the table id
(the wire account id minus `PROTO_AGENT_ACTOR_BASE`) and does not
delete the agent row or an `active_player` row. There is no
`family_id` on the log.
`PROTO_RESULT_RELEASED` is not a socket close and does not delete
a row. The view result is still sent to the matching observer.
An idle thread
wakes about once a second and walks the connection table. If no
frame has arrived for 10 minutes, or wall time has passed a
deadline that is greater than 0, the thread shuts that socket
down. An agent deadline stays 0, so only the 10-minute silence
closes it. The thread does not close the fd. The read ends on
that shutdown the same way it ends when the client closes. A
player login still checks expiry only when the key is presented.
The HELLO already sent is not replaced. On failure it logs the
denial and closes the connection. There is no error body. A
denial before a match stores no user id and no agent id.
A player denial after the key matches stores `user_id`. An agent
denial after the key matches stores `agent_id`. The row stores
no key and no hash. There is no `family_id`.

An AI agent worker is a client of this process. It is not a child
of this process. The plane host is a child of the master, and it
does not map this memory. The worker's login type is
`PROTO_LOGIN_AGENT` (2). A type 3 frame is refused. After HELLO it speaks the ordinary view
frames. One agent key has one socket per loaded caste. Those
sockets share the agent account, and that caste's units share
its socket. Login does not create those units. After HELLO the
worker sends `caste.id` as type 15.

Each connection thread owns its socket. It hands plain records to
the logging thread and waits its turn there. It does not hold the
database connection. The idle thread does not hold that connection
and does not map the region. The signal thread does not touch the
region or the database client. `accept` returns to the next client
as soon as the connection thread is started. A handshake-budget
refusal closes in the accept loop and does not call the logging
thread. The game listen backlog stays the player-table cap. The
player table is 64 seats. Unfinished hellos are counted apart from
that table. The logging thread is one MariaDB
connection for every player. It reads `core.hosts.address` once
before accept. Expiry refresh and the disconnect
delete are per `user_id`.


Log
---

The logging thread writes the communication log in the game
database: connections, denials, and disconnects. Each row stores
`ip` when the peer can be named. `reason` is set on a denial, on a
`disconnection` caused by a full table, and on a `disconnect_error`
caused by a refused caste. Other disconnect kinds leave `reason`
null. A disconnect row
is disconnect_client, disconnect_idle, disconnect_expiry,
disconnect_error, or disconnect_kick. Kick and destroying a
player use disconnect_kick. A heartbeat is not a row. That log is not the
simulation log and not the operator audit. This thread is the only
one in this process that holds the database connection.

On a player heartbeat it updates `active_player.expires_at`. An
agent heartbeat does not. After a player disconnect is logged for
a connection that held a slot, it deletes that user's
`active_player` row. An agent disconnect does not. A second player login
that was refused is logged as disconnect_second_login and does
not delete the row. A connection closed because the server is
full keeps the older kind disconnection and stores reason
`server full`.
SIGTERM, SIGHUP, and SIGINT are how stop and restart end this
process. The logging thread then deletes every `active_player` row
and the process exits. It does not delete `agent` rows. There is no `family` table. The same
delete runs once when that thread starts, before accept, so a
player row left behind by a killed process is removed on the next
start or restart.
Those statements need UPDATE and DELETE on `active_player`, beside
the SELECT it uses to match a player key, and SELECT on `agent`,
`player_profile`, and `agent_profile`. It does not read a `family`
table or `family_actor`. There is neither table.
It can read membership and insert its log, including `agent_id`.
There is no `family_id`.
It cannot create a database or advance the catalog. MySQL runs on
this logging thread at login, on a heartbeat refresh, and on
disconnect. The connection thread does not hold a database handle.

This file is the public child. The key rules are in the protocol
repository.


Admin log
---------

The same logging thread samples the ring it posts,
`comm-to-message`. It reads `max_occupancy`, computes the highest
threshold crossed, updates `last_threshold` when the value is
higher, and inserts an `admin_log` row. The simulation logger
samples the action queues. The producer path only updates
`max_occupancy`. See `protocol/docs/architecture/control-region.md`.
