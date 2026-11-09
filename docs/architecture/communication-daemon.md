Communication daemon
====================

The communication daemon is the public face of a game. The master
spawns it as one half of a pair and tells it the port, the database,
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

`--control-fd` is the control region, fd 4. This version passes one
`--map-fd`, the map memfd on fd 5, because the listener is fd 6.
`--supervisor-fd` is the unix socket back to the master, fd 3.
`--config` is the game config. This daemon reads `ruleset_name`
from it and does not read the other keys. The parent sets this
process's working directory to `<game>/comm` before it runs.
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

It maps the map memfd read-only and the control memfd read-write.
It acquire-loads the ready word and starts no connection thread
before that word is visible. The simulation is the initializer.
This daemon does not initialize the locks.

It caches a view for each player from the map. It receives actions
and queues them on that player's session for the simulation's
world thread. It does not own the map or the game loop. Connection
threads do not share a session mutex and do not take the map lock.

This version does not add a map after startup. There is no map
daemon and no lock daemon.


Login
-----

A client connects and presents the raw key as the login frame in the
protocol repository. Type 1 is a player. Type 2 is an agent. Type 3
is a family. This
daemon hashes the 32 raw key bytes with SHA-256 and compares the
64 lowercase hex characters in a length-safe way. It is not
`password_hash`. A player login finds the unexpired row in this
game's active-player table. A non-expiring row, or a row with no
expiry, is a denial. It re-reads the role from `core` and attaches
the role it found. The client does not name a database or a role.
Before the connection row, it reads `player_profile` for that
user. A missing row is a successful login with an empty HELLO name
and an empty spawn string. A database error on that read is a
denial and does not write the connection. On success it logs the
connection with `user_id` set and `agent_id` and `family_id` null.
One account has one live socket. A second login
for that account is closed and logged as disconnect_second_login.
The display name is copied only when it is a letter followed by
letters, digits, or underscore, at most 32 bytes. Anything else
leaves the HELLO name empty and the login still succeeds. The
spawn string is copied when it is 1 to 64 bytes of printable
ASCII. A bad spawn leaves the length 0.

An agent login looks up the same hash in this game's `agent`
table. It skips every expiry check. On a match it reads
`agent_profile` for that agent before it logs the connection.
A missing profile uses `agent.agent_name` and an empty spawn.
A database error on that read is a denial and does not write the
connection. The connection row has `user_id` null and `agent_id`
set to the table id. The session account id is
`PROTO_AGENT_ACTOR_BASE` plus that id, and the HELLO kind is
`PROTO_ACCOUNT_AGENT`. `expires_unix` is 0. An id of 0 or an id
at or above the base is a denial. The
slot records an agent flag, so player 1 and agent 1 can both be
online. A second login for that agent is
disconnect_second_login and does not delete the agent row.
A second player login likewise leaves the active-player row in
place, and the first socket stays up.

A family login looks up the same hash in this game's `family`
table. It skips expiry. The wire account id is
`PROTO_FAMILY_ACTOR_BASE` plus the family table id, and the HELLO
kind is `PROTO_ACCOUNT_FAMILY`. `expires_unix` is 0. An id of 0
is an unknown key. An id whose sum would reach the agent band is
a denial logged with `family_id`. The HELLO name is `family_name`.
The spawn string is `family.spawn_location`. The logging thread
then loads `family_actor` rows for that family, ordered by id, at
most 16. More than 16 is `roster full`: a denial with `user_id`,
`agent_id`, and `family_id` all null, and no connection row. The
roster stays on the connection in this process. It is not spawned
and it is not written into the control region. The one ENTER body
uses the family session actor id, an empty caste, and
`family_id` from the table. A second login for that family is
disconnect_second_login and does not delete the family row.
That refusal is what this process does today. The decided rule,
in protocol `phase2a-family-protocol.md`, keeps it for an agent
key and drops it for a family key: further connections of that
family are accepted, and `caste_id` selects among them. Until
that change lands, this paragraph is the current behavior.
The slot records a family flag beside the agent flag, so the
three kinds do not share a slot. The table
holds `PROTO_CONTROL_REGION_SESSION_CAP` (64) connections. A
further TCP connection is accepted and closed before the login
frame is read.

A refused connection is one line on stderr, written before the
socket is closed. The line names the peer, from getpeername, and
the check that failed: timeout, short read, bad magic, bad
version, bad type, bad size, bad reserved, unknown key, expired,
non-expiring, not a member, agent id, family id, roster full,
database down, already
connected, or server full. The account id is included when the
key had already matched. An unknown agent or family key has no account id.
A bad frame has no account id. A server-full close before
the login is read has none either. The key and the hash stay off
the line. A quit, an idle close, an expiry close, and a kick stay
in the communication log.

A free slot claims that session index. With a published map the
daemon queues ENTER for the authenticated account and waits until
the simulation has applied it. Under the session mutex, and before
the slot and `write_index` advance, it writes one `proto_enter`
on that session. The annex carries the spawn string, the identity
kind (player, agent, or family), `family_id` for a family login,
and the wire actor id. Caste length and singleton stay 0. A later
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
This daemon reads `ruleset_name` from `--config` and calls that
export. A missing key exits the process. ruleset5 offers an id
only when the published affordance block has a target for this
observer. W, A, S, and D are 5, 6, 7, and 8: up, left, down, and
right. The frame nbytes is the actions record. The uint16 ids
follow and pad to 4 bytes. A command is queued only when its id is
in that list. The admission check copies the published front, then
calls `legal_actions` on that copy. HARVEST (9) is present when the published block lists that entity.
DEPOSIT (10) is present for this account when the block lists at
least one carried item. The snapshot header carries `ruleset_id` 5
and `sim_tick`. HELLO does not. It does not send a hint. After the
sequence check, the map copy starts at the published `front_offset`.
Zero is the base of the mapping. The copy accepts magic `MAP5`,
version 6. A ruleset5 image is one `proto_map5_image_bytes` copy
for its cell count. The object modulus check is not used for that
magic. When `ruleset_id` is 5, the bytes after the object list are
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

A SAY frame is one spoken line. The payload is `proto_view_say`:
`account_id`, `text_len` of 1 through 80, `name_len` of 1 through
20, the text, and the name. `sizeof` is 112. Each counted text
byte is printable ASCII. Each counted name byte is a letter or a
digit. Bytes past `text_len` and past `name_len` are 0. The name
is the speaker label on that line. The HELLO display name is a
separate field and is not copied into this 20-byte name. The client sends
`account_id` 0. This daemon writes the authenticated account,
keeps the name bytes, and appends the record to a ring of 32.
Each connection has its own eventfd. Posting a line writes 1 to
every live connection's eventfd, and that connection's thread
sends the record on its own socket. The speaker receives it too.
A new connection starts at the current sequence, so it does not
receive earlier lines. A thread that falls behind the ring skips
to the oldest line still stored and stays connected. A bad
length, a name byte that is not a letter or a digit, a non-zero
tail, or a text byte that is not printable ASCII is
`PROTO_VIEW_REJECT_BAD_FIELD` and closes the socket. A
spoken line refreshes the idle clock and does not move the login
deadline. It is not queued, it is not a ruleset action, and it is
not written to the map or to `communication_log`.

With a published map the connection thread polls the socket. About
every 100 milliseconds, if the map generation it last sent has
changed, it sends a snapshot and the same legal actions. That push
is how other players' moves arrive. A heartbeat is not a request
for it. The client reads a stream of view frames.

A HEARTBEAT frame is view type 7, `nbytes` 0, and `reserved` 0.
There is no payload. The client may send it after the view HELLO.
This daemon treats that frame as activity. It does not queue it,
it does not send a reply because of it, and it does not write a
communication-log row. For a player, the logging thread sets that user's
`active_player.expires_at` to `COMM_IDLE_SEC` (10 minutes) from now.
The same write is done when the player login is accepted, so HELLO
reports that window. The connection's in-memory deadline moves by
the same amount on a heartbeat. An agent or family heartbeat refreshes the
idle clock only. It does not write `active_player`, and the
deadline stays 0. A command is also activity, and it does not
change that expiry. The client sequence is 0. This daemon assigns
the sequence and writes the authenticated account into `actor_id`.
An id in the actions list occupies one slot on that session's
queue. A full queue refuses that session only. This daemon does not
move an object. It waits until the simulation has applied that
slot, then sends a new snapshot and the same actions. ruleset5 sends the
result frames described above, then that snapshot. A ruleset5 tick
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
delete the agent row or an `active_player` row. A family row logs
`family_id` as the table id (the wire account id minus
`PROTO_FAMILY_ACTOR_BASE`) and does not delete the family row.
`PROTO_RESULT_RELEASED` is not a socket close and does not delete
a row. The view result is still sent to the matching observer.
An idle thread
wakes about once a second and walks the connection table. If no
frame has arrived for 10 minutes, or wall time has passed a
deadline that is greater than 0, the thread shuts that socket
down. An agent or family deadline stays 0, so only the 10-minute silence
closes it. The thread does not close the fd. The read ends on
that shutdown the same way it ends when the client closes. A
player login still checks expiry only when the key is presented.
The HELLO already sent is not replaced. On failure it logs the
denial and closes the connection. There is no error body. A
denial before a match stores no user id, no agent id, no family id,
no key, and no hash.

An AI agent worker is a client of this process. It is not a child
of this process. The plane host is a child of the master, and it
does not map this memory. The worker's login type is
`PROTO_LOGIN_AGENT`. A family client uses
`PROTO_LOGIN_AGENT_FAMILY`. After HELLO it speaks the ordinary view
frames. Today one family account has one socket, and a second
login of that family is refused above. The roster stored on that
socket is not a set of extra sockets. The decided rule is one
socket per loaded script, many of them sharing a family key, with
that script's units multiplexed on its own socket.

Each connection thread owns its socket. It hands plain records to
the logging thread and waits its turn there. It does not hold the
database connection. The idle thread does not hold that connection
and does not map the region. The signal thread does not touch the
region or the database client. `accept` returns to the next client
as soon as the connection thread is started. The game listen
backlog is the session cap. The logging thread is one MariaDB
connection for every player. Expiry refresh and the disconnect
delete are per `user_id`.


Log
---

The logging thread writes the communication log in the game
database: connections, denials, and disconnects. A disconnect row
is disconnect_client, disconnect_idle, disconnect_expiry,
disconnect_error, or disconnect_kick. Kick and destroying a
player use disconnect_kick. A heartbeat is not a row. That log is not the
simulation log and not the operator audit. This thread is the only
one in this process that holds the database connection.

On a player heartbeat it updates `active_player.expires_at`. An
agent or family heartbeat does not. After a player disconnect is logged for
a connection that held a slot, it deletes that user's
`active_player` row. An agent disconnect does not. A family
disconnect does not. A second login
that was refused is logged as disconnect_second_login and does
not delete the row. A connection closed because the server is
full keeps the older kind disconnection.
SIGTERM, SIGHUP, and SIGINT are how stop and restart end this
process. The logging thread then deletes every `active_player` row
and the process exits. It does not delete `agent` or `family` rows. The same
delete runs once when that thread starts, before accept, so a
player row left behind by a killed process is removed on the next
start or restart.
Those statements need UPDATE and DELETE on `active_player`, beside
the SELECT it uses to match a player key, and SELECT on `agent`,
`player_profile`, `agent_profile`, `family` (including
`key_hash`), and `family_actor`.
It can read membership and insert its log, including `agent_id`
and `family_id`.
It cannot create a database or advance the catalog. MySQL runs on
this logging thread at login, on a heartbeat refresh, and on
disconnect. The connection thread does not hold a database handle.

This file is the public child. The key rules are in the protocol
repository.
