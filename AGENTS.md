## Project instructions

- The public face of a game. `communication.c` is the program. `build/communication` is the binary. The master passes the listen fd, the control fd, the queue fd, the scaffold fd, the database, and the port. The master role `core_daemons=yes` is what spawns this process, and that spawn passes `--bus-read-fd` and `--bus-write-fd`. This process does not choose them and does not spawn further daemons. The bus is one thread. Its working directory is `<game>/comm`. When the control region is ready and `map_count` is 1, this process requires `--queue-fd 9` and `--scaffold-fd 16`. Fd 9 is the queue slab, mapped read-write. Fd 16 is the scaffold, mapped read-only. `map[0].nbytes` is that scaffold's length. `map[0].front_offset` stays 0 and is not a cursor. This process does not take `map[0]`'s rwlock. A view is a 9×9 stitched from the present leaves the window touches. A command is enqueued on the actor's leaf queue, then that leaf's owner is woken. An ENTER with no coordinates is posted on leaf 0. Belief, when the flag is set, is one 200×200 image per seen leaf under `players/<username>/<name>/leaf/<leaf>.str` or `agents/<agent_name>/<caste>/<name>/leaf/<leaf>.str`. `<name>` is the basename of `root_store_location` with a trailing `.str` removed. A clear flag allocates no belief image. That path is `docs/architecture/communication-daemon.md` and `docs/architecture/map6.md`.
- It links `libruleset6.a` and selects `sim_ruleset6_export` when `ruleset_name` matches. An unknown name exits. A later ruleset is another export beside that call. The ruleset body stays in the ruleset repository. This process extracts the centered 9×9 and sends it on the session. It does not decide movement, harvest, or affordances.
- It does not talk to simulation by socket. They share the memory the master allocated. One thread per accepted socket, up to the session cap. The logging thread is the only holder of the database connection.
- `config/communication.cnf` is the MariaDB sample. The installed file is `/etc/gamed/communication.cnf`.
- `docs/architecture/communication-daemon.md` binds spawn and login. `docs/architecture/map6.md` binds the viewport, the belief map, and the team publish. `make test` builds and runs `token_test`, `belief_test`, and `bus_test`.
- `build/` is compiler output.

## Branch rules

- Work on `code`. That branch is the source of truth for the programs and the notes. Update markdown there.
- `docs` is the branch the Grok.com web UI pushes. A session may add markdown under `docs/architecture` there. `merge-to-main.sh docs` merges that branch into `main`. `merge-to-main.sh code` merges `code` into `main`. Then `sync-lanes.sh` brings `main` back into `code` and `docs`.

## Architecture notes

Each decision has one owner. Another repository keeps a note only when that process does something the owner does not already say.

| Decision | Owner |
|---|---|
| Frame layouts, action ids, result codes | protocol |
| Movement, harvest, affordances, the store, the entity set | ruleset |
| Tick, queue, save thread, which export runs | simulation |
| What is extracted and sent on a session | communication |
| Drawing and keys | client |
| Readout and the script worker | agent |
| Tables and grants | historian |
| Process spawn and game.conf | master |
| Shared maps and desires, once those exist | message |
| Utility to create map-trees and stores | map_creator |


This repository owns communication. Do not restate another owner's decision. Do not move or delete architecture notes unless this session was asked to sort documents. An unbuilt phase stays.

