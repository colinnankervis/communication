## Project instructions

- The public face of a game. `communication.c` is the program. `build/communication` is the binary. The master passes the listen fd, the control fd, the map fd, the database, and the port. This process does not choose them and does not spawn further daemons. Its working directory is `<game>/comm`.
- It links both ruleset archives and selects the export named by `ruleset_name` in the game config. The ruleset body stays in the ruleset repository. This process extracts the centered 9×9 and sends it on the session. It does not decide movement, harvest, or affordances.
- It does not talk to simulation by socket. They share the memory the master allocated. One thread per accepted socket, up to the session cap. The logging thread is the only holder of the database connection.
- `config/communication.cnf` is the MariaDB sample. The installed file is `/etc/gamed/communication.cnf`.
- `docs/architecture/communication-daemon.md` binds spawn and login. `docs/architecture/map6.md` binds the viewport that is sent. Belief-map files in that note are a later phase. `token_test.c` is the test. `make test` builds and runs it.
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

This repository owns communication. Do not restate another owner's decision. Do not move or delete architecture notes unless this session was asked to sort documents. An unbuilt phase stays.

