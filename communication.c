/* Communication daemon.
 *
 * The master binds the game port and passes it on --listen-fd.
 * Each accepted socket is one thread. Unfinished logins share 16
 * handshake slots. A playing client holds one of 64 seats and
 * releases its handshake slot when that seat is claimed. A
 * client sends one login frame. Type PROTO_LOGIN_KEY matches
 * active_player. Type PROTO_LOGIN_AGENT matches that game's agent
 * table. An agent skips expiry and does not write active_player.
 * One agent key may hold many connections, one per loaded caste.
 * MySQL is read on the logging thread. This
 * process hashes the 32 raw key bytes either way. The logging
 * thread matches the hash and writes the communication log. The
 * row stores the peer address when the peer can be named. A denial
 * stores the cause already printed on stderr. That
 * thread is the only one that holds the database connection. It
 * matches the login and writes the log. It does not read team
 * membership after that login. On
 * success a player login asks the simulation to place that account's
 * object, then this process sends one view HELLO, one snapshot, and
 * one actions message. A ruleset6 login also receives an
 * account frame. The frame byte is 1. A team name follows
 * when this login has one. An
 * agent does not ENTER. It still receives
 * HELLO and the snapshot. send_observation already
 * copies the map when the account has no body. entered stays 0, so
 * the socket close does not post LEAVE. An agent uses the same view
 * frames. Its HELLO account id is PROTO_AGENT_ACTOR_BASE plus the
 * agent table id, and its kind is PROTO_ACCOUNT_AGENT. Sockets of
 * one key share that account. After HELLO the worker sends one
 * PROTO_VIEW_CASTE frame. caste_id 0 is a memory load and is not a
 * spawn target. Any other id is checked against caste and
 * worker_slot, and against the other live sockets. A failure closes
 * the socket and does not delete the caste row. Birth and death are
 * PROTO_VIEW_ROSTER frames written from the published object before
 * each observation. Commands on that socket keep a unit actor id
 * only when it was admitted. Results, affordances, and cargo for a
 * unit go only to that socket. PROTO_ACTION_SPAWNUNIT is queued only
 * when a socket is registered for the caste, with reserved1 set to
 * that socket's agent account. PROTO_ACTION_CLAIM is posted on that
 * registration when caste.id is not 0. target_id is caste.id.
 * actor_id and reserved1 are that socket's agent account. A peer
 * that sends it is refused. Login does not wait for the tick. The counted name on
 * HELLO is the display name. A player ENTER leaves the spawn
 * length 0. roster_n stays 0. On failure it writes a denial and
 * closes, and one stderr line names the peer and the check that
 * failed. The key and the hash are not on that line. A denial
 * before a match leaves user_id and agent_id null. There is no
 * error body. It maps the control region and
 * waits until the simulation publishes ready. The scaffold memfd
 * (fd 16) is mapped read-only. The queue slab (fd 9) is mapped
 * read-write. map[0].nbytes is the scaffold length.
 * map[0].front_offset stays 0 and is not a cursor. This process
 * does not take map[0]'s rwlock. The snapshot is a 9×9 stitched
 * from the present leaves the window touches. The observer cargo
 * and results come from the actor's leaf. Hall and bag packs in
 * that window follow the observer cargo. The actions message is
 * legal_actions on the actor's leaf, with harvest, deposit,
 * withdraw, and pickup taken from the stitched window. The ruleset
 * is the ruleset_name in --config. A missing key is refused.
 * ruleset6 offers W, A, S, and D when the stitched neighbor cell
 * can take a body. A command with one of those ids is queued
 * on the leaf that publishes the actor. A cardinal absent from
 * that list is still queued when the wrapped step leaves that leaf
 * and the destination cell can take a body. Harvest, deposit,
 * withdraw, and pickup are queued when the stitched window offers
 * that id. A player command is stamped with the session
 * account. A registered caste keeps the command's unit actor id when
 * that id was admitted. A memory agent keeps the session account.
 * A capability names its actor. A registered caste accepts that
 * actor only when the slot table holds it. One command may be in
 * the ring per actor. A second is PROTO_VIEW_REJECT_BUSY.
 * A player capability keeps the session account.
 * This process waits until the simulation applies that slot, then
 * sends a new snapshot and the same actions. ruleset6 sends a
 * RESULT frame for each applied action of this account, and the
 * snapshot carries sim_tick plus a name table after the objects.
 * Any other id is
 * rejected and the queue is unchanged. The same observation is
 * sent when the map generation changes, so other players' moves
 * arrive without a command. A HEARTBEAT frame has an empty payload.
 * It refreshes activity. A player heartbeat also refreshes the
 * active_player expiry. An agent heartbeat does not. It is not
 * queued. A GM frame is accepted only from a game-master account.
 * This process dials the agent-control host and port named in the game
 * config and writes the same proto_gm_admin bytes on that TCP connection.
 * The reply is proto_gm_reply. The frame is not queued. A missing address
 * or a refused connection replies status 4 down. A CHAT frame is a spoken
 * line. This process writes the login display name and, for a whisper,
 * the connected player's account, then posts the payload on
 * comm→message. A returned copy is written to the destination socket.
 * It is not queued and it is not a ruleset action. A connection with
 * no frame for 10 minutes, or past a player expiry deadline, is
 * shut down. An agent deadline stays 0, so only silence closes
 * that socket. The disconnect path logs why that socket ended.
 * A player row is deleted. An agent row stays.
 * The log row carries the agent table id,
 * not the shifted account id. A second login of a player
 * logs disconnect_second_login and does not delete the row.
 * A second socket of an agent account is accepted. Those sockets
 * share one account id. SIGTERM clears every active_player row before
 * the process exits. It does not delete agent rows.
 * The next process clears the table again before it accepts.
 */

#include "login/login.h"
#include "region/region.h"
#include "rulesets/ruleset6.h"
#include "view/view.h"

#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <stdatomic.h>
#include <mysql.h>
#include <openssl/sha.h>
#include <poll.h>
#include <pthread.h>
#include <signal.h>
#include <stdint.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/mman.h>
#include <sys/prctl.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/time.h>
#include <time.h>
#include <unistd.h>

#include "bus.h"
#include "message/bus.h"
#include "stitch.h"

_Static_assert(sizeof(struct proto_frame) == 16, "proto_frame");
_Static_assert(sizeof(struct proto_login_key) == 32, "login key");
_Static_assert(sizeof(struct proto_view_hello) == 104, "view hello");
_Static_assert(sizeof(struct proto_view_snapshot) == 56, "view snapshot");
_Static_assert(sizeof(struct proto_view_delta) == 56, "view delta");
_Static_assert(sizeof(struct proto_view_actions) == 8, "view actions");
_Static_assert(sizeof(struct proto_view_command) == sizeof(struct proto_action),
	       "view command");
_Static_assert(sizeof(struct proto_view_rejection) == 72u, "view rejection");
_Static_assert(sizeof(struct proto_view_say) == 112u, "say record");

static const char *comm_cnf = "/etc/gamed/communication.cnf";
#define COMM_IDLE_SEC 600
#define COMM_WATCH_MS 100
#define COMM_HANDSHAKE_MAX 16
#define COMM_HANDSHAKE_PER_ADDR 4
#define COMM_LOGIN_DEADLINE_SEC 5
#define COMM_KNOWN_MAX 64

enum {
	TAKE_CLOSED = 0,
	TAKE_QUEUED = 1,
	TAKE_REFUSED = 2,
	TAKE_HEARTBEAT = 3,
	TAKE_CHAT = 4,
	TAKE_GM = 5,
	TAKE_MAP = 6,
	TAKE_ENVELOPE = 7
};

enum {
	JOB_AUTH = 1,
	JOB_DENIAL = 2,
	JOB_DISC = 3,
	JOB_TOUCH = 4,
	JOB_DISC_KEEP = 5,
	JOB_CASTE = 6,
	JOB_HOSTS = 7
};

/* Why a live socket ended. The idle thread writes IDLE or EXPIRY
 * before it shuts the socket down. The connection thread writes
 * ERROR for a failed frame or a failed write, and leaves CLIENT
 * when the peer closes. SECOND_LOGIN is not a slot: that login
 * never claims one.
 */
enum {
	COMM_DISC_CLIENT = 0,
	COMM_DISC_IDLE,
	COMM_DISC_EXPIRY,
	COMM_DISC_ERROR,
	COMM_DISC_SECOND_LOGIN,
	COMM_DISC_KICK
};

#define COMM_ROSTER_CAP 16u

struct comm_member {
	uint64_t actor_base;
	char actor_name[33];
	char caste[33];
	uint8_t singleton;
};

struct conn_slot {
	int on;
	int fd;
	int down;
	int reason;
	int agent;
	uint16_t kind;
	uint64_t user_id;
	uint32_t login_type;
	uint64_t login_id;
	uint32_t team_id;
	int64_t activity;
	uint64_t deadline;
	uint8_t roster_n;
	struct comm_member roster[COMM_ROSTER_CAP];
	/* Phase 3. roster[] stays unused. Admitted units are the
	 * object ids this socket has been told about.
	 */
	uint32_t caste_id;
	int registered;
	uint64_t owner_account;
	uint16_t admitted_n;
	struct {
		uint64_t object_id;
		uint64_t actor_id;
		int have_origin;
		int32_t origin_x;
		int32_t origin_y;
		uint64_t origin_gen;
		/* Leaf of the last successful copy that contained this
		 * body. A failed copy of that leaf is not a death.
		 */
		int have_leaf;
		uint32_t leaf;
		/* Last team window posted for this body. */
		int have_pub;
		uint64_t pub_sig;
	} admitted[PROTO_ACTOR_CAP];
	/* Player socket. One viewport, centered on that account. */
	int have_origin;
	int32_t origin_x;
	int32_t origin_y;
	uint64_t origin_gen;
	/* Last snapshot generation written on this socket. A leaf
	 * generation that would not move it forward is raised.
	 */
	uint64_t view_generation;
	/* Last team window posted for a player body. */
	int have_pub;
	uint64_t pub_sig;
	/* Profile display name, or the username when that name is empty. */
	char display_name[PROTO_USERNAME_MAX + 1u];
};

struct job_result {
	int accept;
	int agent;
	uint64_t account_id;
	uint16_t kind;
	uint16_t identity_kind;
	uint64_t expires_unix;
	uint8_t name_len;
	uint8_t store_len;
	uint8_t spawn_len;
	uint8_t roster_n;
	char display_name[PROTO_USERNAME_MAX + 1u];
	/* caste.display_name for JOB_CASTE. Empty for every other job.
	 * Not the HELLO name. The column is VARCHAR(64).
	 */
	char caste_name[65];
	/* core.users.username. Used when the profile has no display name. */
	char store_name[PROTO_USERNAME_MAX + 1u];
	char spawn[64];
	/* Both player_profile coordinates set. Absolute world cell. */
	uint8_t have_spawn;
	int32_t world_x;
	int32_t world_y;
	uint8_t login_type;
	uint64_t login_id;
	uint32_t team_id;
	/* team.name when it can be sent. team_len 0 sends no bytes. */
	char team_name[PROTO_TEAM_NAME_MAX + 1];
	uint8_t team_len;
	struct comm_member roster[COMM_ROSTER_CAP];
	/* Set when accept is 0. A string literal. Never a key or a hash. */
	const char *reason;
};

static const char *game_database;
static uint64_t catalog_id;
/* One directory component from root_store_location. The leaf grid
 * trailer is these bytes. Empty until startup accepts the key.
 */
static char root_store_location[PROTO_TEAM_NAME_MAX + 1u];
static uint8_t root_store_len;
static const struct sim_ruleset *ruleset;
static void *scaffold_base;
static size_t scaffold_bytes;
static struct proto_queue_slab *queue_slab;
static struct proto_control_region *control_region;

/* One in-flight command this session has posted to a leaf queue.
 * leaf_sequence is the leaf seqlock at enqueue. A later even value
 * means that leaf published. resubmits counts wrong-leaf retries.
 * CLAIM keeps one post until it is applied. A batch for every
 * actor has to fit beside that post. Cap 16 filled on the claim,
 * the next batch was queue-full, and that closed the socket.
 */
#define COMM_POST_CAP 32
#define COMM_RESUBMIT_MAX 4
struct comm_post {
	int live;
	uint32_t leaf;
	uint32_t seq;
	uint32_t leaf_sequence;
	uint64_t actor_id;
	int caste;
	int resubmits;
	struct proto_action action;
};
static struct comm_post comm_posts[PROTO_CONTROL_REGION_SESSION_CAP][COMM_POST_CAP];
static uint64_t hidden_seq[PROTO_CONTROL_REGION_SESSION_CAP][COMM_POST_CAP];
static unsigned hidden_n[PROTO_CONTROL_REGION_SESSION_CAP];
static pthread_mutex_t job_mu = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t job_cv = PTHREAD_COND_INITIALIZER;
static pthread_cond_t done_cv = PTHREAD_COND_INITIALIZER;
static int job_posted;
static int job_ready;
static int job_kind;
static int job_reason;
static char job_hash[65];
static char job_ip[46];
static char job_cause[32];
static uint64_t job_user;
static struct job_result job_result;
static pthread_mutex_t conn_mu = PTHREAD_MUTEX_INITIALIZER;
static struct conn_slot conns[PROTO_CONTROL_REGION_SESSION_CAP];

/* Unfinished hellos. A known host counts only toward handshake_out.
 * A stranger address also takes one shake_addr slot. An address
 * peer_addr cannot name shares unknown_shakes. Released when a seat
 * is claimed, or when the thread ends if it never claimed one.
 * known_hosts is written once, before accept, then only read.
 */
struct handshake_ticket {
	int known;
	int unnamed;
	struct in_addr addr;
};

struct client_arg {
	int fd;
	struct handshake_ticket ticket;
	struct timespec start;
};

static struct in_addr known_hosts[COMM_KNOWN_MAX];
static int known_n;
static struct in_addr shake_addr[COMM_HANDSHAKE_MAX];
static int shake_count[COMM_HANDSHAKE_MAX];
static int shake_used[COMM_HANDSHAKE_MAX];
static int handshake_out;
static int unknown_shakes;
static unsigned long long handshake_refused;

static struct proto_control_region *map_region(int fd)
{
	struct stat st;
	void *mem;

	if (fstat(fd, &st) != 0)
		return NULL;
	if (st.st_size < (off_t)sizeof(struct proto_control_region)) {
		errno = EINVAL;
		return NULL;
	}
	mem = mmap(NULL, sizeof(struct proto_control_region),
		   PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
	if (mem == MAP_FAILED)
		return NULL;
	return mem;
}

/* Returns after the simulation store-releases ready. The signal
 * thread exits the process if the master dies while this waits.
 */
static int wait_ready(struct proto_control_region *region)
{
	struct timespec pause;

	pause.tv_sec = 0;
	pause.tv_nsec = 1000000L;
	for (;;) {
		if (proto_control_region_observe(region) == PROTO_CONTROL_REGION_READY)
			break;
		nanosleep(&pause, NULL);
	}
	if (region->magic != PROTO_CONTROL_REGION_MAGIC ||
	    region->version != (uint16_t)PROTO_LAYOUT_VERSION ||
	    region->map_count > PROTO_CONTROL_REGION_MAP_CAP)
		return -1;
	return 0;
}

/* Catalog config_name, taken from the --config file stem. Empty
 * until that path is accepted. */
static char log_game[64];
static struct sockaddr_in agent_control;
static int agent_control_on;

static void set_log_game(const char *path)
{
	const char *base;
	const char *dot;
	size_t n;

	base = strrchr(path, '/');
	base = base ? base + 1 : path;
	dot = strrchr(base, '.');
	if (dot != NULL && strcmp(dot, ".conf") == 0)
		n = (size_t)(dot - base);
	else
		n = strlen(base);
	if (n == 0 || n >= sizeof log_game)
		return;
	memcpy(log_game, base, n);
	log_game[n] = '\0';
}

/* Local time, the program name, then the message. flockfile keeps
 * one line whole when several threads write.
 */
static void emit_line(FILE *fp, const char *fmt, va_list ap)
{
	char stamp[32];
	time_t now;
	struct tm tm;

	now = time(NULL);
	if (localtime_r(&now, &tm) == NULL ||
	    strftime(stamp, sizeof stamp, "%Y-%m-%d %H:%M:%S", &tm) == 0)
		snprintf(stamp, sizeof stamp, "0000-00-00 00:00:00");
	flockfile(fp);
	fprintf(fp, "%s communication", stamp);
	if (log_game[0] != '\0')
		fprintf(fp, " %s", log_game);
	fprintf(fp, ": ");
	vfprintf(fp, fmt, ap);
	funlockfile(fp);
}

__attribute__((format(printf, 1, 2)))
static void note(const char *fmt, ...)
{
	va_list ap;

	va_start(ap, fmt);
	emit_line(stderr, fmt, ap);
	va_end(ap);
}

static atomic_uint_fast64_t team_drops_noted;

/* One line when a team window was dropped. The number is the
 * running total, so a quiet log means nothing was discarded.
 */
static void note_team_drops(void)
{
	uint64_t now;
	uint64_t prev;

	now = bus_viewport_drops();
	prev = atomic_load_explicit(&team_drops_noted, memory_order_relaxed);
	if (now == prev)
		return;
	if (!atomic_compare_exchange_strong_explicit(&team_drops_noted, &prev, now,
						      memory_order_relaxed,
						      memory_order_relaxed))
		return;
	note("team windows dropped %llu\n", (unsigned long long)now);
}

static void usage(void)
{
	note(
		"usage: communication --supervisor-fd 3 --control-fd 4 "
		"--queue-fd 9 --scaffold-fd 16 --listen-fd 6 --port PORT "
		"--database NAME --catalog-id ID --config PATH [--cnf PATH] "
		"[--bus-read-fd N --bus-write-fd N]\n");
}

/* Four characters of a PROTO_FOURCC, in wire order. */
static void note_magic(const char *name, uint32_t magic)
{
	char text[5];

	text[0] = (char)(magic & 0xffu);
	text[1] = (char)((magic >> 8) & 0xffu);
	text[2] = (char)((magic >> 16) & 0xffu);
	text[3] = (char)((magic >> 24) & 0xffu);
	text[4] = '\0';
	note("%s %s\n", name, text);
}

/* Exports this binary links, then the layout magics and versions
 * those headers were compiled with. */
static void note_build(void)
{
	const struct sim_ruleset *linked[] = {
		sim_ruleset6_export(),
	};
	size_t i;

	for (i = 0; i < sizeof linked / sizeof linked[0]; i++) {
		const struct sim_ruleset *rs = linked[i];

		if (rs == NULL || rs->name == NULL)
			note("ruleset: missing\n");
		else
			note("ruleset: %s abi %u\n", rs->name, rs->version);
	}
	note("PROTO_LAYOUT_VERSION %u\n", PROTO_LAYOUT_VERSION);
	note_magic("PROTO_STORE6_MAGIC", PROTO_STORE6_MAGIC);
	note("PROTO_STORE6_VERSION %u\n", PROTO_STORE6_VERSION);
	note_magic("PROTO_MAP6_MAGIC", PROTO_MAP6_MAGIC);
	note("PROTO_MAP6_VERSION %u\n", PROTO_MAP6_VERSION);
	note_magic("PROTO_OBJ6_MAGIC", PROTO_OBJ6_MAGIC);
	note("PROTO_OBJ6_VERSION %u\n", PROTO_OBJ6_VERSION);
	note("PROTO_MAP_VERSION %u\n", PROTO_MAP_VERSION);
	note_magic("PROTO_VIEW_MAGIC", PROTO_VIEW_MAGIC);
	note_magic("PROTO_LOGIN_MAGIC", PROTO_LOGIN_MAGIC);
	note_magic("PROTO_QUEUE_MAGIC", PROTO_QUEUE_MAGIC);
	note_magic("PROTO_CONTROL_REGION_MAGIC", PROTO_CONTROL_REGION_MAGIC);
	note_magic("PROTO_SCAFFOLD_MEM_MAGIC", PROTO_SCAFFOLD_MEM_MAGIC);
	note_magic("PROTO_QUEUE_SLAB_MAGIC", PROTO_QUEUE_SLAB_MAGIC);
}

/* map[0].nbytes is the scaffold length. front_offset is not a
 * cursor and this process does not take the slot rwlock.
 */
static int map_scaffold(int fd, uint64_t nbytes)
{
	struct stat st;
	void *mem;
	const struct proto_scaffold_mem_hdr *hdr;

	if (nbytes < sizeof *hdr || nbytes > (uint64_t)SIZE_MAX) {
		errno = EINVAL;
		return -1;
	}
	if (fstat(fd, &st) != 0)
		return -1;
	if (st.st_size < (off_t)nbytes) {
		errno = EINVAL;
		return -1;
	}
	mem = mmap(NULL, (size_t)nbytes, PROT_READ, MAP_SHARED, fd, 0);
	if (mem == MAP_FAILED)
		return -1;
	if (scaffold_hdr(mem, (size_t)nbytes, &hdr) != 0) {
		munmap(mem, (size_t)nbytes);
		errno = EINVAL;
		return -1;
	}
	scaffold_base = mem;
	scaffold_bytes = (size_t)nbytes;
	return 0;
}

/* The slab size is the file size. Simulation publishes it before ready. */
static int map_slab(int fd)
{
	struct stat st;
	void *mem;
	struct proto_queue_slab *slab;

	if (fstat(fd, &st) != 0)
		return -1;
	if (st.st_size < (off_t)sizeof *slab || (uint64_t)st.st_size > (uint64_t)SIZE_MAX) {
		errno = EINVAL;
		return -1;
	}
	mem = mmap(NULL, (size_t)st.st_size, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
	if (mem == MAP_FAILED)
		return -1;
	slab = mem;
	if (slab->magic != PROTO_QUEUE_SLAB_MAGIC ||
	    slab->version != (uint16_t)PROTO_QUEUE_SLAB_VERSION ||
	    slab->leaf_count == 0 || slab->leaf_count > PROTO_SCAFFOLD_LEAVES ||
	    slab->worker_count == 0 || slab->worker_count > PROTO_SCAFFOLD_WORKERS) {
		munmap(mem, (size_t)st.st_size);
		errno = EINVAL;
		return -1;
	}
	queue_slab = slab;
	return 0;
}

static int need_fd(const char *arg)
{
	char *end = NULL;
	long n;

	errno = 0;
	n = strtol(arg, &end, 10);
	if (errno != 0 || end == arg || *end != '\0' || n < 0 || n > 1024)
		return -1;
	if (fcntl((int)n, F_GETFD) < 0)
		return -1;
	return (int)n;
}

static int ident_ok(const char *s)
{
	size_t i;
	size_t n;

	if (s == NULL)
		return 0;
	n = strlen(s);
	if (n < 1 || n > 32)
		return 0;
	if (!((s[0] >= 'A' && s[0] <= 'Z') || (s[0] >= 'a' && s[0] <= 'z')))
		return 0;
	for (i = 1; i < n; i++) {
		char c = s[i];

		if (!((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') ||
		      (c >= '0' && c <= '9') || c == '_'))
			return 0;
	}
	return 1;
}

static int parse_catalog(const char *text, uint64_t *out)
{
	char *end = NULL;
	unsigned long long n;

	errno = 0;
	n = strtoull(text, &end, 10);
	if (errno != 0 || end == text || *end != '\0' || n == 0)
		return -1;
	*out = (uint64_t)n;
	return 0;
}

static void hash_key(const uint8_t key[PROTO_TOKEN_BYTES], char out[65])
{
	unsigned char dig[SHA256_DIGEST_LENGTH];
	static const char hex[] = "0123456789abcdef";
	size_t i;

	SHA256(key, PROTO_TOKEN_BYTES, dig);
	for (i = 0; i < SHA256_DIGEST_LENGTH; i++) {
		out[i * 2] = hex[dig[i] >> 4];
		out[i * 2 + 1] = hex[dig[i] & 0x0f];
	}
	out[64] = '\0';
}

/* Length is part of the difference, so a short column still takes the
 * full walk. The caller does not learn which byte mismatched.
 */
static int hash_matches(const char *got, unsigned long got_len, const char *want)
{
	char buf[64];
	unsigned int diff = (unsigned int)got_len ^ 64u;
	size_t n;
	size_t i;

	memset(buf, 0, sizeof buf);
	n = got_len < 64 ? got_len : 64;
	if (got != NULL && n > 0)
		memcpy(buf, got, n);
	for (i = 0; i < 64; i++)
		diff |= (unsigned char)buf[i] ^ (unsigned char)want[i];
	return diff == 0;
}

/* 0 the buffer is full. 1 the peer closed. -1 a read error.
 */
static int read_full(int fd, void *buf, size_t n)
{
	uint8_t *p = buf;

	while (n > 0) {
		ssize_t got = recv(fd, p, n, 0);

		if (got == 0)
			return 1;
		if (got < 0) {
			if (errno == EINTR)
				continue;
			return -1;
		}
		p += (size_t)got;
		n -= (size_t)got;
	}
	return 0;
}

static int write_full(int fd, const void *buf, size_t n)
{
	const uint8_t *p = buf;

	while (n > 0) {
		ssize_t put = send(fd, p, n, MSG_NOSIGNAL);

		if (put < 0) {
			if (errno == EINTR)
				continue;
			return -1;
		}
		if (put == 0)
			return -1;
		p += (size_t)put;
		n -= (size_t)put;
	}
	return 0;
}

/* Set by the signal thread. The logging thread deletes every
 * active_player row, then stores active_cleared. Stop and restart
 * both SIGTERM this process. A killed process leaves the rows, and
 * the next process deletes them before accept.
 */
static atomic_int comm_stop;
static atomic_int active_ready;
static atomic_int active_cleared;

static void *signal_thread(void *unused)
{
	sigset_t set;
	int sig;

	(void)unused;
	sigemptyset(&set);
	sigaddset(&set, SIGHUP);
	sigaddset(&set, SIGTERM);
	sigaddset(&set, SIGINT);
	sigaddset(&set, SIGCHLD);
	for (;;) {
		if (sigwait(&set, &sig) != 0)
			continue;
		if (sig == SIGTERM || sig == SIGINT || sig == SIGHUP) {
			struct timespec pause;
			int i;

			pthread_mutex_lock(&job_mu);
			atomic_store(&comm_stop, 1);
			pthread_cond_signal(&job_cv);
			pthread_mutex_unlock(&job_mu);
			pause.tv_sec = 0;
			pause.tv_nsec = 100000000L;
			for (i = 0; i < 80 && !atomic_load(&active_cleared); i++)
				nanosleep(&pause, NULL);
			_exit(0);
		}
	}
	return NULL;
}

static MYSQL *open_db(void)
{
	MYSQL *db;
	unsigned int timeout = 5;

	db = mysql_init(NULL);
	if (db == NULL)
		return NULL;
	mysql_options(db, MYSQL_READ_DEFAULT_FILE, comm_cnf);
	mysql_options(db, MYSQL_READ_DEFAULT_GROUP, "client");
	mysql_options(db, MYSQL_OPT_CONNECT_TIMEOUT, &timeout);
	if (mysql_real_connect(db, NULL, NULL, NULL, game_database, 0, NULL, 0) == NULL) {
		note("database: %s\n", mysql_error(db));
		mysql_close(db);
		return NULL;
	}
	mysql_autocommit(db, 1);
	mysql_set_character_set(db, "utf8mb4");
	{
		my_socket sock = mysql_get_socket(db);

		if (sock != (my_socket)-1)
			fcntl((int)sock, F_SETFD, FD_CLOEXEC);
	}
	return db;
}

static int db_live(MYSQL **db)
{
	if (*db != NULL && mysql_ping(*db) == 0)
		return 0;
	if (*db != NULL)
		mysql_close(*db);
	*db = open_db();
	return *db == NULL ? -1 : 0;
}

/* ip and cause are optional. An empty string is stored as NULL.
 * cause is one of the communication_log_reason literals.
 */
static int log_event(MYSQL *db, const char *kind, int with_user, uint64_t user_id, int with_agent, uint64_t agent_id, const char *ip, const char *cause)
{
	MYSQL_STMT *st;
	char sql[256];
	int n;
	unsigned long kind_len;
	unsigned long ip_len;
	unsigned long cause_len;
	char user_null;
	char agent_null;
	char ip_null;
	char cause_null;
	MYSQL_BIND binds[5];

	if (ip != NULL && ip[0] == '\0')
		ip = NULL;
	if (cause != NULL && cause[0] == '\0')
		cause = NULL;
	n = snprintf(sql, sizeof sql,
		"INSERT INTO `%s`.communication_log "
		"(event_kind, user_id, agent_id, ip, reason) VALUES (?, ?, ?, ?, ?)",
		game_database);
	if (n < 0 || (size_t)n >= sizeof sql)
		return -1;
	st = mysql_stmt_init(db);
	if (st == NULL)
		return -1;
	if (mysql_stmt_prepare(st, sql, (unsigned long)strlen(sql)) != 0) {
		note("log: errno %d\n", mysql_stmt_errno(st));
		mysql_stmt_close(st);
		return -1;
	}
	kind_len = (unsigned long)strlen(kind);
	ip_len = ip == NULL ? 0 : (unsigned long)strlen(ip);
	cause_len = cause == NULL ? 0 : (unsigned long)strlen(cause);
	user_null = with_user ? 0 : 1;
	agent_null = with_agent ? 0 : 1;
	ip_null = ip == NULL;
	cause_null = cause == NULL;
	memset(binds, 0, sizeof binds);
	binds[0].buffer_type = MYSQL_TYPE_STRING;
	binds[0].buffer = (void *)kind;
	binds[0].buffer_length = kind_len;
	binds[0].length = &kind_len;
	binds[1].buffer_type = MYSQL_TYPE_LONGLONG;
	binds[1].buffer = &user_id;
	binds[1].is_unsigned = 1;
	binds[1].is_null = &user_null;
	binds[2].buffer_type = MYSQL_TYPE_LONGLONG;
	binds[2].buffer = &agent_id;
	binds[2].is_unsigned = 1;
	binds[2].is_null = &agent_null;
	binds[3].buffer_type = MYSQL_TYPE_STRING;
	binds[3].buffer = (void *)(ip == NULL ? "" : ip);
	binds[3].buffer_length = ip_len;
	binds[3].length = &ip_len;
	binds[3].is_null = &ip_null;
	binds[4].buffer_type = MYSQL_TYPE_STRING;
	binds[4].buffer = (void *)(cause == NULL ? "" : cause);
	binds[4].buffer_length = cause_len;
	binds[4].length = &cause_len;
	binds[4].is_null = &cause_null;
	if (mysql_stmt_bind_param(st, binds) != 0 || mysql_stmt_execute(st) != 0) {
		note("log: errno %d\n", mysql_stmt_errno(st));
		mysql_stmt_close(st);
		return -1;
	}
	mysql_stmt_close(st);
	return 0;
}

static int role_kind(MYSQL *db, uint64_t user_id, uint16_t *kind_out)
{
	MYSQL_STMT *st;
	MYSQL_BIND out;
	char role[17];
	unsigned long role_len = 0;
	char role_null = 0;
	uint64_t user = user_id;
	uint64_t game = catalog_id;
	MYSQL_BIND binds[2];
	static const char sql[] =
		"SELECT member_role FROM core.membership WHERE user_id = ? AND catalog_id = ?";

	st = mysql_stmt_init(db);
	if (st == NULL)
		return -1;
	if (mysql_stmt_prepare(st, sql, sizeof sql - 1) != 0) {
		note("membership: %s\n", mysql_stmt_error(st));
		mysql_stmt_close(st);
		return -1;
	}
	memset(binds, 0, sizeof binds);
	binds[0].buffer_type = MYSQL_TYPE_LONGLONG;
	binds[0].buffer = &user;
	binds[0].is_unsigned = 1;
	binds[1].buffer_type = MYSQL_TYPE_LONGLONG;
	binds[1].buffer = &game;
	binds[1].is_unsigned = 1;
	memset(&out, 0, sizeof out);
	memset(role, 0, sizeof role);
	out.buffer_type = MYSQL_TYPE_STRING;
	out.buffer = role;
	out.buffer_length = sizeof role - 1;
	out.length = &role_len;
	out.is_null = &role_null;
	if (mysql_stmt_bind_param(st, binds) != 0 || mysql_stmt_bind_result(st, &out) != 0 ||
	    mysql_stmt_execute(st) != 0 || mysql_stmt_store_result(st) != 0) {
		note("membership: %s\n", mysql_stmt_error(st));
		mysql_stmt_close(st);
		return -1;
	}
	if (mysql_stmt_fetch(st) != 0 || role_null || role_len == 0 || role_len >= sizeof role) {
		mysql_stmt_close(st);
		return 1;
	}
	role[role_len] = '\0';
	mysql_stmt_close(st);
	if (strcmp(role, "master") == 0)
		*kind_out = PROTO_ACCOUNT_GAME_MASTER;
	else if (strcmp(role, "member") == 0)
		*kind_out = PROTO_ACCOUNT_PLAYER;
	else
		return 1;
	return 0;
}

static int touch_active(MYSQL *db, uint64_t user_id);

/* Profile idents are a letter, then letters, digits, or underscore.
 * At most PROTO_USERNAME_MAX bytes. This is not a second password.
 */
static int name_ok(const char *text, unsigned long len)
{
	unsigned long i;

	if (text == NULL || len == 0 || len > PROTO_USERNAME_MAX)
		return 0;
	if (!((text[0] >= 'A' && text[0] <= 'Z') ||
	      (text[0] >= 'a' && text[0] <= 'z')))
		return 0;
	for (i = 1; i < len; i++) {
		char c = text[i];

		if ((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') ||
		    (c >= '0' && c <= '9') || c == '_')
			continue;
		return 0;
	}
	return 1;
}

static void take_name(struct job_result *result, const char *text,
		      unsigned long len, int is_null)
{
	memset(result->display_name, 0, sizeof result->display_name);
	result->name_len = 0;
	if (is_null || !name_ok(text, len))
		return;
	memcpy(result->display_name, text, len);
	result->name_len = (uint8_t)len;
}

/* core.users.username. Used when the profile has no display name.
 * A missing grant or a name that cannot be stored leaves it empty.
 * Login continues either way.
 */
static void fill_login_name(MYSQL *db, uint64_t user_id, struct job_result *result)
{
	static const char sql[] = "SELECT username FROM core.users WHERE id = ?";
	MYSQL_STMT *st;
	MYSQL_BIND in;
	MYSQL_BIND out;
	char name[33];
	unsigned long name_len = 0;
	char name_null = 0;
	int fetch;

	st = mysql_stmt_init(db);
	if (st == NULL)
		return;
	if (mysql_stmt_prepare(st, sql, (unsigned long)(sizeof sql - 1u)) != 0) {
		note("login name: errno %d\n", mysql_stmt_errno(st));
		mysql_stmt_close(st);
		return;
	}
	memset(&in, 0, sizeof in);
	in.buffer_type = MYSQL_TYPE_LONGLONG;
	in.buffer = &user_id;
	in.is_unsigned = 1;
	memset(&out, 0, sizeof out);
	memset(name, 0, sizeof name);
	out.buffer_type = MYSQL_TYPE_STRING;
	out.buffer = name;
	out.buffer_length = sizeof name;
	out.length = &name_len;
	out.is_null = &name_null;
	if (mysql_stmt_bind_param(st, &in) != 0 || mysql_stmt_bind_result(st, &out) != 0 ||
	    mysql_stmt_execute(st) != 0 || mysql_stmt_store_result(st) != 0) {
		note("login name: errno %d\n", mysql_stmt_errno(st));
		mysql_stmt_close(st);
		return;
	}
	fetch = mysql_stmt_fetch(st);
	mysql_stmt_close(st);
	if (fetch != 0 && fetch != MYSQL_DATA_TRUNCATED)
		return;
	memset(result->store_name, 0, sizeof result->store_name);
	result->store_len = 0;
	if (name_null || !name_ok(name, name_len))
		return;
	memcpy(result->store_name, name, name_len);
	result->store_len = (uint8_t)name_len;
}

/* 0 when the profile was applied, including a missing row.
 * -1 on a database error. A missing row leaves the name empty.
 * A bad name does not fail the login. spawn_len stays 0.
 * Both coordinates set have_spawn. A null or only one set does not.
 */
static int load_player_profile(MYSQL *db, uint64_t user_id, struct job_result *result)
{
	MYSQL_STMT *st;
	char sql[256];
	char name[33];
	unsigned long name_len = 0;
	char name_null = 0;
	int32_t spawn_x = 0;
	int32_t spawn_y = 0;
	char spawn_x_null = 1;
	char spawn_y_null = 1;
	MYSQL_BIND in;
	MYSQL_BIND out[3];
	int fetch;
	int n;

	result->identity_kind = (uint16_t)PROTO_IDENTITY_PLAYER;
	n = snprintf(sql, sizeof sql,
		"SELECT display_name, spawn_x, spawn_y FROM `%s`.player_profile "
		"WHERE user_id = ?",
		game_database);
	if (n < 0 || (size_t)n >= sizeof sql)
		return -1;
	st = mysql_stmt_init(db);
	if (st == NULL)
		return -1;
	if (mysql_stmt_prepare(st, sql, (unsigned long)strlen(sql)) != 0) {
		note("login: errno %d\n", mysql_stmt_errno(st));
		mysql_stmt_close(st);
		return -1;
	}
	memset(&in, 0, sizeof in);
	in.buffer_type = MYSQL_TYPE_LONGLONG;
	in.buffer = &user_id;
	in.is_unsigned = 1;
	memset(out, 0, sizeof out);
	memset(name, 0, sizeof name);
	out[0].buffer_type = MYSQL_TYPE_STRING;
	out[0].buffer = name;
	out[0].buffer_length = sizeof name;
	out[0].length = &name_len;
	out[0].is_null = &name_null;
	out[1].buffer_type = MYSQL_TYPE_LONG;
	out[1].buffer = &spawn_x;
	out[1].is_null = &spawn_x_null;
	out[2].buffer_type = MYSQL_TYPE_LONG;
	out[2].buffer = &spawn_y;
	out[2].is_null = &spawn_y_null;
	if (mysql_stmt_bind_param(st, &in) != 0 || mysql_stmt_bind_result(st, out) != 0 ||
	    mysql_stmt_execute(st) != 0 || mysql_stmt_store_result(st) != 0) {
		note("login: errno %d\n", mysql_stmt_errno(st));
		mysql_stmt_close(st);
		return -1;
	}
	fetch = mysql_stmt_fetch(st);
	if (fetch == 1) {
		note("login: errno %d\n", mysql_stmt_errno(st));
		mysql_stmt_close(st);
		return -1;
	}
	mysql_stmt_close(st);
	if (fetch == MYSQL_NO_DATA)
		return 0;
	if (fetch != 0 && fetch != MYSQL_DATA_TRUNCATED)
		return -1;
	take_name(result, name, name_len, name_null);
	if (!spawn_x_null && !spawn_y_null) {
		result->have_spawn = 1;
		result->world_x = spawn_x;
		result->world_y = spawn_y;
	}
	return 0;
}

/* 0 a profile row was applied. 1 no row. -1 database error.
 * The caller keeps agent.agent_name when this returns 1.
 */
static int load_agent_profile(MYSQL *db, uint64_t agent_id, struct job_result *result)
{
	MYSQL_STMT *st;
	char sql[256];
	char name[33];
	unsigned long name_len = 0;
	char name_null = 0;
	MYSQL_BIND in;
	MYSQL_BIND out[1];
	int fetch;
	int n;

	result->identity_kind = (uint16_t)PROTO_IDENTITY_AGENT;
	n = snprintf(sql, sizeof sql,
		"SELECT agent_name FROM `%s`.agent_profile WHERE agent_id = ?",
		game_database);
	if (n < 0 || (size_t)n >= sizeof sql)
		return -1;
	st = mysql_stmt_init(db);
	if (st == NULL)
		return -1;
	if (mysql_stmt_prepare(st, sql, (unsigned long)strlen(sql)) != 0) {
		note("login: errno %d\n", mysql_stmt_errno(st));
		mysql_stmt_close(st);
		return -1;
	}
	memset(&in, 0, sizeof in);
	in.buffer_type = MYSQL_TYPE_LONGLONG;
	in.buffer = &agent_id;
	in.is_unsigned = 1;
	memset(out, 0, sizeof out);
	memset(name, 0, sizeof name);
	out[0].buffer_type = MYSQL_TYPE_STRING;
	out[0].buffer = name;
	out[0].buffer_length = sizeof name;
	out[0].length = &name_len;
	out[0].is_null = &name_null;
	if (mysql_stmt_bind_param(st, &in) != 0 || mysql_stmt_bind_result(st, out) != 0 ||
	    mysql_stmt_execute(st) != 0 || mysql_stmt_store_result(st) != 0) {
		note("login: errno %d\n", mysql_stmt_errno(st));
		mysql_stmt_close(st);
		return -1;
	}
	fetch = mysql_stmt_fetch(st);
	if (fetch == 1) {
		note("login: errno %d\n", mysql_stmt_errno(st));
		mysql_stmt_close(st);
		return -1;
	}
	mysql_stmt_close(st);
	if (fetch == MYSQL_NO_DATA)
		return 1;
	if (fetch != 0 && fetch != MYSQL_DATA_TRUNCATED)
		return -1;
	take_name(result, name, name_len, name_null);
	return 0;
}

/* 0 and the team fields set. team_id 0 means this login is not on a
 * team. -1 the statement failed. -2 the login is on more than one
 * team. An id that does not fit the ring header is logged and stored
 * as 0. A name that cannot be sent keeps the id and leaves team_len 0.
 */
static int load_team(MYSQL *db, uint8_t login_type, uint64_t login_id,
		     struct job_result *result)
{
	MYSQL_STMT *st;
	char sql[512];
	MYSQL_BIND in[2];
	MYSQL_BIND out[2];
	char name[PROTO_TEAM_NAME_MAX + 1];
	char saved[PROTO_TEAM_NAME_MAX + 1];
	unsigned long name_len = 0;
	unsigned long saved_len = 0;
	char name_null = 0;
	uint64_t raw = 0;
	uint64_t first = 0;
	char raw_null = 0;
	int fetch;
	int rows = 0;
	int name_bad = 0;
	int n;

	result->team_id = 0;
	result->team_len = 0;
	result->team_name[0] = '\0';
	memset(saved, 0, sizeof saved);
	n = snprintf(sql, sizeof sql,
		"SELECT m.team_id, t.name FROM `%s`.team_member m "
		"JOIN `%s`.team t ON t.id = m.team_id "
		"WHERE m.login_type = ? AND m.login_id = ? LIMIT 2",
		game_database, game_database);
	if (n < 0 || (size_t)n >= sizeof sql)
		return -1;
	st = mysql_stmt_init(db);
	if (st == NULL)
		return -1;
	if (mysql_stmt_prepare(st, sql, (unsigned long)strlen(sql)) != 0) {
		note("team membership: errno %d\n", mysql_stmt_errno(st));
		mysql_stmt_close(st);
		return -1;
	}
	memset(in, 0, sizeof in);
	in[0].buffer_type = MYSQL_TYPE_TINY;
	in[0].buffer = &login_type;
	in[0].is_unsigned = 1;
	in[1].buffer_type = MYSQL_TYPE_LONGLONG;
	in[1].buffer = &login_id;
	in[1].is_unsigned = 1;
	memset(out, 0, sizeof out);
	memset(name, 0, sizeof name);
	out[0].buffer_type = MYSQL_TYPE_LONGLONG;
	out[0].buffer = &raw;
	out[0].is_unsigned = 1;
	out[0].is_null = &raw_null;
	out[1].buffer_type = MYSQL_TYPE_STRING;
	out[1].buffer = name;
	out[1].buffer_length = sizeof name;
	out[1].length = &name_len;
	out[1].is_null = &name_null;
	if (mysql_stmt_bind_param(st, in) != 0 || mysql_stmt_bind_result(st, out) != 0 ||
	    mysql_stmt_execute(st) != 0 || mysql_stmt_store_result(st) != 0) {
		note("team membership: errno %d\n", mysql_stmt_errno(st));
		mysql_stmt_close(st);
		return -1;
	}
	while (rows < 2) {
		raw = 0;
		raw_null = 0;
		name_len = 0;
		name_null = 0;
		memset(name, 0, sizeof name);
		fetch = mysql_stmt_fetch(st);
		if (fetch == MYSQL_NO_DATA)
			break;
		if (fetch == 1) {
			note("team membership: errno %d\n", mysql_stmt_errno(st));
			mysql_stmt_close(st);
			return -1;
		}
		if (fetch != 0 && fetch != MYSQL_DATA_TRUNCATED) {
			mysql_stmt_close(st);
			return -1;
		}
		if (raw_null) {
			mysql_stmt_close(st);
			return -1;
		}
		if (rows == 0) {
			first = raw;
			name_bad = fetch == MYSQL_DATA_TRUNCATED || name_null ||
				name_len == 0 || name_len > PROTO_TEAM_NAME_MAX ||
				!proto_team_name_ok((const uint8_t *)name, (uint8_t)name_len);
			if (!name_bad) {
				memcpy(saved, name, name_len);
				saved[name_len] = '\0';
				saved_len = name_len;
			}
		}
		rows++;
	}
	mysql_stmt_close(st);
	if (rows > 1)
		return -2;
	if (rows == 0)
		return 0;
	if (first == 0 || first > UINT32_MAX) {
		note("team id does not fit\n");
		return 0;
	}
	result->team_id = (uint32_t)first;
	if (name_bad) {
		note("team name was not sent\n");
		return 0;
	}
	memcpy(result->team_name, saved, saved_len);
	result->team_name[saved_len] = '\0';
	result->team_len = (uint8_t)saved_len;
	return 0;
}

static int match_key(MYSQL *db, const char *hash, struct job_result *result, const char *ip)
{
	MYSQL_STMT *st;
	MYSQL_BIND in;
	MYSQL_BIND out[4];
	char sql[256];
	char stored[256];
	unsigned long stored_len = 0;
	unsigned long hash_len;
	uint64_t user_id = 0;
	unsigned char non_expiring = 0;
	uint64_t expires = 0;
	char user_null = 0;
	char hash_null = 0;
	char non_null = 0;
	char exp_null = 0;
	int fetch;
	int n;
	uint16_t kind = 0;
	time_t now;

	memset(result, 0, sizeof *result);
	n = snprintf(sql, sizeof sql,
		"SELECT user_id, key_hash, non_expiring, UNIX_TIMESTAMP(expires_at) "
		"FROM `%s`.active_player WHERE key_hash = ?",
		game_database);
	if (n < 0 || (size_t)n >= sizeof sql)
		return -1;
	st = mysql_stmt_init(db);
	if (st == NULL)
		return -1;
	if (mysql_stmt_prepare(st, sql, (unsigned long)strlen(sql)) != 0) {
		note("login: %s\n", mysql_stmt_error(st));
		mysql_stmt_close(st);
		return -1;
	}
	hash_len = 64;
	memset(&in, 0, sizeof in);
	in.buffer_type = MYSQL_TYPE_STRING;
	in.buffer = (void *)hash;
	in.buffer_length = hash_len;
	in.length = &hash_len;
	memset(out, 0, sizeof out);
	memset(stored, 0, sizeof stored);
	out[0].buffer_type = MYSQL_TYPE_LONGLONG;
	out[0].buffer = &user_id;
	out[0].is_unsigned = 1;
	out[0].is_null = &user_null;
	out[1].buffer_type = MYSQL_TYPE_STRING;
	out[1].buffer = stored;
	out[1].buffer_length = sizeof stored;
	out[1].length = &stored_len;
	out[1].is_null = &hash_null;
	out[2].buffer_type = MYSQL_TYPE_TINY;
	out[2].buffer = &non_expiring;
	out[2].is_unsigned = 1;
	out[2].is_null = &non_null;
	out[3].buffer_type = MYSQL_TYPE_LONGLONG;
	out[3].buffer = &expires;
	out[3].is_unsigned = 1;
	out[3].is_null = &exp_null;
	if (mysql_stmt_bind_param(st, &in) != 0 || mysql_stmt_bind_result(st, out) != 0 ||
	    mysql_stmt_execute(st) != 0 || mysql_stmt_store_result(st) != 0) {
		note("login: %s\n", mysql_stmt_error(st));
		mysql_stmt_close(st);
		return -1;
	}
	fetch = mysql_stmt_fetch(st);
	if (fetch == 1) {
		note("login: %s\n", mysql_stmt_error(st));
		mysql_stmt_close(st);
		return -1;
	}
	mysql_stmt_close(st);
	if (fetch != 0 || user_null || hash_null || user_id == 0 ||
	    !hash_matches(hash_null ? NULL : stored, hash_null ? 0 : stored_len, hash)) {
		log_event(db, "denial", 0, 0, 0, 0, ip, "unknown key");
		result->reason = "unknown key";
		return 0;
	}
	if (non_null || non_expiring != 0) {
		log_event(db, "denial", 1, user_id, 0, 0, ip, "non-expiring");
		result->account_id = user_id;
		result->reason = "non-expiring";
		return 0;
	}
	now = time(NULL);
	if (exp_null || now < 0 || expires <= (uint64_t)now) {
		log_event(db, "denial", 1, user_id, 0, 0, ip, "expired");
		result->account_id = user_id;
		result->reason = "expired";
		return 0;
	}
	{
		int role = role_kind(db, user_id, &kind);

		if (role != 0) {
			log_event(db, "denial", 1, user_id, 0, 0, ip,
				role < 0 ? "database down" : "not a member");
			result->account_id = user_id;
			result->reason = role < 0 ? "database down" : "not a member";
			return 0;
		}
	}
	result->account_id = user_id;
	result->kind = kind;
	if (load_player_profile(db, user_id, result) != 0) {
		result->reason = "database down";
		return -1;
	}
	fill_login_name(db, user_id, result);
	result->login_type = 1;
	result->login_id = user_id;
	{
		int team = load_team(db, 1, user_id, result);

		if (team == -2) {
			log_event(db, "denial", 1, user_id, 0, 0, ip, "team membership");
			result->reason = "team membership";
			return 0;
		}
		if (team != 0) {
			result->reason = "database down";
			return -1;
		}
	}
	if (log_event(db, "connection", 1, user_id, 0, 0, ip, NULL) != 0) {
		result->reason = "database down";
		return -1;
	}
	/* The join row may carry a longer expiry. The live window is
	 * COMM_IDLE_SEC, refreshed again by a heartbeat. HELLO reports
	 * that window. A failed update leaves the stored expiry in HELLO.
	 */
	if (touch_active(db, user_id) == 0) {
		now = time(NULL);
		if (now > 0)
			expires = (uint64_t)now + COMM_IDLE_SEC;
	} else {
		note("expiry was not refreshed\n");
	}
	result->accept = 1;
	result->account_id = user_id;
	result->kind = kind;
	result->expires_unix = expires;
	note("catalog %llu user %llu connected\n",
		(unsigned long long)catalog_id, (unsigned long long)user_id);
	return 0;
}

/* Agent keys do not expire. The wire account id is shifted so it
 * cannot collide with a player user id. The log stores the table id.
 */
static int match_agent(MYSQL *db, const char *hash, struct job_result *result, const char *ip)
{
	MYSQL_STMT *st;
	MYSQL_BIND in;
	MYSQL_BIND out[3];
	char sql[256];
	char stored[256];
	char agent_name[33];
	unsigned long stored_len = 0;
	unsigned long name_len = 0;
	unsigned long hash_len;
	uint64_t agent_id = 0;
	char id_null = 0;
	char hash_null = 0;
	char name_null = 0;
	int fetch;
	int n;

	memset(result, 0, sizeof *result);
	n = snprintf(sql, sizeof sql,
		"SELECT id, key_hash, agent_name FROM `%s`.agent WHERE key_hash = ?",
		game_database);
	if (n < 0 || (size_t)n >= sizeof sql)
		return -1;
	st = mysql_stmt_init(db);
	if (st == NULL)
		return -1;
	if (mysql_stmt_prepare(st, sql, (unsigned long)strlen(sql)) != 0) {
		note("login: errno %d\n", mysql_stmt_errno(st));
		mysql_stmt_close(st);
		return -1;
	}
	hash_len = 64;
	memset(&in, 0, sizeof in);
	in.buffer_type = MYSQL_TYPE_STRING;
	in.buffer = (void *)hash;
	in.buffer_length = hash_len;
	in.length = &hash_len;
	memset(out, 0, sizeof out);
	memset(stored, 0, sizeof stored);
	memset(agent_name, 0, sizeof agent_name);
	out[0].buffer_type = MYSQL_TYPE_LONGLONG;
	out[0].buffer = &agent_id;
	out[0].is_unsigned = 1;
	out[0].is_null = &id_null;
	out[1].buffer_type = MYSQL_TYPE_STRING;
	out[1].buffer = stored;
	out[1].buffer_length = sizeof stored;
	out[1].length = &stored_len;
	out[1].is_null = &hash_null;
	out[2].buffer_type = MYSQL_TYPE_STRING;
	out[2].buffer = agent_name;
	out[2].buffer_length = sizeof agent_name;
	out[2].length = &name_len;
	out[2].is_null = &name_null;
	if (mysql_stmt_bind_param(st, &in) != 0 || mysql_stmt_bind_result(st, out) != 0 ||
	    mysql_stmt_execute(st) != 0 || mysql_stmt_store_result(st) != 0) {
		note("login: errno %d\n", mysql_stmt_errno(st));
		mysql_stmt_close(st);
		return -1;
	}
	fetch = mysql_stmt_fetch(st);
	if (fetch == 1) {
		note("login: errno %d\n", mysql_stmt_errno(st));
		mysql_stmt_close(st);
		explicit_bzero(stored, sizeof stored);
		return -1;
	}
	mysql_stmt_close(st);
	if (fetch != 0 || id_null || hash_null || agent_id == 0 ||
	    !hash_matches(hash_null ? NULL : stored, hash_null ? 0 : stored_len, hash)) {
		explicit_bzero(stored, sizeof stored);
		log_event(db, "denial", 0, 0, 0, 0, ip, "unknown key");
		result->reason = "unknown key";
		return 0;
	}
	explicit_bzero(stored, sizeof stored);
	if (agent_id >= PROTO_AGENT_ACTOR_BASE) {
		log_event(db, "denial", 0, 0, 1, agent_id, ip, "agent id");
		result->reason = "agent id";
		return 0;
	}
	result->agent = 1;
	result->account_id = PROTO_AGENT_ACTOR_BASE + agent_id;
	result->kind = (uint16_t)PROTO_ACCOUNT_AGENT;
	result->expires_unix = 0;
	{
		int profile = load_agent_profile(db, agent_id, result);

		if (profile < 0) {
			result->reason = "database down";
			return -1;
		}
		/* No profile row: the table name is the display name.
		 * The spawn stays empty.
		 */
		if (profile > 0)
			take_name(result, agent_name, name_len, name_null);
	}
	result->login_type = 2;
	result->login_id = agent_id;
	{
		int team = load_team(db, 2, agent_id, result);

		if (team == -2) {
			log_event(db, "denial", 0, 0, 1, agent_id, ip, "team membership");
			result->reason = "team membership";
			return 0;
		}
		if (team != 0) {
			result->reason = "database down";
			return -1;
		}
	}
	if (log_event(db, "connection", 0, 0, 1, agent_id, ip, NULL) != 0) {
		result->reason = "database down";
		return -1;
	}
	result->accept = 1;
	note("catalog %llu agent %llu connected\n",
		(unsigned long long)catalog_id, (unsigned long long)agent_id);
	return 0;
}

static int delete_active(MYSQL *db, uint64_t user_id)
{
	MYSQL_STMT *st;
	char sql[128];
	int n;
	MYSQL_BIND bind;

	n = snprintf(sql, sizeof sql,
		"DELETE FROM `%s`.active_player WHERE user_id = ?",
		game_database);
	if (n < 0 || (size_t)n >= sizeof sql)
		return -1;
	st = mysql_stmt_init(db);
	if (st == NULL)
		return -1;
	if (mysql_stmt_prepare(st, sql, (unsigned long)strlen(sql)) != 0) {
		note("delete active: %s\n", mysql_stmt_error(st));
		mysql_stmt_close(st);
		return -1;
	}
	memset(&bind, 0, sizeof bind);
	bind.buffer_type = MYSQL_TYPE_LONGLONG;
	bind.buffer = &user_id;
	bind.is_unsigned = 1;
	if (mysql_stmt_bind_param(st, &bind) != 0 || mysql_stmt_execute(st) != 0) {
		note("delete active: %s\n", mysql_stmt_error(st));
		mysql_stmt_close(st);
		return -1;
	}
	mysql_stmt_close(st);
	return 0;
}

/* Sliding window for a live connection. Login still checks the
 * stored expiry exactly as before. This statement does not log.
 */
static int touch_active(MYSQL *db, uint64_t user_id)
{
	MYSQL_STMT *st;
	char sql[192];
	int n;
	MYSQL_BIND bind;

	n = snprintf(sql, sizeof sql,
		"UPDATE `%s`.active_player SET expires_at = "
		"UTC_TIMESTAMP() + INTERVAL %d SECOND WHERE user_id = ?",
		game_database, COMM_IDLE_SEC);
	if (n < 0 || (size_t)n >= sizeof sql)
		return -1;
	st = mysql_stmt_init(db);
	if (st == NULL)
		return -1;
	if (mysql_stmt_prepare(st, sql, (unsigned long)strlen(sql)) != 0) {
		note("touch active: %s\n", mysql_stmt_error(st));
		mysql_stmt_close(st);
		return -1;
	}
	memset(&bind, 0, sizeof bind);
	bind.buffer_type = MYSQL_TYPE_LONGLONG;
	bind.buffer = &user_id;
	bind.is_unsigned = 1;
	if (mysql_stmt_bind_param(st, &bind) != 0 || mysql_stmt_execute(st) != 0) {
		note("touch active: %s\n", mysql_stmt_error(st));
		mysql_stmt_close(st);
		return -1;
	}
	mysql_stmt_close(st);
	return 0;
}

static const char *disconnect_kind(int reason)
{
	switch (reason) {
	case COMM_DISC_IDLE:
		return "disconnect_idle";
	case COMM_DISC_EXPIRY:
		return "disconnect_expiry";
	case COMM_DISC_ERROR:
		return "disconnect_error";
	case COMM_DISC_SECOND_LOGIN:
		return "disconnect_second_login";
	case COMM_DISC_KICK:
		return "disconnect_kick";
	default:
		return "disconnect_client";
	}
}

/* 0 the caste belongs to this agent and a worker slot holds it.
 * On that success, caste_name receives caste.display_name when the
 * value fits in the buffer. An empty name still accepts the row.
 * 1 no such row. -1 a database error. The caller closes the socket
 * and does not delete the caste row.
 */
static int match_caste(MYSQL *db, uint64_t agent_id, uint32_t caste_id,
		       char *caste_name, size_t caste_cap)
{
	MYSQL_STMT *st;
	char sql[512];
	MYSQL_BIND in[2];
	MYSQL_BIND out[2];
	uint64_t caste;
	uint64_t agent;
	uint64_t got = 0;
	char name[65];
	unsigned long name_len = 0;
	char got_null = 0;
	char name_null = 0;
	int fetch;
	int n;

	if (caste_name != NULL && caste_cap > 0)
		caste_name[0] = '\0';
	caste = caste_id;
	agent = agent_id;
	n = snprintf(sql, sizeof sql,
		"SELECT c.agent_id, c.display_name FROM `%s`.caste c "
		"WHERE c.id = ? AND c.agent_id = ? AND EXISTS ("
		"SELECT 1 FROM `%s`.worker_slot w "
		"WHERE w.caste_id = c.id AND w.script IS NOT NULL)",
		game_database, game_database);
	if (n < 0 || (size_t)n >= sizeof sql)
		return -1;
	st = mysql_stmt_init(db);
	if (st == NULL)
		return -1;
	if (mysql_stmt_prepare(st, sql, (unsigned long)strlen(sql)) != 0) {
		note("caste: errno %d\n", mysql_stmt_errno(st));
		mysql_stmt_close(st);
		return -1;
	}
	memset(in, 0, sizeof in);
	in[0].buffer_type = MYSQL_TYPE_LONGLONG;
	in[0].buffer = &caste;
	in[0].is_unsigned = 1;
	in[1].buffer_type = MYSQL_TYPE_LONGLONG;
	in[1].buffer = &agent;
	in[1].is_unsigned = 1;
	memset(out, 0, sizeof out);
	memset(name, 0, sizeof name);
	out[0].buffer_type = MYSQL_TYPE_LONGLONG;
	out[0].buffer = &got;
	out[0].is_unsigned = 1;
	out[0].is_null = &got_null;
	out[1].buffer_type = MYSQL_TYPE_STRING;
	out[1].buffer = name;
	out[1].buffer_length = sizeof name;
	out[1].length = &name_len;
	out[1].is_null = &name_null;
	if (mysql_stmt_bind_param(st, in) != 0 || mysql_stmt_bind_result(st, out) != 0 ||
	    mysql_stmt_execute(st) != 0 || mysql_stmt_store_result(st) != 0) {
		note("caste: errno %d\n", mysql_stmt_errno(st));
		mysql_stmt_close(st);
		return -1;
	}
	fetch = mysql_stmt_fetch(st);
	if (fetch == 1) {
		note("caste: errno %d\n", mysql_stmt_errno(st));
		mysql_stmt_close(st);
		return -1;
	}
	mysql_stmt_close(st);
	if (fetch == MYSQL_NO_DATA || got_null || got != agent_id)
		return 1;
	if (fetch != 0 && fetch != MYSQL_DATA_TRUNCATED)
		return -1;
	if (fetch == 0 && !name_null && name_len > 0 && name_len <= 64 &&
	    memchr(name, '\0', name_len) == NULL &&
	    caste_name != NULL && caste_cap > name_len) {
		memcpy(caste_name, name, name_len);
		caste_name[name_len] = '\0';
	}
	return 0;
}

/* One read, before accept. A failure leaves the set empty, so
 * every address is a stranger and logins still proceed.
 */
static void load_known_hosts(MYSQL **db)
{
	static const char sql[] = "SELECT address FROM core.hosts";
	MYSQL_STMT *st;
	MYSQL_BIND out;
	char address[256];
	unsigned long length;
	char is_null;
	int n = 0;
	int extra = 0;
	int fetch;

	known_n = 0;
	if (db_live(db) != 0) {
		note("host list was not read\n");
		return;
	}
	st = mysql_stmt_init(*db);
	if (st == NULL) {
		note("host list was not read\n");
		return;
	}
	if (mysql_stmt_prepare(st, sql, sizeof sql - 1) != 0) {
		mysql_stmt_close(st);
		note("host list was not read\n");
		return;
	}
	memset(&out, 0, sizeof out);
	memset(address, 0, sizeof address);
	out.buffer_type = MYSQL_TYPE_STRING;
	out.buffer = address;
	out.buffer_length = sizeof address;
	out.length = &length;
	out.is_null = &is_null;
	if (mysql_stmt_bind_result(st, &out) != 0 ||
	    mysql_stmt_execute(st) != 0 ||
	    mysql_stmt_store_result(st) != 0) {
		mysql_stmt_close(st);
		note("host list was not read\n");
		return;
	}
	for (;;) {
		struct in_addr addr;

		is_null = 0;
		length = 0;
		memset(address, 0, sizeof address);
		fetch = mysql_stmt_fetch(st);
		if (fetch == MYSQL_NO_DATA)
			break;
		if (fetch == 1 ||
		    (fetch != 0 && fetch != MYSQL_DATA_TRUNCATED)) {
			mysql_stmt_close(st);
			known_n = 0;
			note("host list was not read\n");
			return;
		}
		if (fetch == MYSQL_DATA_TRUNCATED || is_null ||
		    length == 0 || length >= sizeof address ||
		    memchr(address, '\0', length) != NULL)
			continue;
		address[length] = '\0';
		if (inet_pton(AF_INET, address, &addr) != 1)
			continue;
		if (n >= COMM_KNOWN_MAX) {
			extra = 1;
			continue;
		}
		known_hosts[n++] = addr;
	}
	mysql_stmt_close(st);
	known_n = n;
	if (extra)
		note("host list was truncated\n");
}

static int run_job(MYSQL **db, int kind, const char *hash, uint64_t user, int reason,
		   const char *ip, const char *cause, struct job_result *result)
{
	memset(result, 0, sizeof *result);
	if (kind == JOB_HOSTS) {
		load_known_hosts(db);
		return 0;
	}
	if (db_live(db) != 0) {
		if (kind == JOB_TOUCH)
			note("expiry was not refreshed\n");
		else if (kind == JOB_AUTH || kind == JOB_CASTE)
			result->reason = "database down";
		else if (kind == JOB_DISC || kind == JOB_DISC_KEEP)
			note("disconnection was not logged\n");
		return 0;
	}
	if (kind == JOB_DENIAL) {
		log_event(*db, "denial", 0, 0, 0, 0, ip, cause);
		return 0;
	}
	if (kind == JOB_DISC || kind == JOB_DISC_KEEP) {
		const char *event;
		int agent = user >= PROTO_AGENT_ACTOR_BASE;
		uint64_t agent_id = agent ? user - PROTO_AGENT_ACTOR_BASE : 0;

		/* A full server still uses the older kind. It is not a
		 * second login and it did not hold a slot.
		 */
		if (kind == JOB_DISC_KEEP && reason != COMM_DISC_SECOND_LOGIN)
			event = "disconnection";
		else
			event = disconnect_kind(reason);
		if (agent) {
			if (log_event(*db, event, 0, 0, 1, agent_id, ip, cause) != 0)
				note("disconnection was not logged\n");
		} else {
			if (log_event(*db, event, 1, user, 0, 0, ip, cause) != 0)
				note("disconnection was not logged\n");
			if (kind == JOB_DISC && delete_active(*db, user) != 0)
				note("active_player row was not deleted\n");
		}
		return 0;
	}
	if (kind == JOB_TOUCH) {
		if (touch_active(*db, user) != 0)
			note("expiry was not refreshed\n");
		return 0;
	}
	if (kind == JOB_CASTE) {
		int rc = match_caste(*db, user, (uint32_t)reason,
				     result->caste_name, sizeof result->caste_name);

		if (rc == 0)
			result->accept = 1;
		else if (rc < 0)
			result->reason = "database down";
		else
			result->reason = "caste";
		return 0;
	}
	if (reason == PROTO_LOGIN_AGENT) {
		if (match_agent(*db, hash, result, ip) != 0) {
			const char *why = result->reason != NULL ? result->reason : "database down";
			int with_agent = 0;
			uint64_t agent_id = 0;

			if (result->account_id >= PROTO_AGENT_ACTOR_BASE) {
				with_agent = 1;
				agent_id = result->account_id - PROTO_AGENT_ACTOR_BASE;
			}
			log_event(*db, "denial", 0, 0, with_agent, agent_id, ip, why);
			if (result->reason == NULL)
				result->reason = "database down";
		}
		return 0;
	}
	if (match_key(*db, hash, result, ip) != 0) {
		const char *why = result->reason != NULL ? result->reason : "database down";
		int with_user = result->account_id != 0;

		log_event(*db, "denial", with_user, result->account_id, 0, 0, ip, why);
		if (result->reason == NULL)
			result->reason = "database down";
		return 0;
	}
	return 0;
}

/* One statement for the whole table. game_database passed ident_ok.
 * A per-user delete still runs on a normal disconnect. This runs
 * when the process starts and when it is signalled to stop, so a
 * stop or restart does not leave join keys behind.
 */
static int clear_active(MYSQL **db)
{
	char sql[80];
	int n;
	my_ulonglong rows;

	if (db_live(db) != 0) {
		note("active_player was not cleared\n");
		return -1;
	}
	n = snprintf(sql, sizeof sql, "DELETE FROM `%s`.active_player", game_database);
	if (n < 0 || (size_t)n >= sizeof sql || mysql_query(*db, sql) != 0) {
		note("active_player was not cleared\n");
		return -1;
	}
	rows = mysql_affected_rows(*db);
	if (rows > 0)
		note("cleared %llu active_player rows\n",
			(unsigned long long)rows);
	return 0;
}

static uint32_t admin_threshold(uint32_t max_occ, uint32_t cap)
{
	uint32_t pct;

	if (cap == 0)
		return 0;
	pct = max_occ * 100u / cap;
	if (pct >= 100u)
		return 100u;
	if (pct >= 95u)
		return 95u;
	if (pct >= 90u)
		return 90u;
	if (pct >= 75u)
		return 75u;
	if (pct >= 50u)
		return 50u;
	if (pct >= 25u)
		return 25u;
	if (pct >= 10u)
		return 10u;
	if (pct >= 5u)
		return 5u;
	return 0;
}

static MYSQL_STMT *admin_stmt;
static MYSQL *admin_db;
static int admin_told;

static void admin_fail(void)
{
	if (!admin_told) {
		note("admin_log was not written\n");
		admin_told = 1;
	}
}

static int admin_insert(MYSQL *db, const char *process, const char *region,
			uint32_t current, uint32_t max_occ, uint32_t thr)
{
	char sql[256];
	MYSQL_BIND b[5];
	unsigned long plen;
	unsigned long rlen;
	uint32_t cur;
	uint32_t mx;
	unsigned char pct;
	int n;

	if (admin_db != db) {
		if (admin_stmt != NULL)
			mysql_stmt_close(admin_stmt);
		admin_stmt = NULL;
		admin_db = db;
	}
	if (admin_stmt == NULL) {
		n = snprintf(sql, sizeof sql,
			     "INSERT INTO `%s`.admin_log "
			     "(process_name, region_name, current_occ, max_occ, threshold_pct) "
			     "VALUES (?,?,?,?,?)",
			     game_database);
		if (n < 0 || (size_t)n >= sizeof sql)
			return -1;
		admin_stmt = mysql_stmt_init(db);
		if (admin_stmt == NULL)
			return -1;
		if (mysql_stmt_prepare(admin_stmt, sql, (unsigned long)strlen(sql)) != 0) {
			mysql_stmt_close(admin_stmt);
			admin_stmt = NULL;
			admin_db = NULL;
			return -1;
		}
	}
	plen = (unsigned long)strlen(process);
	rlen = (unsigned long)strlen(region);
	cur = current;
	mx = max_occ;
	pct = (unsigned char)thr;
	memset(b, 0, sizeof b);
	b[0].buffer_type = MYSQL_TYPE_STRING;
	b[0].buffer = (void *)process;
	b[0].buffer_length = plen;
	b[0].length = &plen;
	b[1].buffer_type = MYSQL_TYPE_STRING;
	b[1].buffer = (void *)region;
	b[1].buffer_length = rlen;
	b[1].length = &rlen;
	b[2].buffer_type = MYSQL_TYPE_LONG;
	b[2].buffer = &cur;
	b[2].is_unsigned = 1;
	b[3].buffer_type = MYSQL_TYPE_LONG;
	b[3].buffer = &mx;
	b[3].is_unsigned = 1;
	b[4].buffer_type = MYSQL_TYPE_TINY;
	b[4].buffer = &pct;
	b[4].is_unsigned = 1;
	if (mysql_stmt_bind_param(admin_stmt, b) != 0 ||
	    mysql_stmt_execute(admin_stmt) != 0) {
		mysql_stmt_close(admin_stmt);
		admin_stmt = NULL;
		admin_db = NULL;
		return -1;
	}
	return 0;
}

static void admin_sample_bus(MYSQL **db)
{
	uint32_t current = 0;
	uint32_t max_occ = 0;
	uint32_t last = 0;
	uint32_t cap = 0;
	uint32_t thr;

	bus_admin_read(&current, &max_occ, &last, &cap);
	thr = admin_threshold(max_occ, cap);
	if (thr == 0 || thr <= last)
		return;
	if (*db != NULL && mysql_ping(*db) != 0) {
		if (admin_stmt != NULL)
			mysql_stmt_close(admin_stmt);
		admin_stmt = NULL;
		admin_db = NULL;
	}
	if (db_live(db) != 0) {
		admin_fail();
		return;
	}
	if (admin_insert(*db, "communication", "comm-to-message", current, max_occ, thr) != 0) {
		admin_fail();
		return;
	}
	bus_admin_set_threshold(thr);
}

static void *logging_thread(void *unused)
{
	MYSQL *db = NULL;

	(void)unused;
	mysql_thread_init();
	clear_active(&db);
	atomic_store(&active_ready, 1);
	for (;;) {
		int kind;
		int reason;
		char hash[65];
		char ip[46];
		char cause[32];
		uint64_t user;
		struct job_result result;

		pthread_mutex_lock(&job_mu);
		for (;;) {
			while (!job_posted && !atomic_load(&comm_stop)) {
				struct timespec ts;

				if (clock_gettime(CLOCK_REALTIME, &ts) != 0) {
					pthread_cond_wait(&job_cv, &job_mu);
					break;
				}
				ts.tv_sec += 1;
				if (pthread_cond_timedwait(&job_cv, &job_mu, &ts) == ETIMEDOUT)
					break;
			}
			if (job_posted)
				break;
			{
				int stopping = atomic_load(&comm_stop);

				pthread_mutex_unlock(&job_mu);
				if (stopping) {
					clear_active(&db);
					if (admin_stmt != NULL)
						mysql_stmt_close(admin_stmt);
					admin_stmt = NULL;
					admin_db = NULL;
					if (db != NULL)
						mysql_close(db);
					mysql_thread_end();
					atomic_store(&active_cleared, 1);
					return NULL;
				}
				admin_sample_bus(&db);
				pthread_mutex_lock(&job_mu);
			}
		}
		kind = job_kind;
		reason = job_reason;
		memcpy(hash, job_hash, sizeof hash);
		memcpy(ip, job_ip, sizeof ip);
		memcpy(cause, job_cause, sizeof cause);
		user = job_user;
		job_posted = 0;
		pthread_mutex_unlock(&job_mu);

		run_job(&db, kind, hash, user, reason,
			ip[0] != '\0' ? ip : NULL,
			cause[0] != '\0' ? cause : NULL, &result);

		pthread_mutex_lock(&job_mu);
		job_result = result;
		job_ready = 1;
		pthread_cond_signal(&done_cv);
		pthread_mutex_unlock(&job_mu);
	}
}

static void copy_job_text(char *dst, size_t n, const char *src)
{
	size_t i;

	if (n == 0)
		return;
	if (src == NULL) {
		dst[0] = '\0';
		return;
	}
	for (i = 0; i + 1 < n && src[i] != '\0'; i++)
		dst[i] = src[i];
	dst[i] = '\0';
}

static int submit_job(int kind, const char *hash, uint64_t user, int reason,
		      const char *ip, const char *cause, struct job_result *result)
{
	pthread_mutex_lock(&job_mu);
	while (job_posted || job_ready)
		pthread_cond_wait(&done_cv, &job_mu);
	job_kind = kind;
	job_reason = reason;
	memset(job_hash, 0, sizeof job_hash);
	if (hash != NULL)
		memcpy(job_hash, hash, 65);
	copy_job_text(job_ip, sizeof job_ip, ip);
	copy_job_text(job_cause, sizeof job_cause, cause);
	job_user = user;
	job_ready = 0;
	job_posted = 1;
	pthread_cond_signal(&job_cv);
	while (!job_ready)
		pthread_cond_wait(&done_cv, &job_mu);
	if (result != NULL)
		*result = job_result;
	job_ready = 0;
	pthread_cond_signal(&done_cv);
	pthread_mutex_unlock(&job_mu);
	return 0;
}

static int send_hello(int fd, const struct job_result *result)
{
	struct proto_frame frame;
	struct proto_view_hello hello;
	uint8_t msg[sizeof frame + sizeof hello];

	memset(&frame, 0, sizeof frame);
	memset(&hello, 0, sizeof hello);
	frame.magic = PROTO_VIEW_MAGIC;
	frame.version = (uint16_t)PROTO_LAYOUT_VERSION;
	frame.type = PROTO_VIEW_HELLO;
	frame.nbytes = (uint32_t)sizeof hello;
	hello.token.account_id = result->account_id;
	hello.token.kind = result->kind;
	hello.token.expires_unix = result->expires_unix;
	hello.game_id = catalog_id;
	if (result->name_len > 0 && result->name_len <= PROTO_USERNAME_MAX) {
		hello.name_len = result->name_len;
		memcpy(hello.name, result->display_name, result->name_len);
	}
	memcpy(msg, &frame, sizeof frame);
	memcpy(msg + sizeof frame, &hello, sizeof hello);
	return write_full(fd, msg, sizeof msg);
}

static int send_view(int fd, uint16_t type, const void *payload, uint32_t nbytes)
{
	struct proto_frame frame;

	memset(&frame, 0, sizeof frame);
	frame.magic = PROTO_VIEW_MAGIC;
	frame.version = (uint16_t)PROTO_LAYOUT_VERSION;
	frame.type = type;
	frame.nbytes = nbytes;
	if (write_full(fd, &frame, sizeof frame) != 0)
		return -1;
	if (nbytes == 0)
		return 0;
	return write_full(fd, payload, nbytes);
}

/* Scaffold geometry and the store name, once a frame is written.
 * 0 the frame was written. 1 nothing was written. -1 the session
 * fails. A missing name fails the session. A missing scaffold, or a
 * leaf_count that does not fit, writes nothing and does not count.
 */
static int send_leaf_grid(int fd, uint64_t world_gen)
{
	struct proto_view_leaf_grid grid;
	uint8_t raw[sizeof grid + 1u + PROTO_TEAM_NAME_MAX];
	const struct proto_scaffold_mem_hdr *hdr;
	uint32_t nbytes;

	if (root_store_len == 0 ||
	    !proto_store_name_ok((const uint8_t *)root_store_location, root_store_len))
		return -1;
	memset(&grid, 0, sizeof grid);
	if (scaffold_base == NULL ||
	    scaffold_hdr(scaffold_base, scaffold_bytes, &hdr) != 0)
		return 1;
	if (hdr->leaf_count > 65535u)
		return 1;
	grid.leaves_wide = hdr->leaves_wide;
	grid.side = hdr->side;
	grid.leaf_count = (uint16_t)hdr->leaf_count;
	grid.world_gen = world_gen;
	memcpy(raw, &grid, sizeof grid);
	raw[sizeof grid] = root_store_len;
	memcpy(raw + sizeof grid + 1u, root_store_location, root_store_len);
	nbytes = (uint32_t)sizeof grid + 1u + root_store_len;
	return send_view(fd, (uint16_t)PROTO_VIEW_LEAF_GRID, raw, nbytes);
}

/* An object at a canonical world cell is emitted at the window slot,
 * which may be negative when the 9×9 hangs off the world.
 */
static int slot_in_view(int32_t x, int32_t y, int32_t ox, int32_t oy, int32_t world, int32_t *sx,
			int32_t *sy)
{
	int32_t xc[3];
	int32_t yc[3];
	int i;
	int j;

	if (world <= 0)
		world = 0;
	xc[0] = x;
	xc[1] = x - world;
	xc[2] = x + world;
	yc[0] = y;
	yc[1] = y - world;
	yc[2] = y + world;
	for (i = 0; i < 3; i++) {
		if (xc[i] < ox || xc[i] >= ox + (int32_t)PROTO_VIEW6_SIDE)
			continue;
		for (j = 0; j < 3; j++) {
			if (yc[j] < oy || yc[j] >= oy + (int32_t)PROTO_VIEW6_SIDE)
				continue;
			*sx = xc[i];
			*sy = yc[j];
			return 1;
		}
	}
	return 0;
}

/* sent_gen receives the generation of the copy that was written.
 * The caller stores that, not a later load, so a move during the
 * send is still delivered on the next pass.
 * MAP6 cells are 24 bytes and the header is 40. The trailer
 * symbols are proto_map6_*.
 */
static const struct proto_map6_tail *image_tail(const unsigned char *image,
					       const struct proto_map_chunk *chunk)
{
	const struct proto_map6_chunk *m6 = (const struct proto_map6_chunk *)chunk;
	size_t off = sizeof *m6 +
		     (size_t)m6->cell_count * sizeof(struct proto_map6_cell) +
		     (size_t)PROTO_MAP6_OBJECT_CAP * sizeof(struct proto_map_object);

	return (const struct proto_map6_tail *)(image + off);
}

/* The connection thread owns admitted[]. Another thread reads
 * caste_id and owner_account only while holding conn_mu.
 */
static int admitted_actor(int slot, uint64_t actor_id)
{
	uint16_t i;

	if (slot < 0 || (uint32_t)slot >= PROTO_CONTROL_REGION_SESSION_CAP || actor_id == 0)
		return 0;
	for (i = 0; i < PROTO_ACTOR_CAP; i++) {
		if (conns[slot].admitted[i].actor_id == actor_id)
			return 1;
	}
	return 0;
}

/* Caller holds conn_mu. A caste id of 0 is not exclusive. */
static int caste_held(uint32_t caste_id)
{
	uint32_t i;

	if (caste_id == 0)
		return 0;
	for (i = 0; i < PROTO_CONTROL_REGION_SESSION_CAP; i++) {
		if (conns[i].on && conns[i].registered && conns[i].caste_id == caste_id)
			return 1;
	}
	return 0;
}

/* 1 and *owner when a live registered socket holds this caste. */
static int caste_owner(uint32_t caste_id, uint64_t *owner)
{
	uint32_t i;
	int found = 0;

	if (caste_id == 0 || owner == NULL)
		return 0;
	pthread_mutex_lock(&conn_mu);
	for (i = 0; i < PROTO_CONTROL_REGION_SESSION_CAP; i++) {
		if (!conns[i].on || !conns[i].registered || conns[i].caste_id != caste_id)
			continue;
		*owner = conns[i].owner_account;
		found = 1;
		break;
	}
	pthread_mutex_unlock(&conn_mu);
	return found;
}

/* 0 stored. -1 this non-zero caste is already on another socket. */
static int store_registration(int slot, uint32_t caste_id, uint64_t account)
{
	int rc = -1;

	if (slot < 0 || (uint32_t)slot >= PROTO_CONTROL_REGION_SESSION_CAP)
		return -1;
	pthread_mutex_lock(&conn_mu);
	if (conns[slot].on && (caste_id == 0 || !caste_held(caste_id))) {
		conns[slot].caste_id = caste_id;
		conns[slot].registered = 1;
		conns[slot].owner_account = account;
		conns[slot].admitted_n = 0;
		memset(conns[slot].admitted, 0, sizeof conns[slot].admitted);
		conns[slot].have_origin = 0;
		conns[slot].origin_x = 0;
		conns[slot].origin_y = 0;
		conns[slot].origin_gen = 0;
		rc = 0;
	}
	pthread_mutex_unlock(&conn_mu);
	if (rc == 0)
		bus_clear_actors((uint32_t)slot);
	return rc;
}

static int finish_registration(int slot, uint32_t caste_id, uint64_t account);

/* After HELLO, before the first observation. Agents only.
 * caste_id 0 skips SQL. A failure does not delete the caste row.
 */
static int read_registration(int fd, int slot, uint64_t account,
			     char *caste_name, size_t caste_cap)
{
	struct proto_frame frame;
	struct proto_view_caste body;
	struct timeval tv;
	struct timeval zero;
	int rd;
	uint32_t caste_id;

	tv.tv_sec = 5;
	tv.tv_usec = 0;
	zero.tv_sec = 0;
	zero.tv_usec = 0;
	if (setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof tv) != 0)
		return -1;
	memset(&frame, 0, sizeof frame);
	memset(&body, 0, sizeof body);
	rd = read_full(fd, &frame, sizeof frame);
	if (rd != 0 ||
	    frame.magic != PROTO_VIEW_MAGIC ||
	    frame.version != (uint16_t)PROTO_LAYOUT_VERSION ||
	    frame.type != (uint16_t)PROTO_VIEW_CASTE ||
	    frame.reserved != 0 ||
	    frame.nbytes != (uint32_t)sizeof body ||
	    read_full(fd, &body, sizeof body) != 0 ||
	    body.reserved != 0) {
		setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &zero, sizeof zero);
		return -1;
	}
	if (setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &zero, sizeof zero) != 0)
		return -1;
	if (caste_name != NULL && caste_cap > 0)
		caste_name[0] = '\0';
	caste_id = body.caste_id;
	if (caste_id != 0) {
		struct job_result checked;
		uint64_t agent_id;
		size_t name_n;

		if (caste_id > (uint32_t)INT32_MAX || account < PROTO_AGENT_ACTOR_BASE)
			return -1;
		agent_id = account - PROTO_AGENT_ACTOR_BASE;
		memset(&checked, 0, sizeof checked);
		submit_job(JOB_CASTE, NULL, agent_id, (int)caste_id, NULL, NULL, &checked);
		if (!checked.accept)
			return -1;
		name_n = strnlen(checked.caste_name, sizeof checked.caste_name);
		if (caste_name != NULL && name_n > 0 &&
		    name_n < sizeof checked.caste_name && name_n < caste_cap) {
			memcpy(caste_name, checked.caste_name, name_n);
			caste_name[name_n] = '\0';
		}
	}
	return finish_registration(slot, caste_id, account);
}

static int send_roster(int fd, uint32_t op, uint64_t actor_id, uint64_t object_id)
{
	struct proto_view_roster body;

	memset(&body, 0, sizeof body);
	body.op = op;
	body.actor_id = actor_id;
	body.object_id = object_id;
	return send_view(fd, (uint16_t)PROTO_VIEW_ROSTER, &body, (uint32_t)sizeof body);
}

static void session_lock_note(uint32_t session_index, uint64_t actor);
static void session_lock_forget(uint32_t session_index, uint64_t actor);

/* Births for this caste that are not yet admitted, then deaths for
 * admitted objects missing from this image. A free slot is the
 * lowest empty index. Death clears that index and leaves the rest.
 * object_leaf[i] is the leaf world[i] was copied from. failed_mask
 * bits are present leaves whose copy did not return. Absence from
 * one of those leaves is not a death.
 */
static int emit_roster(int fd, int slot, const struct proto_map_object *objects,
		       const uint32_t *object_leaf, uint32_t count, uint32_t failed_mask)
{
	struct conn_slot *c;
	uint8_t live[PROTO_ACTOR_CAP];
	uint16_t n;
	uint16_t i;
	uint32_t o;

	if (slot < 0 || (uint32_t)slot >= PROTO_CONTROL_REGION_SESSION_CAP)
		return 0;
	c = &conns[slot];
	if (!c->on || !c->agent || !c->registered || c->caste_id == 0)
		return 0;
	if (count > PROTO_MAP6_OBJECT_CAP)
		return -1;
	memset(live, 0, sizeof live);
	for (o = 0; o < count; o++) {
		const struct proto_map_object *obj = &objects[o];
		int have = 0;
		int free_i = -1;

		if (obj->caste_id != c->caste_id || obj->object_id == 0 || obj->actor_id == 0)
			continue;
		for (i = 0; i < PROTO_ACTOR_CAP; i++) {
			if (c->admitted[i].actor_id == 0) {
				if (free_i < 0)
					free_i = (int)i;
				continue;
			}
			if (c->admitted[i].object_id != obj->object_id)
				continue;
			{
				uint64_t prev = c->admitted[i].actor_id;

				c->admitted[i].actor_id = obj->actor_id;
				if (prev != obj->actor_id) {
					bus_clear_actor((uint32_t)slot, prev);
					session_lock_forget((uint32_t)slot, prev);
					c->admitted[i].have_pub = 0;
					c->admitted[i].pub_sig = 0;
				}
				bus_note_actor((uint32_t)slot, obj->actor_id);
				session_lock_note((uint32_t)slot, obj->actor_id);
			}
			if (object_leaf != NULL) {
				c->admitted[i].have_leaf = 1;
				c->admitted[i].leaf = object_leaf[o];
			}
			live[i] = 1;
			have = 1;
			break;
		}
		if (have)
			continue;
		if (free_i < 0)
			continue;
		if (send_roster(fd, PROTO_ROSTER_BIRTH, obj->actor_id, obj->object_id) != 0)
			return -1;
		c->admitted[free_i].object_id = obj->object_id;
		c->admitted[free_i].actor_id = obj->actor_id;
		bus_note_actor((uint32_t)slot, obj->actor_id);
		session_lock_note((uint32_t)slot, obj->actor_id);
		c->admitted[free_i].have_origin = 0;
		c->admitted[free_i].origin_x = 0;
		c->admitted[free_i].origin_y = 0;
		c->admitted[free_i].origin_gen = 0;
		c->admitted[free_i].have_leaf = 0;
		c->admitted[free_i].leaf = 0;
		c->admitted[free_i].have_pub = 0;
		c->admitted[free_i].pub_sig = 0;
		if (object_leaf != NULL) {
			c->admitted[free_i].have_leaf = 1;
			c->admitted[free_i].leaf = object_leaf[o];
		}
		live[free_i] = 1;
	}
	n = 0;
	for (i = 0; i < PROTO_ACTOR_CAP; i++) {
		int suppress = 0;

		if (c->admitted[i].actor_id == 0)
			continue;
		if (live[i]) {
			n++;
			continue;
		}
		if (c->admitted[i].have_leaf) {
			uint32_t leaf = c->admitted[i].leaf;

			if (leaf < 32u && (failed_mask & (1u << leaf)) != 0)
				suppress = 1;
		} else if (failed_mask != 0) {
			suppress = 1;
		}
		if (suppress) {
			n++;
			continue;
		}
		if (send_roster(fd, PROTO_ROSTER_DEATH, c->admitted[i].actor_id,
				c->admitted[i].object_id) != 0)
			return -1;
		bus_clear_actor((uint32_t)slot, c->admitted[i].actor_id);
		session_lock_forget((uint32_t)slot, c->admitted[i].actor_id);
		c->admitted[i].actor_id = 0;
		c->admitted[i].object_id = 0;
		c->admitted[i].have_origin = 0;
		c->admitted[i].origin_x = 0;
		c->admitted[i].origin_y = 0;
		c->admitted[i].origin_gen = 0;
		c->admitted[i].have_leaf = 0;
		c->admitted[i].leaf = 0;
		c->admitted[i].have_pub = 0;
		c->admitted[i].pub_sig = 0;
	}
	c->admitted_n = n;
	return 0;
}

/* A wrong-leaf resubmit hides the seq that named the old leaf.
 * That status is not a view result.
 */
static int seq_hidden(int slot, uint64_t seq)
{
	unsigned i;

	if (slot < 0 || (uint32_t)slot >= PROTO_CONTROL_REGION_SESSION_CAP)
		return 0;
	for (i = 0; i < hidden_n[slot] && i < COMM_POST_CAP; i++) {
		if (hidden_seq[slot][i] == seq)
			return 1;
	}
	return 0;
}

/* Results already published when this socket claimed its seat, and
 * results handed to it since. One leaf at a time. A command's seq
 * comes from the leaf that queued it, so the same number can name
 * a different result on the leaf that applied it. The ring remembers
 * the result. Login stamps every row then in the image, and a row
 * that was not there is delivered once. Seq 0 is not a result.
 */
static uint64_t sent_id[PROTO_CONTROL_REGION_SESSION_CAP][PROTO_SCAFFOLD_LEAVES][PROTO_MAP6_RESULT_KEEP];
static uint8_t sent_n[PROTO_CONTROL_REGION_SESSION_CAP][PROTO_SCAFFOLD_LEAVES];
static uint8_t sent_i[PROTO_CONTROL_REGION_SESSION_CAP][PROTO_SCAFFOLD_LEAVES];

static void result_ring_clear(int slot)
{
	if (slot < 0 || (uint32_t)slot >= PROTO_CONTROL_REGION_SESSION_CAP)
		return;
	memset(sent_id[slot], 0, sizeof sent_id[slot]);
	memset(sent_n[slot], 0, sizeof sent_n[slot]);
	memset(sent_i[slot], 0, sizeof sent_i[slot]);
}

static uint64_t result_key(const struct proto_map6_result *row)
{
	uint64_t h = 14695981039346656037ull;
	uint32_t n;
	uint32_t i;
	const uint8_t *p;
	size_t k;

	if (row == NULL || row->seq == 0)
		return 0;
	p = (const uint8_t *)&row->seq;
	for (k = 0; k < sizeof row->seq; k++) {
		h ^= p[k];
		h *= 1099511628211ull;
	}
	p = (const uint8_t *)&row->actor_id;
	for (k = 0; k < sizeof row->actor_id; k++) {
		h ^= p[k];
		h *= 1099511628211ull;
	}
	p = (const uint8_t *)&row->target_id;
	for (k = 0; k < sizeof row->target_id; k++) {
		h ^= p[k];
		h *= 1099511628211ull;
	}
	p = (const uint8_t *)&row->action_id;
	for (k = 0; k < sizeof row->action_id; k++) {
		h ^= p[k];
		h *= 1099511628211ull;
	}
	p = (const uint8_t *)&row->result_code;
	for (k = 0; k < sizeof row->result_code; k++) {
		h ^= p[k];
		h *= 1099511628211ull;
	}
	n = row->token_len;
	if (n > PROTO_RESUME_TOKEN_MAX)
		n = PROTO_RESUME_TOKEN_MAX;
	for (i = 0; i < n; i++) {
		h ^= row->resume_token[i];
		h *= 1099511628211ull;
	}
	return h == 0 ? 1 : h;
}

static int result_was_sent(int slot, uint32_t leaf, const struct proto_map6_result *row)
{
	uint64_t key;
	uint8_t n;
	uint8_t i;

	key = result_key(row);
	if (slot < 0 || (uint32_t)slot >= PROTO_CONTROL_REGION_SESSION_CAP ||
	    leaf >= PROTO_SCAFFOLD_LEAVES || key == 0)
		return 0;
	n = sent_n[slot][leaf];
	for (i = 0; i < n && i < PROTO_MAP6_RESULT_KEEP; i++) {
		if (sent_id[slot][leaf][i] == key)
			return 1;
	}
	return 0;
}

static void result_mark_sent(int slot, uint32_t leaf, const struct proto_map6_result *row)
{
	uint64_t key;
	uint8_t n;
	uint8_t at;

	key = result_key(row);
	if (slot < 0 || (uint32_t)slot >= PROTO_CONTROL_REGION_SESSION_CAP ||
	    leaf >= PROTO_SCAFFOLD_LEAVES || key == 0)
		return;
	if (result_was_sent(slot, leaf, row))
		return;
	n = sent_n[slot][leaf];
	if (n < PROTO_MAP6_RESULT_KEEP) {
		sent_id[slot][leaf][n] = key;
		sent_n[slot][leaf] = (uint8_t)(n + 1u);
		return;
	}
	at = sent_i[slot][leaf];
	if (at >= PROTO_MAP6_RESULT_KEEP)
		at = 0;
	sent_id[slot][leaf][at] = key;
	sent_i[slot][leaf] = (uint8_t)((at + 1u) % PROTO_MAP6_RESULT_KEEP);
}

/* Stamp the rows already in each present leaf. A leaf that cannot
 * be copied keeps an empty ring, so the next publish is delivered.
 */
static void prime_result_floor(int slot)
{
	const struct proto_scaffold_mem_hdr *hdr;
	uint32_t leaf;

	result_ring_clear(slot);
	if (slot < 0 || (uint32_t)slot >= PROTO_CONTROL_REGION_SESSION_CAP)
		return;
	if (scaffold_base == NULL ||
	    scaffold_hdr(scaffold_base, scaffold_bytes, &hdr) != 0)
		return;
	for (leaf = 0; leaf < hdr->leaf_count && leaf < PROTO_SCAFFOLD_LEAVES; leaf++) {
		unsigned char *image = NULL;
		size_t n = 0;
		const struct proto_map6_chunk *m6;
		const struct proto_map6_tail *tail;
		const struct proto_map6_pub *pubs;
		const struct proto_map6_result *results;
		uint32_t r;

		if (scaffold_copy_leaf(scaffold_base, scaffold_bytes, leaf, 1, &image, &n) != 0)
			continue;
		m6 = (const struct proto_map6_chunk *)image;
		if (m6->magic != PROTO_MAP6_MAGIC || m6->cell_count == 0 ||
		    m6->cell_count > PROTO_MAP6_CELL_CAP ||
		    n < proto_map6_image_bytes(m6->cell_count)) {
			free(image);
			continue;
		}
		tail = image_tail(image, (const struct proto_map_chunk *)m6);
		if (tail->result_count > PROTO_MAP6_RESULT_CAP ||
		    tail->pub_count > PROTO_MAP6_OBJECT_CAP) {
			free(image);
			continue;
		}
		pubs = (const struct proto_map6_pub *)(tail + 1);
		results = (const struct proto_map6_result *)(pubs + PROTO_MAP6_OBJECT_CAP);
		for (r = 0; r < tail->result_count; r++)
			result_mark_sent(slot, leaf, &results[r]);
		free(image);
	}
}

/* This image still shows the unit, including the publish that
 * births it back onto the roster. Admission is updated after
 * results are sent.
 */
static int image_shows_unit(const unsigned char *image, const struct proto_map6_chunk *chunk,
			    uint32_t caste, uint64_t actor)
{
	const struct proto_map_object *objs;
	size_t off;
	uint32_t n;
	uint32_t i;

	if (image == NULL || chunk == NULL || caste == 0 || actor == 0)
		return 0;
	if (chunk->cell_count == 0 || chunk->cell_count > PROTO_MAP6_CELL_CAP ||
	    chunk->object_count > PROTO_MAP6_OBJECT_CAP)
		return 0;
	off = sizeof *chunk + (size_t)chunk->cell_count * sizeof(struct proto_map6_cell);
	objs = (const struct proto_map_object *)(image + off);
	n = chunk->object_count;
	for (i = 0; i < n; i++) {
		if (objs[i].actor_id == actor && objs[i].caste_id == caste)
			return 1;
	}
	return 0;
}

static int result_for_socket(int slot, const unsigned char *image,
			     const struct proto_map6_chunk *chunk, uint64_t actor,
			     uint64_t observer)
{
	if (actor >= PROTO_UNIT_ACTOR_BASE) {
		if (admitted_actor(slot, actor))
			return 1;
		if (slot < 0 || (uint32_t)slot >= PROTO_CONTROL_REGION_SESSION_CAP)
			return 0;
		if (!conns[slot].agent || !conns[slot].registered)
			return 0;
		return image_shows_unit(image, chunk, conns[slot].caste_id, actor);
	}
	return actor == observer;
}

/* RESULT frames for this observer. A unit result goes to the socket
 * that admitted that actor, or that this image is about to admit.
 * A player result stays on the account. A seq at or under the login
 * floor, or already sent, is not repeated.
 */
static int send_ruleset6_results(int fd, int slot, uint32_t leaf, const unsigned char *image,
				 const struct proto_map_chunk *chunk, uint64_t observer)
{
	const struct proto_map6_tail *tail;
	const struct proto_map6_pub *pubs;
	const struct proto_map6_result *results;
	uint32_t i;

	if (observer == 0)
		return 0;
	if (chunk->magic != PROTO_MAP6_MAGIC)
		return -1;
	tail = image_tail(image, chunk);
	if (tail->result_count > PROTO_MAP6_RESULT_CAP || tail->pub_count > PROTO_MAP6_OBJECT_CAP)
		return -1;
	pubs = (const struct proto_map6_pub *)(tail + 1);
	results = (const struct proto_map6_result *)(pubs + PROTO_MAP6_OBJECT_CAP);
	for (i = 0; i < tail->result_count; i++) {
		struct proto_view_result body;

		if (seq_hidden(slot, results[i].seq))
			continue;
		if (result_was_sent(slot, leaf, &results[i]))
			continue;
		if (!result_for_socket(slot, image, (const struct proto_map6_chunk *)chunk,
				       results[i].actor_id, observer))
			continue;
		memset(&body, 0, sizeof body);
		body.seq = results[i].seq;
		body.actor_id = results[i].actor_id;
		body.target_id = results[i].target_id;
		body.action_id = results[i].action_id;
		body.result_code = results[i].result_code;
		body.detail = results[i].detail;
		body.token_len = results[i].token_len;
		body.world_version = results[i].world_version;
		body.agent_version = results[i].agent_version;
		if (results[i].reserved1 == 1u) {
			struct proto_action echo;
			struct proto_view_rejection rej;
			uint16_t n = results[i].token_len;

			memset(&echo, 0, sizeof echo);
			echo.action_id = results[i].action_id;
			echo.token_len = results[i].token_len;
			if (n > PROTO_RESUME_TOKEN_MAX)
				n = (uint16_t)PROTO_RESUME_TOKEN_MAX;
			if (n != 0)
				memcpy(echo.resume_token, results[i].resume_token, n);
			proto_view_reject_echo(&rej, results[i].result_code, results[i].action_id,
					       &echo);
			if (send_view(fd, PROTO_VIEW_REJECT, &rej, (uint32_t)sizeof rej) != 0)
				return -1;
			result_mark_sent(slot, leaf, &results[i]);
			continue;
		}
		if (results[i].token_len > 0) {
			uint16_t n = results[i].token_len;

			if (n > PROTO_RESUME_TOKEN_MAX)
				n = (uint16_t)PROTO_RESUME_TOKEN_MAX;
			memcpy(body.resume_token, results[i].resume_token, n);
		}
		if (results[i].action_id == (uint16_t)PROTO_ACTION_SCAN &&
		    slot >= 0 && (uint32_t)slot < PROTO_CONTROL_REGION_SESSION_CAP &&
		    control_region != NULL) {
			struct proto_control_session *session = &control_region->session[slot];
			struct proto_scan_text scan;
			int send_text = 0;

			if (pthread_mutex_lock(&session->mu) == 0) {
				scan = session->scan;
				pthread_mutex_unlock(&session->mu);
				if (scan.seq == results[i].seq && scan.reserved == 0 &&
				    scan.nbytes >= 1u && scan.nbytes <= PROTO_SCAN_MAX)
					send_text = 1;
			}
			if (send_text &&
			    send_view(fd, (uint16_t)PROTO_VIEW_TEXT, &scan, (uint32_t)sizeof scan) != 0)
				return -1;
			if (send_text && pthread_mutex_lock(&session->mu) == 0) {
				if (session->scan.seq == scan.seq)
					session->scan.nbytes = 0;
				pthread_mutex_unlock(&session->mu);
			}
		}
		if (send_view(fd, PROTO_VIEW_RESULT, &body, (uint32_t)sizeof body) != 0)
			return -1;
		result_mark_sent(slot, leaf, &results[i]);
	}
	return 0;
}

struct bytebuf {
	uint8_t *p;
	uint32_t n;
	uint32_t cap;
};

static int buf_add(struct bytebuf *b, const void *src, size_t n)
{
	if (b == NULL || b->n > b->cap || n > (size_t)(b->cap - b->n))
		return -1;
	if (n != 0)
		memcpy(b->p + b->n, src, n);
	b->n += (uint32_t)n;
	return 0;
}

struct stitch_row {
	uint16_t action_id;
	uint16_t target_count;
	struct proto_afford_target targets[PROTO_MAP6_AFFORD_TARGETS];
};

struct stitch_offers {
	uint16_t count;
	struct stitch_row rows[PROTO_MAP6_AFFORD_ACTIONS];
};

static int verb_cross(uint16_t id)
{
	return id == (uint16_t)PROTO_ACTION_HARVEST || id == (uint16_t)PROTO_ACTION_DEPOSIT ||
	       id == (uint16_t)PROTO_ACTION_WITHDRAW || id == (uint16_t)PROTO_ACTION_PICKUP;
}

static uint32_t replace_verbs(uint16_t *ids, uint32_t count, const struct stitch_offers *offers)
{
	uint16_t kept[PROTO_VIEW_MAX_ACTIONS];
	uint32_t n = 0;
	uint32_t i;

	if (offers == NULL)
		return count;
	for (i = 0; i < count && n < PROTO_VIEW_MAX_ACTIONS; i++) {
		if (verb_cross(ids[i]))
			continue;
		kept[n++] = ids[i];
	}
	for (i = 0; i < offers->count && n < PROTO_VIEW_MAX_ACTIONS; i++) {
		if (!verb_cross(offers->rows[i].action_id))
			continue;
		kept[n++] = offers->rows[i].action_id;
	}
	if (n != 0)
		memcpy(ids, kept, (size_t)n * sizeof *ids);
	return n;
}

static const struct proto_map6_cargo_pack *
pack_by_key(const struct proto_map6_cargo_pack *const *packs, uint32_t n, uint64_t key)
{
	uint32_t i;

	for (i = 0; i < n; i++) {
		if (packs[i] != NULL && packs[i]->account_id == key)
			return packs[i];
	}
	return NULL;
}

static int near1(int32_t ax, int32_t ay, int32_t bx, int32_t by)
{
	int32_t dx = ax > bx ? ax - bx : bx - ax;
	int32_t dy = ay > by ? ay - by : by - ay;

	return dx <= 1 && dy <= 1;
}

static int cell_terrain(const struct proto_map6_cell *cells, int32_t x, int32_t y, uint32_t *out)
{
	uint32_t i;

	for (i = 0; i < PROTO_VIEW6_CELLS; i++) {
		if (cells[i].x == x && cells[i].y == y) {
			*out = cells[i].terrain_id;
			return 1;
		}
	}
	return 0;
}

static int cell_taken(const struct proto_map_object *shown, uint32_t n, int32_t x, int32_t y,
		      uint64_t self)
{
	uint32_t i;

	for (i = 0; i < n; i++) {
		if (shown[i].object_id == self)
			continue;
		if ((shown[i].flags & (uint32_t)PROTO_OBJECT_CARRIED) != 0)
			continue;
		if (shown[i].x == x && shown[i].y == y)
			return 1;
	}
	return 0;
}

static void push_row(struct stitch_offers *offers, uint16_t id, const struct proto_afford_target *tg,
		     uint16_t n)
{
	struct stitch_row *row;

	if (n == 0 || offers->count >= PROTO_MAP6_AFFORD_ACTIONS)
		return;
	if (n > PROTO_MAP6_AFFORD_TARGETS)
		n = PROTO_MAP6_AFFORD_TARGETS;
	row = &offers->rows[offers->count++];
	memset(row, 0, sizeof *row);
	row->action_id = id;
	row->target_count = n;
	memcpy(row->targets, tg, (size_t)n * sizeof *tg);
}

static void mark_target(struct proto_afford_target *tg)
{
	tg->entity_id = ~0ull;
	tg->x = INT32_MIN;
	tg->y = INT32_MIN;
}

static uint64_t actor_pack_key(const struct proto_map_object *self)
{
	if (self->actor_id >= PROTO_UNIT_ACTOR_BASE)
		return self->actor_id;
	if (self->object_id >= PROTO_PLAYER_OBJECT_BASE)
		return self->object_id - PROTO_PLAYER_OBJECT_BASE;
	return 0;
}

static uint64_t container_pack_key(const struct proto_map_object *obj)
{
	uint32_t kind = obj->designation_id;

	if (kind == RULESET6_KIND_HALL || kind == RULESET6_KIND_BAG ||
	    kind == RULESET6_KIND_DEAD_UNIT)
		return proto_cargo_container_key(obj->object_id);
	if (obj->object_id >= PROTO_PLAYER_OBJECT_BASE)
		return obj->object_id - PROTO_PLAYER_OBJECT_BASE;
	return obj->actor_id;
}

static int wire_container(uint32_t kind)
{
	return kind == RULESET6_KIND_HALL || kind == RULESET6_KIND_BAG ||
	       kind == RULESET6_KIND_PLAYER || kind == RULESET6_KIND_DEAD_PLAYER ||
	       kind == RULESET6_KIND_UNIT || kind == RULESET6_KIND_DEAD_UNIT;
}

/* Even kind at or above 30 with the published vitals mark.
 * agent_mark is set only when vitals and identity are both stored.
 */
static int offer_living(const struct proto_map_object *obj)
{
	uint32_t kind;

	if (obj == NULL || obj->agent_mark == 0)
		return 0;
	kind = obj->designation_id;
	return kind >= 30u && (kind & 1u) == 0u;
}

static int strike_body(const struct proto_map_object *self)
{
	if (self == NULL)
		return 0;
	return self->designation_id == RULESET6_KIND_PLAYER ||
	       self->designation_id == RULESET6_KIND_UNIT;
}

/* Window coordinates are already unwrapped, so Chebyshev against the
 * actor cell is the torus distance for anything the 9×9 shows.
 * The four verbs are not gated on pause. Steps are. Attack is
 * omitted while the map is paused. A player or a kind-40 unit
 * receives it. A deer does not.
 */
static void build_offers(const struct proto_map_object *self, int32_t cx, int32_t cy,
			 uint32_t map_flags, const struct proto_map6_cell *cells,
			 const struct proto_map_object *shown, const struct proto_map6_pub *pubs,
			 uint32_t nshown, const struct proto_map6_cargo_pack *const *packs,
			 uint32_t npacks, struct stitch_offers *out)
{
	static const int32_t step_dx[4] = {0, -1, 0, 1};
	static const int32_t step_dy[4] = {1, 0, -1, 0};
	static const uint16_t step_id[4] = {PROTO_ACTION_W, PROTO_ACTION_A, PROTO_ACTION_S,
					    PROTO_ACTION_D};
	struct proto_afford_target harvest_tg[PROTO_MAP6_AFFORD_TARGETS];
	struct proto_afford_target attack_tg[PROTO_MAP6_AFFORD_TARGETS];
	struct proto_afford_target deposit_tg[PROTO_MAP6_AFFORD_TARGETS];
	struct proto_afford_target withdraw_tg[PROTO_MAP6_AFFORD_TARGETS];
	struct proto_afford_target pickup_tg[PROTO_MAP6_AFFORD_TARGETS];
	struct proto_afford_target drop_tg[PROTO_MAP6_AFFORD_TARGETS];
	struct proto_afford_target one;
	const struct proto_map6_cargo_pack *mine;
	const struct proto_map6_cargo_pack *hall_pack = NULL;
	uint16_t harvest_n = 0;
	uint16_t attack_n = 0;
	uint16_t deposit_n = 0;
	uint16_t withdraw_n = 0;
	uint16_t pickup_n = 0;
	uint16_t drop_n = 0;
	uint32_t boxes = 0;
	uint32_t i;
	int32_t hx = 0;
	int32_t hy = 0;
	int paused;
	int gm;
	int room;
	int carrying;

	memset(out, 0, sizeof *out);
	if (self == NULL || cells == NULL)
		return;
	paused = (map_flags & (uint32_t)PROTO_MAP_PAUSED) != 0;
	gm = (self->flags & (uint32_t)PROTO_OBJECT_GM) != 0;
	mine = pack_by_key(packs, npacks, actor_pack_key(self));
	room = mine != NULL && mine->cap > mine->count;
	carrying = mine != NULL && mine->count > 0;
	if (!paused || gm) {
		for (i = 0; i < 4u; i++) {
			uint32_t terrain = 0;
			int32_t x = cx + step_dx[i];
			int32_t y = cy + step_dy[i];

			if (!cell_terrain(cells, x, y, &terrain))
				continue;
			if (terrain == 0 || terrain == PROTO_TERRAIN_WATER ||
			    terrain == PROTO_TERRAIN_MOUNTAIN)
				continue;
			if (cell_taken(shown, nshown, x, y, self->object_id))
				continue;
			memset(&one, 0, sizeof one);
			one.x = x;
			one.y = y;
			push_row(out, step_id[i], &one, 1);
		}
	}
	for (i = 0; i < nshown; i++) {
		const struct proto_map_object *obj = &shown[i];
		uint32_t kind = obj->designation_id;
		int32_t qty = INT32_MIN;

		if ((obj->flags & (uint32_t)PROTO_OBJECT_CARRIED) != 0)
			continue;
		if (!near1(cx, cy, obj->x, obj->y))
			continue;
		if (!paused && strike_body(self) && offer_living(obj) &&
		    obj->object_id != self->object_id &&
		    attack_n < PROTO_MAP6_AFFORD_TARGETS) {
			attack_tg[attack_n].entity_id = obj->object_id;
			attack_tg[attack_n].x = obj->x;
			attack_tg[attack_n].y = obj->y;
			attack_n++;
		}
		if (pubs != NULL && i < nshown)
			qty = pubs[i].quantity;
		if (room && kind == RULESET6_KIND_DEER && qty > 0 &&
		    harvest_n < PROTO_MAP6_AFFORD_TARGETS) {
			harvest_tg[harvest_n].entity_id = obj->object_id;
			harvest_tg[harvest_n].x = obj->x;
			harvest_tg[harvest_n].y = obj->y;
			harvest_n++;
		}
		if (room && kind != 0 && kind != RULESET6_KIND_HALL && obj->object_id != self->object_id &&
		    pickup_n < PROTO_MAP6_AFFORD_TARGETS) {
			pickup_tg[pickup_n].entity_id = obj->object_id;
			pickup_tg[pickup_n].x = obj->x;
			pickup_tg[pickup_n].y = obj->y;
			pickup_n++;
		}
		if (kind == RULESET6_KIND_HALL || kind == RULESET6_KIND_BAG) {
			boxes++;
			hx = obj->x;
			hy = obj->y;
			hall_pack = pack_by_key(packs, npacks, proto_cargo_container_key(obj->object_id));
		}
		if (room && wire_container(kind) && obj->object_id != self->object_id) {
			const struct proto_map6_cargo_pack *pack =
				pack_by_key(packs, npacks, container_pack_key(obj));
			uint32_t k;
			uint32_t n;

			if (pack == NULL || pack->count == 0)
				continue;
			n = pack->count;
			if (n > PROTO_MAP6_CARGO_CAP)
				n = PROTO_MAP6_CARGO_CAP;
			for (k = 0; k < n && withdraw_n < PROTO_MAP6_AFFORD_TARGETS; k++) {
				withdraw_tg[withdraw_n].entity_id = pack->items[k].object_id;
				withdraw_tg[withdraw_n].x = obj->x;
				withdraw_tg[withdraw_n].y = obj->y;
				withdraw_n++;
			}
		}
	}
	if (carrying) {
		uint32_t n = mine->count;
		uint32_t k;

		if (n > PROTO_MAP6_CARGO_CAP)
			n = PROTO_MAP6_CARGO_CAP;
		for (k = 0; k < n && drop_n < PROTO_MAP6_AFFORD_TARGETS; k++) {
			drop_tg[drop_n].entity_id = mine->items[k].object_id;
			drop_tg[drop_n].x = 0;
			drop_tg[drop_n].y = 0;
			drop_n++;
		}
		if (boxes == 1 && hall_pack != NULL && hall_pack->count < hall_pack->cap) {
			for (k = 0; k < n && deposit_n < PROTO_MAP6_AFFORD_TARGETS; k++) {
				deposit_tg[deposit_n].entity_id = mine->items[k].object_id;
				deposit_tg[deposit_n].x = hx;
				deposit_tg[deposit_n].y = hy;
				deposit_n++;
			}
		}
	}
	push_row(out, (uint16_t)PROTO_ACTION_HARVEST, harvest_tg, harvest_n);
	push_row(out, (uint16_t)PROTO_ACTION_ATTACK, attack_tg, attack_n);
	push_row(out, (uint16_t)PROTO_ACTION_DEPOSIT, deposit_tg, deposit_n);
	push_row(out, (uint16_t)PROTO_ACTION_WITHDRAW, withdraw_tg, withdraw_n);
	if (gm) {
		static const uint16_t gm_ids[] = {
			PROTO_ACTION_KICK, PROTO_ACTION_DESTROY, PROTO_ACTION_DEATH,
			PROTO_ACTION_SCAN, PROTO_ACTION_CREATE, PROTO_ACTION_SPAWN
		};

		mark_target(&one);
		for (i = 0; i < (uint32_t)(sizeof gm_ids / sizeof gm_ids[0]); i++)
			push_row(out, gm_ids[i], &one, 1);
		if (out->count < PROTO_MAP6_AFFORD_ACTIONS) {
			struct proto_afford_target terrain_tg[PROTO_MAP6_AFFORD_TARGETS];
			uint16_t tn = 0;
			uint32_t terrain;

			memset(terrain_tg, 0, sizeof terrain_tg);
			for (terrain = PROTO_TERRAIN_WATER; terrain <= PROTO_TERRAIN_MOUNTAIN;
			     terrain++) {
				terrain_tg[tn].entity_id = terrain;
				tn++;
			}
			push_row(out, (uint16_t)PROTO_ACTION_MODIFY_TERRAIN, terrain_tg, tn);
		}
	}
	push_row(out, (uint16_t)PROTO_ACTION_PICKUP, pickup_tg, pickup_n);
	push_row(out, (uint16_t)PROTO_ACTION_DROP, drop_tg, drop_n);
	if (gm && (map_flags & (uint32_t)PROTO_MAP_TRACE) != 0) {
		mark_target(&one);
		push_row(out, (uint16_t)PROTO_ACTION_TRACE_MODE, &one, 1);
		push_row(out, (uint16_t)PROTO_ACTION_TRACE_TARGET, &one, 1);
	}
	if ((self->designation_id == RULESET6_KIND_PLAYER ||
	     self->designation_id == RULESET6_KIND_DEAD_PLAYER) &&
	    (((map_flags & (uint32_t)PROTO_MAP_PAUSE_ANY) != 0) ||
	     (gm && (map_flags & (uint32_t)PROTO_MAP_PAUSE_GM) != 0))) {
		mark_target(&one);
		push_row(out, paused ? (uint16_t)PROTO_ACTION_UNPAUSE : (uint16_t)PROTO_ACTION_PAUSE,
			 &one, 1);
	}
}

static int send_actions(struct bytebuf *out, const struct proto_map_chunk *image,
			uint64_t observer, const struct stitch_offers *offers);

/* One actor. Targets are already window coordinates. An empty
 * offer list is the 8-byte header and no actors.
 */
static int send_affords(struct bytebuf *out, uint64_t observer, const struct stitch_offers *offers)
{
	struct proto_view_affords hdr;
	struct proto_view_afford_actor actor;
	uint16_t i;

	memset(&hdr, 0, sizeof hdr);
	if (offers == NULL || offers->count == 0)
		return buf_add(out, &hdr, sizeof hdr);
	hdr.actor_count = 1;
	if (buf_add(out, &hdr, sizeof hdr) != 0)
		return -1;
	memset(&actor, 0, sizeof actor);
	actor.actor_id = observer;
	actor.action_count = offers->count;
	if (buf_add(out, &actor, sizeof actor) != 0)
		return -1;
	for (i = 0; i < offers->count; i++) {
		struct proto_view_afford_action ahdr;
		const struct stitch_row *row = &offers->rows[i];

		memset(&ahdr, 0, sizeof ahdr);
		ahdr.action_id = row->action_id;
		ahdr.target_count = row->target_count;
		if (buf_add(out, &ahdr, sizeof ahdr) != 0)
			return -1;
		if (row->target_count != 0 &&
		    buf_add(out, row->targets,
			    (size_t)row->target_count * sizeof row->targets[0]) != 0)
			return -1;
	}
	return 0;
}

static int write_pack_items(struct bytebuf *out, const struct proto_map6_cargo_pack *pack)
{
	uint32_t i;

	for (i = 0; i < pack->count; i++) {
		const struct proto_map6_cargo_item *src = &pack->items[i];
		struct proto_view_cargo_item item;
		unsigned char pad[4];
		uint16_t len;
		size_t pad_n;

		if (src->name_len > PROTO_MAP6_NAME_MAX)
			return -1;
		memset(&item, 0, sizeof item);
		memset(pad, 0, sizeof pad);
		len = src->name_len;
		item.object_id = src->object_id;
		item.designation_id = src->designation_id;
		item.quantity = src->quantity;
		item.name_len = len;
		if (buf_add(out, &item, sizeof item) != 0)
			return -1;
		if (len != 0 && buf_add(out, src->name, len) != 0)
			return -1;
		pad_n = (4u - ((size_t)len % 4u)) % 4u;
		if (pad_n != 0 && buf_add(out, pad, pad_n) != 0)
			return -1;
	}
	return 0;
}

static int write_view_cargo(struct bytebuf *out, uint64_t account,
			    const struct proto_map6_cargo_pack *pack)
{
	struct proto_view_cargo hdr;

	memset(&hdr, 0, sizeof hdr);
	hdr.account_id = account;
	hdr.cap = PROTO_MAP6_CARGO_CAP;
	if (pack != NULL) {
		hdr.count = pack->count;
		if (pack->cap != 0)
			hdr.cap = pack->cap;
	}
	if (buf_add(out, &hdr, sizeof hdr) != 0)
		return -1;
	if (pack == NULL || pack->count == 0)
		return 0;
	return write_pack_items(out, pack);
}

/* This observer's pack. Count 0 is the 16-byte header and no items.
 * Another account's pack is not written.
 */
static int send_cargo(struct bytebuf *out, const unsigned char *image,
		      const struct proto_map_chunk *chunk, uint64_t cargo_id)
{
	const struct proto_map6_tail *tail;
	const struct proto_map6_pub *pubs;
	const struct proto_map6_result *results;
	const struct proto_map6_cargos *cargos;
	const struct proto_map6_cargo_pack *pack = NULL;
	uint32_t i;

	if (chunk->magic != PROTO_MAP6_MAGIC)
		return -1;
	tail = image_tail(image, chunk);
	if (tail->pub_count > PROTO_MAP6_OBJECT_CAP || tail->result_count > PROTO_MAP6_RESULT_CAP)
		return -1;
	pubs = (const struct proto_map6_pub *)(tail + 1);
	results = (const struct proto_map6_result *)(pubs + PROTO_MAP6_OBJECT_CAP);
	cargos = (const struct proto_map6_cargos *)(results + PROTO_MAP6_RESULT_CAP);
	if (cargos->pack_count > PROTO_MAP6_CARGO_PACKS)
		return -1;
	for (i = 0; i < cargos->pack_count; i++) {
		const struct proto_map6_cargo_pack *one = &cargos->packs[i];

		if (one->count > PROTO_MAP6_CARGO_CAP)
			return -1;
		if (pack == NULL && one->account_id == cargo_id)
			pack = one;
	}
	return write_view_cargo(out, cargo_id, pack);
}

/* Halls and bags in the window whose pack was published. A missing
 * pack is omitted. account_id is the plain object id. count 0 is
 * the header and no packs.
 */
static int send_containers(struct bytebuf *out, const struct proto_map_object *shown,
			   uint32_t nshown, const struct proto_map6_cargo_pack *const *packs,
			   uint32_t npacks)
{
	struct proto_view_containers hdr;
	uint32_t i;
	uint32_t n = 0;

	for (i = 0; i < nshown; i++) {
		uint32_t kind = shown[i].designation_id;

		if (kind != RULESET6_KIND_HALL && kind != RULESET6_KIND_BAG)
			continue;
		if (pack_by_key(packs, npacks, proto_cargo_container_key(shown[i].object_id)) != NULL)
			n++;
	}
	memset(&hdr, 0, sizeof hdr);
	hdr.count = n;
	if (buf_add(out, &hdr, sizeof hdr) != 0)
		return -1;
	for (i = 0; i < nshown; i++) {
		const struct proto_map6_cargo_pack *pack;
		uint32_t kind = shown[i].designation_id;

		if (kind != RULESET6_KIND_HALL && kind != RULESET6_KIND_BAG)
			continue;
		pack = pack_by_key(packs, npacks, proto_cargo_container_key(shown[i].object_id));
		if (pack == NULL)
			continue;
		if (write_view_cargo(out, shown[i].object_id, pack) != 0)
			return -1;
	}
	return 0;
}

static uint32_t fill_msg_packs(struct proto_msg_pack *out, uint32_t cap,
			       const struct proto_map_object *shown, uint32_t nshown,
			       const struct proto_map6_cargo_pack *const *packs, uint32_t npacks)
{
	uint32_t n = 0;
	uint32_t i;

	for (i = 0; i < nshown && n < cap; i++) {
		const struct proto_map6_cargo_pack *pack;
		uint32_t kind = shown[i].designation_id;
		uint32_t k;
		uint32_t count;

		if (kind != RULESET6_KIND_HALL && kind != RULESET6_KIND_BAG)
			continue;
		pack = pack_by_key(packs, npacks, proto_cargo_container_key(shown[i].object_id));
		if (pack == NULL)
			continue;
		memset(&out[n], 0, sizeof out[n]);
		out[n].object_id = shown[i].object_id;
		count = pack->count;
		if (count > PROTO_MAP6_CARGO_CAP)
			count = PROTO_MAP6_CARGO_CAP;
		out[n].count = count;
		out[n].cap = pack->cap == 0 ? (uint32_t)PROTO_MAP6_CARGO_CAP : pack->cap;
		for (k = 0; k < count; k++) {
			out[n].item_id[k] = pack->items[k].object_id;
			out[n].item_kind[k] = pack->items[k].designation_id;
			out[n].item_qty[k] = pack->items[k].quantity;
		}
		n++;
	}
	return n;
}

static int send_empty_containers(struct bytebuf *out)
{
	struct proto_view_containers hdr;

	memset(&hdr, 0, sizeof hdr);
	return buf_add(out, &hdr, sizeof hdr);
}

#define COMM_ENTRY_MAX 65536u

static uint64_t actor_version(const unsigned char *image, const struct proto_map_chunk *chunk,
			      const struct proto_map_object *objects, uint64_t actor)
{
	const struct proto_map6_tail *mtail;
	const struct proto_map6_pub *mpubs;
	uint32_t i;
	uint32_t n;

	if (image == NULL || chunk == NULL || actor == 0)
		return 0;
	if (chunk->magic != PROTO_MAP6_MAGIC)
		return 0;
	mtail = image_tail(image, chunk);
	if (mtail->pub_count > PROTO_MAP6_OBJECT_CAP)
		return 0;
	mpubs = (const struct proto_map6_pub *)(mtail + 1);
	n = ((const struct proto_map6_chunk *)chunk)->object_count;
	if (n > mtail->pub_count)
		n = mtail->pub_count;
	for (i = 0; i < n; i++) {
		if (objects[i].actor_id == actor)
			return mpubs[i].agent_version;
	}
	for (i = 0; i < mtail->pub_count; i++) {
		if (mpubs[i].account_id == actor)
			return mpubs[i].agent_version;
	}
	return 0;
}

static int append_snapshot(struct bytebuf *out, const struct proto_view_snapshot *snap,
			   const unsigned char *image, const struct proto_map_chunk *chunk,
			   const struct proto_map_cell *cells, const struct proto_map_object *objects,
			   uint64_t actor)
{
	struct proto_view_snapshot one = *snap;

	one.agent_version = actor_version(image, chunk, objects, actor);
	one.flags &= (uint32_t)~PROTO_VIEW_MORE;
	if (buf_add(out, &one, sizeof one) != 0)
		return -1;
	if (chunk != NULL && chunk->cell_count != 0 &&
	    buf_add(out, cells, (size_t)chunk->cell_count * sizeof *cells) != 0)
		return -1;
	if (chunk != NULL && chunk->object_count != 0 &&
	    buf_add(out, objects, (size_t)chunk->object_count * sizeof *objects) != 0)
		return -1;
	if (chunk == NULL) {
		struct proto_view_actions acts;

		memset(&acts, 0, sizeof acts);
		return buf_add(out, &acts, sizeof acts);
	}
	return send_actions(out, chunk, actor, NULL);
}

static int in_view9(int32_t x, int32_t y, int32_t ox, int32_t oy)
{
	return x >= ox && y >= oy && x < ox + (int32_t)PROTO_VIEW6_SIDE &&
	       y < oy + (int32_t)PROTO_VIEW6_SIDE;
}

static void origin_save(int slot, int caste, uint64_t actor, int32_t ox, int32_t oy,
			uint64_t gen)
{
	uint32_t i;

	if (slot < 0 || (uint32_t)slot >= PROTO_CONTROL_REGION_SESSION_CAP)
		return;
	if (!caste) {
		conns[slot].have_origin = 1;
		conns[slot].origin_x = ox;
		conns[slot].origin_y = oy;
		conns[slot].origin_gen = gen;
		return;
	}
	for (i = 0; i < PROTO_ACTOR_CAP; i++) {
		if (conns[slot].admitted[i].actor_id != actor)
			continue;
		conns[slot].admitted[i].have_origin = 1;
		conns[slot].admitted[i].origin_x = ox;
		conns[slot].admitted[i].origin_y = oy;
		conns[slot].admitted[i].origin_gen = gen;
		return;
	}
}

static int object_carried(const struct proto_map_object *obj)
{
	return (obj->flags & (uint32_t)PROTO_OBJECT_CARRIED) != 0;
}

static int send_window_names(struct bytebuf *out, const struct proto_map6_pub *pubs,
			     uint32_t pub_n, const struct proto_map_object *objects, uint32_t nobj,
			     int32_t ox, int32_t oy)
{
	struct proto_view_names hdr;
	uint32_t i;
	uint32_t n = 0;

	for (i = 0; i < nobj && i < pub_n; i++) {
		if (object_carried(&objects[i]))
			continue;
		if (!in_view9(objects[i].x, objects[i].y, ox, oy))
			continue;
		if (pubs[i].name_len > 0 && pubs[i].name_len <= PROTO_VIEW_NAME_MAX)
			n++;
	}
	memset(&hdr, 0, sizeof hdr);
	hdr.count = n;
	if (buf_add(out, &hdr, sizeof hdr) != 0)
		return -1;
	for (i = 0; i < nobj && i < pub_n; i++) {
		struct proto_view_name name;
		unsigned char pad[4];
		uint16_t len;
		size_t pad_n;

		if (object_carried(&objects[i]))
			continue;
		if (!in_view9(objects[i].x, objects[i].y, ox, oy))
			continue;
		len = pubs[i].name_len;
		if (len == 0 || len > PROTO_VIEW_NAME_MAX)
			continue;
		memset(&name, 0, sizeof name);
		memset(pad, 0, sizeof pad);
		name.object_id = pubs[i].object_id;
		name.len = len;
		if (buf_add(out, &name, sizeof name) != 0 ||
		    buf_add(out, pubs[i].name, len) != 0)
			return -1;
		pad_n = (4u - ((size_t)len % 4u)) % 4u;
		if (pad_n != 0 && buf_add(out, pad, pad_n) != 0)
			return -1;
	}
	return 0;
}

/* One 9×9 per actor. The window is stitched from the present leaves
 * it touches. A publish delta is leaf-local, so the wire record is
 * a snapshot. *sent_gen is the leaf-sequence fingerprint.
 * The snapshot generation is not the leaf counter. A client drops a
 * snapshot whose generation does not move forward, and each leaf
 * counts on its own.
 * Leaf images stay on this session. A leaf is copied again when its
 * sequence changes or the cached image is not the full leaf.
 */
static uint64_t wire_generation(int slot, uint64_t leaf_gen)
{
	uint64_t sent;

	if (slot < 0 || (uint32_t)slot >= PROTO_CONTROL_REGION_SESSION_CAP)
		return leaf_gen == 0 ? 1u : leaf_gen;
	sent = conns[slot].view_generation;
	if (leaf_gen > sent)
		sent = leaf_gen;
	else
		sent++;
	conns[slot].view_generation = sent;
	return sent;
}

struct held_leaf {
	uint32_t index;
	int full;
	unsigned char *image;
	size_t n;
	int32_t ox;
	int32_t oy;
};

static void held_free(struct held_leaf *held, uint32_t n)
{
	uint32_t i;

	for (i = 0; i < n; i++)
		free(held[i].image);
}

static int held_objects(const struct held_leaf *h, const struct proto_map_object **objs,
			uint32_t *nobj)
{
	const struct proto_map6_chunk *m6;
	size_t off;

	*objs = NULL;
	*nobj = 0;
	if (h == NULL || h->image == NULL || h->n < sizeof *m6)
		return -1;
	m6 = (const struct proto_map6_chunk *)h->image;
	if (m6->object_count > PROTO_MAP6_OBJECT_CAP)
		return -1;
	off = sizeof *m6 + (size_t)m6->cell_count * sizeof(struct proto_map6_cell);
	if (off > h->n ||
	    (size_t)m6->object_count * sizeof(struct proto_map_object) > h->n - off)
		return -1;
	*objs = (const struct proto_map_object *)(h->image + off);
	*nobj = m6->object_count;
	return 0;
}

static int object_is_actor(const struct proto_map_object *obj, uint64_t actor, int caste)
{
	if (caste)
		return obj->actor_id == actor;
	return obj->object_id == PROTO_PLAYER_OBJECT_BASE + actor || obj->actor_id == actor;
}

static int held_actor(const struct held_leaf *held, uint32_t nheld, uint64_t actor, int caste,
		      int32_t *wx, int32_t *wy, const struct held_leaf **out)
{
	uint32_t h;
	uint32_t o;

	for (h = 0; h < nheld; h++) {
		const struct proto_map_object *objs;
		uint32_t nobj;

		if (held_objects(&held[h], &objs, &nobj) != 0)
			continue;
		for (o = 0; o < nobj; o++) {
			if (!object_is_actor(&objs[o], actor, caste))
				continue;
			if (wx != NULL)
				*wx = objs[o].x + held[h].ox;
			if (wy != NULL)
				*wy = objs[o].y + held[h].oy;
			if (out != NULL)
				*out = &held[h];
			return 0;
		}
	}
	return -1;
}

static int pub_for_object(const struct held_leaf *h, uint64_t object_id, struct proto_map6_pub *out)
{
	const struct proto_map6_chunk *m6;
	const struct proto_map6_tail *tail;
	const struct proto_map6_pub *pubs;
	uint32_t i;

	memset(out, 0, sizeof *out);
	out->object_id = object_id;
	if (h == NULL || !h->full)
		return 0;
	m6 = (const struct proto_map6_chunk *)h->image;
	if (h->n < proto_map6_image_bytes(m6->cell_count))
		return -1;
	tail = image_tail(h->image, (const struct proto_map_chunk *)m6);
	if (tail->pub_count > PROTO_MAP6_OBJECT_CAP)
		return -1;
	pubs = (const struct proto_map6_pub *)(tail + 1);
	for (i = 0; i < tail->pub_count; i++) {
		if (pubs[i].object_id != object_id)
			continue;
		*out = pubs[i];
		return 0;
	}
	return 0;
}

static int send_empty_affords(struct bytebuf *out)
{
	struct proto_view_affords hdr;

	memset(&hdr, 0, sizeof hdr);
	return buf_add(out, &hdr, sizeof hdr);
}

static int send_empty_cargo(struct bytebuf *out, uint64_t account)
{
	struct proto_view_cargo hdr;

	memset(&hdr, 0, sizeof hdr);
	hdr.account_id = account;
	hdr.cap = PROTO_MAP6_CARGO_CAP;
	return buf_add(out, &hdr, sizeof hdr);
}

static int send_empty_actions(struct bytebuf *out)
{
	struct proto_view_actions acts;

	memset(&acts, 0, sizeof acts);
	return buf_add(out, &acts, sizeof acts);
}

static const struct proto_map6_cargos *held_cargos(const struct held_leaf *h)
{
	const struct proto_map6_chunk *m6;
	const struct proto_map6_tail *tail;
	const struct proto_map6_pub *pubs;
	const struct proto_map6_result *results;

	if (h == NULL || !h->full || h->image == NULL)
		return NULL;
	m6 = (const struct proto_map6_chunk *)h->image;
	if (h->n < proto_map6_image_bytes(m6->cell_count))
		return NULL;
	tail = image_tail(h->image, (const struct proto_map_chunk *)m6);
	if (tail->pub_count > PROTO_MAP6_OBJECT_CAP || tail->result_count > PROTO_MAP6_RESULT_CAP)
		return NULL;
	pubs = (const struct proto_map6_pub *)(tail + 1);
	results = (const struct proto_map6_result *)(pubs + PROTO_MAP6_OBJECT_CAP);
	return (const struct proto_map6_cargos *)(results + PROTO_MAP6_RESULT_CAP);
}

#define STITCH_PACK_PTRS (4u * PROTO_MAP6_CARGO_PACKS)

static uint32_t collect_packs(const struct held_leaf *held, uint32_t nheld,
			      const struct proto_map6_cargo_pack **out, uint32_t cap)
{
	uint32_t n = 0;
	uint32_t h;

	for (h = 0; h < nheld && n < cap; h++) {
		const struct proto_map6_cargos *cargos = held_cargos(&held[h]);
		uint32_t i;
		uint32_t count;

		if (cargos == NULL)
			continue;
		count = cargos->pack_count;
		if (count > PROTO_MAP6_CARGO_PACKS)
			continue;
		for (i = 0; i < count && n < cap; i++) {
			if (cargos->packs[i].count > PROTO_MAP6_CARGO_CAP)
				continue;
			out[n++] = &cargos->packs[i];
		}
	}
	return n;
}

static int gather_shown(const struct held_leaf *held, uint32_t nheld, int32_t ox, int32_t oy,
			int32_t world, const struct proto_map6_cell *cells,
			struct proto_map_object *shown, struct proto_map6_pub *pubs,
			uint32_t *nshown)
{
	uint32_t h;

	*nshown = 0;
	for (h = 0; h < nheld && *nshown < PROTO_VIEW_MAX_OBJECTS; h++) {
		const struct proto_map_object *objs;
		uint32_t nobj;
		uint32_t o;

		if (held_objects(&held[h], &objs, &nobj) != 0)
			return -1;
		for (o = 0; o < nobj && *nshown < PROTO_VIEW_MAX_OBJECTS; o++) {
			struct proto_map_object one = objs[o];
			int32_t sx;
			int32_t sy;

			if (object_carried(&one))
				continue;
			one.x += held[h].ox;
			one.y += held[h].oy;
			sx = one.x;
			sy = one.y;
			if (!slot_in_view(one.x, one.y, ox, oy, world, &sx, &sy))
				continue;
			one.x = sx;
			one.y = sy;
			if (cells != NULL) {
				int32_t lx = one.x - ox;
				int32_t ly = one.y - oy;

				if (lx >= 0 && ly >= 0 && lx < (int32_t)PROTO_VIEW6_SIDE &&
				    ly < (int32_t)PROTO_VIEW6_SIDE &&
				    !(lx == PROTO_VIEW6_CENTER && ly == PROTO_VIEW6_CENTER) &&
				    cells[(uint32_t)ly * PROTO_VIEW6_SIDE + (uint32_t)lx].terrain_id ==
					    0)
					continue;
			}
			if (pub_for_object(&held[h], one.object_id, &pubs[*nshown]) != 0)
				return -1;
			pubs[*nshown].x = one.x;
			pubs[*nshown].y = one.y;
			shown[(*nshown)++] = one;
		}
	}
	return 0;
}

static int32_t wrap_coord(int32_t v, int32_t world)
{
	if (world <= 0)
		return v;
	v %= world;
	if (v < 0)
		v += world;
	return v;
}

static int self_in_held(const struct held_leaf *held, uint32_t nheld, uint64_t actor, int caste,
			int32_t ox, int32_t oy, int32_t world, struct proto_map_object *out)
{
	uint32_t h;

	for (h = 0; h < nheld; h++) {
		const struct proto_map_object *objs;
		uint32_t nobj;
		uint32_t o;

		if (held_objects(&held[h], &objs, &nobj) != 0)
			continue;
		for (o = 0; o < nobj; o++) {
			struct proto_map_object one = objs[o];
			int32_t sx;
			int32_t sy;

			if (!object_is_actor(&one, actor, caste))
				continue;
			one.x += held[h].ox;
			one.y += held[h].oy;
			sx = one.x;
			sy = one.y;
			if (!slot_in_view(one.x, one.y, ox, oy, world, &sx, &sy))
				continue;
			one.x = sx;
			one.y = sy;
			*out = one;
			return 0;
		}
	}
	return -1;
}

/* 0 filled offers from the leaves the actor's 9×9 touches.
 * -1 the actor window could not be copied. The caller then keeps
 * the leaf's own verb ids.
 */
static int offers_at(uint64_t actor, int caste, int32_t cx, int32_t cy, struct stitch_offers *out)
{
	struct held_leaf held[4];
	uint32_t seen[4];
	uint32_t nheld = 0;
	uint32_t nseen = 0;
	struct proto_view6_window win;
	struct proto_map6_cell cells[PROTO_VIEW6_CELLS];
	struct proto_map_object shown[PROTO_VIEW_MAX_OBJECTS];
	struct proto_map6_pub pubs[PROTO_VIEW_MAX_OBJECTS];
	const struct proto_map6_cargo_pack *pack_ptrs[STITCH_PACK_PTRS];
	struct proto_map_object self_store;
	const struct proto_map_object *self = NULL;
	const struct proto_scaffold_mem_hdr *hdr = NULL;
	const struct held_leaf *actor_leaf = NULL;
	uint32_t nshown = 0;
	uint32_t npacks;
	int32_t world = 0;
	int dy;
	int dx;
	uint32_t i;
	int rc = -1;

	memset(held, 0, sizeof held);
	memset(out, 0, sizeof *out);
	if (scaffold_base == NULL || scaffold_hdr(scaffold_base, scaffold_bytes, &hdr) != 0)
		return -1;
	world = (int32_t)hdr->side * (int32_t)hdr->leaves_wide;
	if (scaffold_stitch(scaffold_base, scaffold_bytes, cx, cy, &win, cells) != 0)
		return -1;
	for (dy = -1; dy <= 1; dy++) {
		for (dx = -1; dx <= 1; dx++) {
			uint32_t index = 0;
			uint32_t s;
			int32_t x = wrap_coord(cx + dx, world);
			int32_t y = wrap_coord(cy + dy, world);

			if (scaffold_world_leaf(scaffold_base, scaffold_bytes, x, y, &index, NULL,
						NULL) != 0)
				continue;
			for (s = 0; s < nseen; s++) {
				if (seen[s] == index)
					break;
			}
			if (s < nseen || nseen >= 4u)
				continue;
			seen[nseen++] = index;
		}
	}
	for (i = 0; i < nseen && nheld < 4u; i++) {
		unsigned char *image = NULL;
		size_t n = 0;

		if (scaffold_copy_leaf(scaffold_base, scaffold_bytes, seen[i], 1, &image, &n) != 0)
			continue;
		held[nheld].index = seen[i];
		held[nheld].full = 1;
		held[nheld].image = image;
		held[nheld].n = n;
		if (scaffold_leaf_origin(scaffold_base, scaffold_bytes, seen[i], &held[nheld].ox,
					 &held[nheld].oy) != 0) {
			free(image);
			held[nheld].image = NULL;
			continue;
		}
		nheld++;
	}
	if (gather_shown(held, nheld, win.origin_x, win.origin_y, world, cells, shown, pubs,
			 &nshown) != 0)
		goto done;
	for (i = 0; i < nshown; i++) {
		if (object_is_actor(&shown[i], actor, caste)) {
			self = &shown[i];
			break;
		}
	}
	if (self == NULL &&
	    self_in_held(held, nheld, actor, caste, win.origin_x, win.origin_y, world,
			 &self_store) == 0)
		self = &self_store;
	if (self == NULL)
		goto done;
	if (held_actor(held, nheld, actor, caste, NULL, NULL, &actor_leaf) != 0)
		goto done;
	npacks = collect_packs(held, nheld, pack_ptrs, STITCH_PACK_PTRS);
	build_offers(self, cx, cy,
		     actor_leaf->image == NULL
			     ? 0
			     : ((const struct proto_map6_chunk *)actor_leaf->image)->flags,
		     cells, shown, pubs, nshown, pack_ptrs, npacks, out);
	rc = 0;
done:
	held_free(held, nheld);
	return rc;
}

/* Session-thread copies. Not inside conn_slot: release_slot frees
 * them before the seat can be claimed again.
 */
struct kept_leaf {
	uint32_t sequence;
	int full;
	int32_t ox;
	int32_t oy;
	unsigned char *image;
	size_t n;
};

static struct kept_leaf leaf_keep[PROTO_CONTROL_REGION_SESSION_CAP][PROTO_SCAFFOLD_LEAVES];

static void leaf_keep_clear(int slot)
{
	uint32_t i;

	if (slot < 0 || (uint32_t)slot >= PROTO_CONTROL_REGION_SESSION_CAP)
		return;
	for (i = 0; i < PROTO_SCAFFOLD_LEAVES; i++) {
		free(leaf_keep[slot][i].image);
		memset(&leaf_keep[slot][i], 0, sizeof leaf_keep[slot][i]);
	}
}

/* held[] points at the cache. The caller does not free those images.
 * 0 the present leaves are listed. -1 the seat or the scaffold is
 * unusable.
 */
static int leaf_hold(int slot, struct held_leaf *held, uint32_t *nheld, uint32_t *failed_mask)
{
	const struct proto_scaffold_mem_hdr *hdr;
	uint32_t i;

	if (nheld == NULL || held == NULL)
		return -1;
	*nheld = 0;
	if (slot < 0 || (uint32_t)slot >= PROTO_CONTROL_REGION_SESSION_CAP)
		return -1;
	if (scaffold_base == NULL || scaffold_hdr(scaffold_base, scaffold_bytes, &hdr) != 0)
		return -1;
	for (i = 0; i < hdr->leaf_count && i < PROTO_SCAFFOLD_LEAVES; i++) {
		struct kept_leaf *k = &leaf_keep[slot][i];
		uint32_t sequence = 0;
		uint32_t present = 0;
		unsigned char *image = NULL;
		size_t n = 0;
		int32_t ox = 0;
		int32_t oy = 0;
		int full = 1;

		if (scaffold_leaf_meta(scaffold_base, scaffold_bytes, i, &sequence, &present,
				       NULL) != 0)
			continue;
		if (present != 1u) {
			free(k->image);
			memset(k, 0, sizeof *k);
			continue;
		}
		if (k->image != NULL && k->full && k->sequence == sequence) {
			held[*nheld].index = i;
			held[*nheld].full = 1;
			held[*nheld].image = k->image;
			held[*nheld].n = k->n;
			held[*nheld].ox = k->ox;
			held[*nheld].oy = k->oy;
			(*nheld)++;
			continue;
		}
		if (scaffold_copy_leaf(scaffold_base, scaffold_bytes, i, 1, &image, &n) != 0) {
			full = 0;
			if (scaffold_copy_leaf(scaffold_base, scaffold_bytes, i, 0, &image, &n) !=
			    0) {
				free(k->image);
				memset(k, 0, sizeof *k);
				if (failed_mask != NULL && i < 32u)
					*failed_mask |= 1u << i;
				continue;
			}
		}
		if (scaffold_leaf_origin(scaffold_base, scaffold_bytes, i, &ox, &oy) != 0) {
			free(image);
			free(k->image);
			memset(k, 0, sizeof *k);
			if (failed_mask != NULL && i < 32u)
				*failed_mask |= 1u << i;
			continue;
		}
		free(k->image);
		k->sequence = sequence;
		k->full = full;
		k->ox = ox;
		k->oy = oy;
		k->image = image;
		k->n = n;
		held[*nheld].index = i;
		held[*nheld].full = full;
		held[*nheld].image = image;
		held[*nheld].n = n;
		held[*nheld].ox = ox;
		held[*nheld].oy = oy;
		(*nheld)++;
	}
	for (; i < PROTO_SCAFFOLD_LEAVES; i++) {
		free(leaf_keep[slot][i].image);
		memset(&leaf_keep[slot][i], 0, sizeof leaf_keep[slot][i]);
	}
	return 0;
}

/* Same cell read as scaffold_stitch. The wire x,y stay unwrapped. */
static const struct proto_map6_cell *sample_kept(const unsigned char *image, size_t n, int32_t lx,
						 int32_t ly, uint32_t side)
{
	const struct proto_map6_chunk *chunk;
	const struct proto_map6_cell *src;
	size_t cells_n;
	uint32_t i;

	if (image == NULL || n < sizeof *chunk || lx < 0 || ly < 0 || (uint32_t)lx >= side ||
	    (uint32_t)ly >= side)
		return NULL;
	chunk = (const struct proto_map6_chunk *)image;
	if (chunk->magic != PROTO_MAP6_MAGIC || chunk->version != (uint16_t)PROTO_MAP6_VERSION ||
	    chunk->cell_count == 0 || chunk->cell_count > PROTO_MAP6_CELL_CAP)
		return NULL;
	cells_n = sizeof *chunk + (size_t)chunk->cell_count * sizeof(struct proto_map6_cell);
	if (cells_n > n)
		return NULL;
	src = (const struct proto_map6_cell *)(chunk + 1);
	if (chunk->cell_count == side * side) {
		const struct proto_map6_cell *c = &src[(uint32_t)ly * side + (uint32_t)lx];

		if (c->x == lx && c->y == ly)
			return c;
	}
	for (i = 0; i < chunk->cell_count; i++) {
		if (src[i].x == lx && src[i].y == ly)
			return &src[i];
	}
	return NULL;
}

static const struct held_leaf *kept_at(const struct held_leaf *held, uint32_t nheld, uint32_t index)
{
	uint32_t i;

	for (i = 0; i < nheld; i++) {
		if (held[i].index == index && held[i].image != NULL)
			return &held[i];
	}
	return NULL;
}

static int stitch_from_held(const struct held_leaf *held, uint32_t nheld, int32_t cx, int32_t cy,
			    struct proto_view6_window *win, struct proto_map6_cell *cells)
{
	const struct proto_scaffold_mem_hdr *hdr;
	int ly;
	int lx;

	if (win == NULL || cells == NULL ||
	    scaffold_hdr(scaffold_base, scaffold_bytes, &hdr) != 0)
		return -1;
	if (nheld != 0 && held == NULL)
		return -1;
	memset(win, 0, sizeof *win);
	win->origin_x = cx - (int32_t)PROTO_VIEW6_CENTER;
	win->origin_y = cy - (int32_t)PROTO_VIEW6_CENTER;
	win->world_gen = scaffold_world_gen(scaffold_base, scaffold_bytes);
	for (ly = 0; ly < (int)PROTO_VIEW6_SIDE; ly++) {
		for (lx = 0; lx < (int)PROTO_VIEW6_SIDE; lx++) {
			struct proto_map6_cell *out =
				&cells[(uint32_t)ly * PROTO_VIEW6_SIDE + (uint32_t)lx];
			int32_t wx = win->origin_x + lx;
			int32_t wy = win->origin_y + ly;
			int32_t world = (int32_t)hdr->side * (int32_t)hdr->leaves_wide;
			int32_t sx = wrap_coord(wx, world);
			int32_t sy = wrap_coord(wy, world);
			uint32_t index = 0;
			int32_t local_x = 0;
			int32_t local_y = 0;
			const struct held_leaf *leaf;
			const struct proto_map6_cell *found;

			memset(out, 0, sizeof *out);
			out->x = wx;
			out->y = wy;
			if (scaffold_world_leaf(scaffold_base, scaffold_bytes, sx, sy, &index,
						&local_x, &local_y) != 0)
				continue;
			leaf = kept_at(held, nheld, index);
			if (leaf == NULL)
				continue;
			found = sample_kept(leaf->image, leaf->n, local_x, local_y, hdr->side);
			if (found == NULL)
				continue;
			out->terrain_id = found->terrain_id;
			out->flags = found->flags;
			out->watermark = found->watermark;
			out->x = wx;
			out->y = wy;
		}
	}
	stitch_fog(cells);
	return 0;
}

static uint64_t fnv_byte(uint64_t h, unsigned char b)
{
	h ^= b;
	h *= 0x100000001b3ull;
	return h;
}

static uint64_t fnv_bytes(uint64_t h, const void *p, size_t n)
{
	const unsigned char *b = p;
	size_t i;

	for (i = 0; i < n; i++)
		h = fnv_byte(h, b[i]);
	return h;
}

static uint64_t fnv_u32(uint64_t h, uint32_t v)
{
	h = fnv_byte(h, (unsigned char)v);
	h = fnv_byte(h, (unsigned char)(v >> 8));
	h = fnv_byte(h, (unsigned char)(v >> 16));
	return fnv_byte(h, (unsigned char)(v >> 24));
}

static uint64_t fnv_u64(uint64_t h, uint64_t v)
{
	uint32_t i;

	for (i = 0; i < 8u; i++)
		h = fnv_byte(h, (unsigned char)(v >> (i * 8)));
	return h;
}

/* Another admitted body of this caste. Its move is not a change
 * in this body's window.
 */
static int admitted_sibling(int slot, uint64_t self, uint64_t actor_id)
{
	uint32_t i;

	if (actor_id == 0 || actor_id == self)
		return 0;
	if (slot < 0 || (uint32_t)slot >= PROTO_CONTROL_REGION_SESSION_CAP)
		return 0;
	for (i = 0; i < PROTO_ACTOR_CAP; i++) {
		if (conns[slot].admitted[i].actor_id == actor_id)
			return 1;
	}
	return 0;
}

/* Cells in stitch order, then objects in gather order.
 * Watermark, generation, sim_tick, health, thirst, and hunger
 * are left out. skip_siblings drops other admitted bodies.
 */
static uint64_t view_sig(int slot, int caste, uint64_t actor, const struct proto_map6_cell *cells,
			 const struct proto_map_object *objs, const struct proto_map6_pub *pubs,
			 uint32_t nobj, int skip_siblings)
{
	uint64_t h = 0xcbf29ce484222325ull;
	uint32_t i;

	for (i = 0; i < PROTO_VIEW6_CELLS; i++) {
		h = fnv_u32(h, (uint32_t)cells[i].x);
		h = fnv_u32(h, (uint32_t)cells[i].y);
		h = fnv_u32(h, cells[i].terrain_id);
		h = fnv_u32(h, cells[i].flags);
	}
	for (i = 0; i < nobj; i++) {
		uint16_t len = 0;

		if (skip_siblings && caste && admitted_sibling(slot, actor, objs[i].actor_id))
			continue;
		h = fnv_u64(h, objs[i].object_id);
		h = fnv_u32(h, (uint32_t)objs[i].x);
		h = fnv_u32(h, (uint32_t)objs[i].y);
		h = fnv_u32(h, objs[i].designation_id);
		h = fnv_u32(h, objs[i].flags);
		if (pubs != NULL)
			len = pubs[i].name_len;
		if (len > PROTO_MAP6_NAME_MAX)
			len = (uint16_t)PROTO_MAP6_NAME_MAX;
		h = fnv_u32(h, len);
		if (len != 0 && pubs != NULL)
			h = fnv_bytes(h, pubs[i].name, len);
	}
	return h;
}

static int pub_same(int slot, int caste, uint64_t actor, uint64_t sig)
{
	uint32_t i;

	if (slot < 0 || (uint32_t)slot >= PROTO_CONTROL_REGION_SESSION_CAP)
		return 0;
	if (!caste)
		return conns[slot].have_pub && conns[slot].pub_sig == sig;
	for (i = 0; i < PROTO_ACTOR_CAP; i++) {
		if (conns[slot].admitted[i].actor_id != actor)
			continue;
		return conns[slot].admitted[i].have_pub && conns[slot].admitted[i].pub_sig == sig;
	}
	return 0;
}

static void pub_store(int slot, int caste, uint64_t actor, uint64_t sig)
{
	uint32_t i;

	if (slot < 0 || (uint32_t)slot >= PROTO_CONTROL_REGION_SESSION_CAP)
		return;
	if (!caste) {
		conns[slot].have_pub = 1;
		conns[slot].pub_sig = sig;
		return;
	}
	for (i = 0; i < PROTO_ACTOR_CAP; i++) {
		if (conns[slot].admitted[i].actor_id != actor)
			continue;
		conns[slot].admitted[i].have_pub = 1;
		conns[slot].admitted[i].pub_sig = sig;
		return;
	}
}

static int sig_posted(const uint64_t *sigs, uint32_t n, uint64_t sig)
{
	uint32_t i;

	for (i = 0; i < n; i++) {
		if (sigs[i] == sig)
			return 1;
	}
	return 0;
}

static int send_map6_view(int fd, int slot, uint64_t observer, uint64_t *sent_gen, int *have_base,
			  uint64_t *sent_world, int *grid_sent)
{
	struct held_leaf held[PROTO_SCAFFOLD_LEAVES];
	struct proto_map_object *world = NULL;
	uint32_t *world_leaf = NULL;
	uint64_t actors[PROTO_ACTOR_CAP];
	uint32_t nheld = 0;
	uint32_t nworld = 0;
	uint32_t nactors = 0;
	uint32_t failed_mask = 0;
	uint32_t i;
	int caste = 0;
	int rc = -1;
	uint64_t fingerprint;

	memset(held, 0, sizeof held);
	if (sent_gen != NULL)
		*sent_gen = 0;
	if (scaffold_base == NULL)
		return -1;
	fingerprint = scaffold_fingerprint(scaffold_base, scaffold_bytes);
	if (sent_gen != NULL)
		*sent_gen = fingerprint;
	if (leaf_hold(slot, held, &nheld, &failed_mask) != 0)
		return -1;
	world = calloc(PROTO_MAP6_OBJECT_CAP, sizeof *world);
	world_leaf = calloc(PROTO_MAP6_OBJECT_CAP, sizeof *world_leaf);
	if (world == NULL || world_leaf == NULL)
		goto out;
	for (i = 0; i < nheld; i++) {
		const struct proto_map_object *objs;
		uint32_t nobj;
		uint32_t o;

		if (held_objects(&held[i], &objs, &nobj) != 0)
			goto out;
		for (o = 0; o < nobj && nworld < PROTO_MAP6_OBJECT_CAP; o++) {
			world[nworld] = objs[o];
			world[nworld].x += held[i].ox;
			world[nworld].y += held[i].oy;
			world_leaf[nworld] = held[i].index;
			nworld++;
		}
	}
	if (slot >= 0 && (uint32_t)slot < PROTO_CONTROL_REGION_SESSION_CAP &&
	    conns[slot].agent && conns[slot].registered && conns[slot].caste_id >= 1)
		caste = 1;
	for (i = 0; i < nheld; i++) {
		if (!held[i].full)
			continue;
		if (send_ruleset6_results(fd, slot, held[i].index, held[i].image,
					  (const struct proto_map_chunk *)held[i].image,
					  observer) != 0)
			goto out;
	}
	if (emit_roster(fd, slot, world, world_leaf, nworld, failed_mask) != 0)
		goto out;
	if (caste) {
		for (i = 0; i < PROTO_ACTOR_CAP; i++) {
			if (conns[slot].admitted[i].actor_id == 0)
				continue;
			actors[nactors++] = conns[slot].admitted[i].actor_id;
		}
	} else if (observer != 0) {
		actors[nactors++] = observer;
	}
	{
		uint8_t *pack;
		uint32_t pack_n;
		uint32_t pack_cap;
		uint32_t emitted = 0;
		struct proto_view_bundle bundle;
		struct proto_frame frame;
		uint64_t leaf_max = 0;
		uint64_t wire_gen;
		int32_t world_side = 0;
		const struct proto_scaffold_mem_hdr *shdr = NULL;
		uint64_t posted_sig[PROTO_ACTOR_CAP];
		uint32_t nposted = 0;

		if (scaffold_hdr(scaffold_base, scaffold_bytes, &shdr) == 0)
			world_side = (int32_t)shdr->side * (int32_t)shdr->leaves_wide;
		for (i = 0; i < nactors; i++) {
			const struct held_leaf *found = NULL;
			const struct proto_map6_chunk *chunk;
			int32_t ax = 0;
			int32_t ay = 0;

			if (held_actor(held, nheld, actors[i], caste, &ax, &ay, &found) != 0 ||
			    found == NULL)
				continue;
			chunk = (const struct proto_map6_chunk *)found->image;
			if (chunk->generation > leaf_max)
				leaf_max = chunk->generation;
		}
		wire_gen = wire_generation(slot, leaf_max);
		pack_cap = (uint32_t)sizeof bundle +
			   nactors * ((uint32_t)sizeof(struct proto_view_bundle_entry) +
				      COMM_ENTRY_MAX);
		pack = malloc(pack_cap);
		if (pack == NULL)
			goto out;
		memset(&bundle, 0, sizeof bundle);
		bundle.count = 0;
		pack_n = (uint32_t)sizeof bundle;
		for (i = 0; i < nactors; i++) {
			struct proto_view_bundle_entry ent;
			struct proto_view6_window win;
			struct proto_map6_cell cells[PROTO_VIEW6_CELLS];
			struct proto_map_object shown[PROTO_VIEW_MAX_OBJECTS];
			struct proto_map6_pub shown_pubs[PROTO_VIEW_MAX_OBJECTS];
			struct proto_view_snapshot snap;
			struct bytebuf buf;
			const struct held_leaf *actor_leaf = NULL;
			const struct proto_map6_chunk *m6 = NULL;
			const struct proto_map6_tail *tail = NULL;
			struct stitch_offers offers;
			struct proto_map_object self_store;
			const struct proto_map_object *self = NULL;
			const struct proto_map6_cargo_pack *pack_ptrs[STITCH_PACK_PTRS];
			struct proto_msg_pack msg_packs[32];
			int32_t cx = 0;
			int32_t cy = 0;
			uint32_t nshown = 0;
			uint32_t npack_ptrs = 0;
			uint32_t nmsg = 0;
			uint32_t s;
			uint32_t start;
			int have_offers = 0;
			int publish_window = 0;
			uint64_t generation = 0;
			uint64_t sim_tick = 0;
			uint64_t world_version = 0;
			uint32_t map_flags = 0;
			int afford = 0;

			/* Not in a published leaf yet. wait_applied returns
			 * when the command leaves the queue, before that
			 * publish. Do not invent world (0, 0).
			 */
			if (held_actor(held, nheld, actors[i], caste, &cx, &cy, &actor_leaf) != 0)
				continue;
			if (stitch_from_held(held, nheld, cx, cy, &win, cells) != 0) {
				free(pack);
				goto out;
			}
			/* A missed copy reports world_gen 0. After a real
			 * generation was sent, that window is not sent
			 * and not published. The snapshot cells stay the
			 * stitch.
			 */
			if (win.world_gen == 0 && sent_world != NULL && *sent_world != 0)
				continue;
			if (win.world_gen != 0) {
				if (grid_sent != NULL && !*grid_sent) {
					int sent = send_leaf_grid(fd, win.world_gen);

					if (sent < 0) {
						free(pack);
						goto out;
					}
					if (sent == 0)
						*grid_sent = 1;
				}
				if (sent_world != NULL)
					*sent_world = win.world_gen;
				publish_window = 1;
			}
			win.publisher = caste ? actors[i] : 0;
			if (gather_shown(held, nheld, win.origin_x, win.origin_y, world_side, cells,
					 shown, shown_pubs, &nshown) != 0) {
				free(pack);
				goto out;
			}
			if (actor_leaf != NULL)
				m6 = (const struct proto_map6_chunk *)actor_leaf->image;
			if (m6 != NULL) {
				generation = m6->generation;
				map_flags = m6->flags;
				afford = actor_leaf->full &&
					 actor_leaf->n >= proto_map6_image_bytes(m6->cell_count);
				if (afford) {
					tail = image_tail(actor_leaf->image,
							  (const struct proto_map_chunk *)m6);
					sim_tick = tail->sim_tick;
					world_version = tail->world_version;
				}
			}
			if (afford) {
				npack_ptrs = collect_packs(held, nheld, pack_ptrs, STITCH_PACK_PTRS);
				for (s = 0; s < nshown; s++) {
					if (object_is_actor(&shown[s], actors[i], caste)) {
						self = &shown[s];
						break;
					}
				}
				if (self == NULL &&
				    self_in_held(held, nheld, actors[i], caste, win.origin_x,
						 win.origin_y, world_side, &self_store) == 0)
					self = &self_store;
				if (self != NULL) {
					build_offers(self, cx, cy, map_flags, cells, shown, shown_pubs,
						     nshown, pack_ptrs, npack_ptrs, &offers);
					have_offers = 1;
				}
				nmsg = fill_msg_packs(msg_packs, 32, shown, nshown, pack_ptrs,
						      npack_ptrs);
			}
			if (publish_window && slot >= 0) {
				uint64_t mine = view_sig(slot, caste, actors[i], cells, shown,
							 shown_pubs, nshown, 1);
				uint64_t full = view_sig(slot, 0, 0, cells, shown, shown_pubs, nshown,
							 0);
				int same = pub_same(slot, caste, actors[i], mine);

				if (!same && !sig_posted(posted_sig, nposted, full)) {
					(void)bus_publish((uint32_t)slot, &win, cells, shown, nshown,
							  shown_pubs, nshown, generation, sim_tick,
							  nmsg != 0 ? msg_packs : NULL, nmsg);
					if (nposted < PROTO_ACTOR_CAP)
						posted_sig[nposted++] = full;
				}
				pub_store(slot, caste, actors[i], mine);
			}
			memset(&snap, 0, sizeof snap);
			snap.generation = wire_gen;
			snap.cell_count = PROTO_VIEW6_CELLS;
			snap.object_count = nshown;
			snap.ruleset_id = 6u;
			snap.sim_tick = sim_tick;
			snap.world_version = world_version;
			if (afford) {
				const struct proto_map_object *objs = NULL;
				uint32_t nobj = 0;

				if (held_objects(actor_leaf, &objs, &nobj) == 0)
					snap.agent_version =
						actor_version(actor_leaf->image,
							      (const struct proto_map_chunk *)m6,
							      objs, actors[i]);
			}
			if ((map_flags & PROTO_MAP_PAUSED) != 0)
				snap.flags |= (uint32_t)PROTO_VIEW_PAUSED;
			if ((map_flags & PROTO_MAP_PAUSE_GM) != 0)
				snap.flags |= (uint32_t)PROTO_VIEW_PAUSE_GM;
			memset(&ent, 0, sizeof ent);
			ent.actor_id = actors[i];
			ent.kind = (uint16_t)PROTO_VIEW_SNAPSHOT;
			start = pack_n + (uint32_t)sizeof ent;
			if (start > pack_cap) {
				free(pack);
				goto out;
			}
			buf.p = pack + start;
			buf.n = 0;
			buf.cap = pack_cap - start;
			if (buf_add(&buf, &snap, sizeof snap) != 0 ||
			    buf_add(&buf, &win, sizeof win) != 0 ||
			    buf_add(&buf, cells, sizeof cells) != 0 ||
			    (nshown != 0 &&
			     buf_add(&buf, shown, (size_t)nshown * sizeof shown[0]) != 0) ||
			    send_window_names(&buf, shown_pubs, nshown, shown, nshown,
					      win.origin_x, win.origin_y) != 0) {
				free(pack);
				goto out;
			}
			if (afford) {
				if ((have_offers ? send_affords(&buf, actors[i], &offers)
						 : send_empty_affords(&buf)) != 0 ||
				    send_cargo(&buf, actor_leaf->image,
					       (const struct proto_map_chunk *)m6, actors[i]) != 0 ||
				    send_containers(&buf, shown, nshown, pack_ptrs, npack_ptrs) !=
					    0 ||
				    send_actions(&buf, (const struct proto_map_chunk *)m6, actors[i],
						 have_offers ? &offers : NULL) != 0) {
					free(pack);
					goto out;
				}
			} else if (send_empty_affords(&buf) != 0 ||
				   send_empty_cargo(&buf, actors[i]) != 0 ||
				   send_empty_containers(&buf) != 0 ||
				   send_empty_actions(&buf) != 0) {
				free(pack);
				goto out;
			}
			ent.nbytes = buf.n;
			memcpy(pack + pack_n, &ent, sizeof ent);
			pack_n = start + buf.n;
			origin_save(slot, caste, actors[i], win.origin_x, win.origin_y,
				    win.world_gen);
			emitted++;
		}
		/* A player bundle has to name one actor, so a missing
		 * body sends nothing. The next fingerprint change sends
		 * the real window. A caste with no located actor still
		 * gets the empty bundle.
		 */
		if (emitted == 0 && !caste) {
			free(pack);
		} else {
			bundle.count = emitted;
			bundle.generation = wire_gen;
			memcpy(pack, &bundle, sizeof bundle);
			memset(&frame, 0, sizeof frame);
			frame.magic = PROTO_VIEW_MAGIC;
			frame.version = (uint16_t)PROTO_LAYOUT_VERSION;
			frame.type = (uint16_t)PROTO_VIEW_BUNDLE;
			frame.nbytes = pack_n;
			if (write_full(fd, &frame, sizeof frame) != 0 ||
			    (pack_n != 0 && write_full(fd, pack, pack_n) != 0)) {
				free(pack);
				goto out;
			}
			free(pack);
		}
	}
	if (have_base != NULL)
		*have_base = 1;
	rc = 0;
out:
	free(world);
	free(world_leaf);
	/* held[] points at the session leaf cache. */
	return rc;
}

static int send_observation(int fd, int slot, uint64_t observer, uint64_t *sent_gen, int *have_base,
			    uint64_t *sent_world, int *grid_sent)
{
	struct proto_view_snapshot snap;

	memset(&snap, 0, sizeof snap);
	if (sent_gen != NULL)
		*sent_gen = 0;
	if (scaffold_base == NULL) {
		uint8_t entry[256];
		struct bytebuf buf;
		struct proto_view_bundle bundle;
		struct proto_view_bundle_entry ent;
		struct proto_frame frame;

		memset(&bundle, 0, sizeof bundle);
		memset(&ent, 0, sizeof ent);
		memset(&frame, 0, sizeof frame);
		buf.p = entry;
		buf.n = 0;
		buf.cap = (uint32_t)sizeof entry;
		ent.actor_id = observer;
		ent.kind = (uint16_t)PROTO_VIEW_SNAPSHOT;
		if (append_snapshot(&buf, &snap, NULL, NULL, NULL, NULL, observer) != 0)
			return -1;
		ent.nbytes = buf.n;
		bundle.count = 1;
		frame.magic = PROTO_VIEW_MAGIC;
		frame.version = (uint16_t)PROTO_LAYOUT_VERSION;
		frame.type = (uint16_t)PROTO_VIEW_BUNDLE;
		frame.nbytes = (uint32_t)(sizeof bundle + sizeof ent + buf.n);
		if (write_full(fd, &frame, sizeof frame) != 0 ||
		    write_full(fd, &bundle, sizeof bundle) != 0 ||
		    write_full(fd, &ent, sizeof ent) != 0 ||
		    write_full(fd, entry, buf.n) != 0)
			return -1;
		return 0;
	}
	return send_map6_view(fd, slot, observer, sent_gen, have_base, sent_world, grid_sent);
}

/* The actions record is inside the snapshot payload. The ids follow,
 * then pad to 4 bytes. Two ids fill 4. Four ids fill 8.
 */
static int send_actions(struct bytebuf *out, const struct proto_map_chunk *image,
			uint64_t observer, const struct stitch_offers *offers)
{
	struct proto_view_actions actions;
	uint16_t ids[PROTO_VIEW_MAX_ACTIONS];
	uint32_t count = PROTO_VIEW_MAX_ACTIONS;
	size_t id_bytes;
	size_t pad;

	if (ruleset == NULL || ruleset->legal_actions == NULL ||
	    ruleset->legal_actions(image, observer, ids, &count) != 0 ||
	    count > PROTO_VIEW_MAX_ACTIONS)
		return -1;
	count = replace_verbs(ids, count, offers);
	memset(&actions, 0, sizeof actions);
	actions.count = count;
	if (buf_add(out, &actions, sizeof actions) != 0)
		return -1;
	if (count == 0)
		return 0;
	id_bytes = (size_t)count * sizeof(uint16_t);
	if (buf_add(out, ids, id_bytes) != 0)
		return -1;
	pad = (4u - (id_bytes % 4u)) % 4u;
	if (pad != 0) {
		unsigned char zeros[4] = {0};

		if (buf_add(out, zeros, pad) != 0)
			return -1;
	}
	return 0;
}

/* Legal ids come from the actor's leaf. An unknown actor uses the
 * first present leaf so a test ruleset still runs. ruleset6 is not
 * called on a short image. Harvest, deposit, withdraw, and pickup
 * are replaced from the stitched window when that copy succeeds.
 * A cardinal missing from that list is still legal when the step
 * leaves the actor's leaf and the destination cell can take a body.
 */
static int cardinal_step(uint16_t action_id, int32_t *dx, int32_t *dy)
{
	if (action_id == (uint16_t)PROTO_ACTION_W) {
		*dx = 0;
		*dy = 1;
		return 1;
	}
	if (action_id == (uint16_t)PROTO_ACTION_A) {
		*dx = -1;
		*dy = 0;
		return 1;
	}
	if (action_id == (uint16_t)PROTO_ACTION_S) {
		*dx = 0;
		*dy = -1;
		return 1;
	}
	if (action_id == (uint16_t)PROTO_ACTION_D) {
		*dx = 1;
		*dy = 0;
		return 1;
	}
	return 0;
}

static int action_is_legal(uint64_t observer, uint16_t action_id)
{
	uint16_t ids[PROTO_VIEW_MAX_ACTIONS];
	uint32_t count = PROTO_VIEW_MAX_ACTIONS;
	uint32_t i;
	uint32_t leaf = 0;
	unsigned char *image = NULL;
	size_t image_n = 0;
	const struct proto_scaffold_mem_hdr *hdr;
	const struct proto_map6_chunk *m6;
	int32_t wx = 0;
	int32_t wy = 0;
	int32_t dx = 0;
	int32_t dy = 0;
	int found = 0;
	int have = 0;
	int placed = 0;
	int caste = 0;
	int paused_map = 0;

	if (scaffold_base == NULL || ruleset == NULL || ruleset->legal_actions == NULL)
		return 0;
	if (scaffold_find_actor(scaffold_base, scaffold_bytes, observer, 1, &leaf, &wx, &wy) == 0) {
		have = 1;
		placed = 1;
		caste = 1;
	} else if (scaffold_find_actor(scaffold_base, scaffold_bytes, observer, 0, &leaf, &wx,
				       &wy) == 0) {
		have = 1;
		placed = 1;
	} else if (scaffold_hdr(scaffold_base, scaffold_bytes, &hdr) == 0) {
		for (i = 0; i < hdr->leaf_count; i++) {
			uint32_t present = 0;

			if (scaffold_leaf_meta(scaffold_base, scaffold_bytes, i, NULL, &present,
					       NULL) != 0 ||
			    present != 1u)
				continue;
			leaf = i;
			have = 1;
			break;
		}
	}
	if (!have)
		return 0;
	if (scaffold_copy_leaf(scaffold_base, scaffold_bytes, leaf, 1, &image, &image_n) != 0 &&
	    scaffold_copy_leaf(scaffold_base, scaffold_bytes, leaf, 0, &image, &image_n) != 0)
		return 0;
	m6 = (const struct proto_map6_chunk *)image;
	if (image_n < proto_map6_image_bytes(m6->cell_count) && ruleset->name != NULL &&
	    strcmp(ruleset->name, "ruleset6") == 0) {
		free(image);
		return 0;
	}
	if (ruleset->legal_actions((const struct proto_map_chunk *)image, observer, ids, &count) !=
		    0 ||
	    count > PROTO_VIEW_MAX_ACTIONS) {
		free(image);
		return 0;
	}
	if (placed) {
		struct stitch_offers offers;

		if (offers_at(observer, caste, wx, wy, &offers) == 0)
			count = replace_verbs(ids, count, &offers);
	}
	for (i = 0; i < count; i++) {
		if (ids[i] == action_id) {
			found = 1;
			break;
		}
	}
	paused_map = (m6->flags & (uint32_t)PROTO_MAP_PAUSED) != 0;
	free(image);
	if (paused_map)
		return found;
	if (found || !placed || !cardinal_step(action_id, &dx, &dy))
		return found;
	return scaffold_cross_enterable(scaffold_base, scaffold_bytes, wx, wy, dx, dy, leaf);
}

static int send_reject(int fd, uint16_t reason, uint32_t action_id,
		       const struct proto_action *cmd)
{
	struct proto_view_rejection body;

	proto_view_reject_echo(&body, reason, action_id, cmd);
	return send_view(fd, PROTO_VIEW_REJECT, &body, (uint32_t)sizeof body);
}

/* ENTER and LEAVE are posted by this process. A second client
 * command is busy. A leave is not.
 */
static int flight_checked(uint16_t action_id)
{
	return action_id != (uint16_t)PROTO_ACTION_ENTER &&
	       action_id != (uint16_t)PROTO_ACTION_LEAVE;
}

static int ring_holds_actor(const struct proto_action_queue *queue, uint64_t actor_id)
{
	uint32_t n = queue->write_index - queue->read_index;
	uint32_t i;

	for (i = 0; i < n && i < PROTO_QUEUE_CAP; i++) {
		const struct proto_action *slot =
			&queue->slot[(queue->read_index + i) % PROTO_QUEUE_CAP];

		if (slot->actor_id == actor_id)
			return 1;
	}
	return 0;
}

/* A free annex is one no still-queued capability of this session
 * names in reserved1. Annex indexes are per session. A shared leaf
 * queue is not scanned: another session reuses the same indexes.
 */
static int annex_named(uint32_t session, uint32_t index)
{
	uint32_t i;

	for (i = 0; i < COMM_POST_CAP; i++) {
		const struct comm_post *post = &comm_posts[session][i];

		if (!post->live)
			continue;
		if (post->action.action_id == (uint16_t)PROTO_ACTION_CAPABILITY &&
		    post->action.reserved1 == index)
			return 1;
	}
	return 0;
}

static int annex_pick(uint32_t session)
{
	uint32_t i;

	for (i = 0; i < PROTO_ACTOR_CAP; i++) {
		if (!annex_named(session, i))
			return (int)i;
	}
	return -1;
}

static void queue_note_occ(struct proto_action_queue *queue, uint32_t occ)
{
	uint32_t prev = atomic_load_explicit((_Atomic uint32_t *)&queue->max_occupancy,
					     memory_order_relaxed);

	if (occ > prev)
		atomic_store_explicit((_Atomic uint32_t *)&queue->max_occupancy, occ,
				      memory_order_relaxed);
}

static int post_space(uint32_t session)
{
	uint32_t i;

	for (i = 0; i < COMM_POST_CAP; i++) {
		if (!comm_posts[session][i].live)
			return 1;
	}
	return 0;
}

static int post_remember(uint32_t session, uint32_t leaf, uint32_t seq, uint32_t leaf_sequence,
			 uint64_t actor, int caste, const struct proto_action *slot)
{
	uint32_t i;

	for (i = 0; i < COMM_POST_CAP; i++) {
		struct comm_post *post = &comm_posts[session][i];

		if (post->live)
			continue;
		post->live = 1;
		post->leaf = leaf;
		post->seq = seq;
		post->leaf_sequence = leaf_sequence;
		post->actor_id = actor;
		post->caste = caste;
		post->resubmits = 0;
		post->action = *slot;
		return 0;
	}
	return -1;
}

static void post_clear(uint32_t session, uint32_t seq)
{
	uint32_t i;

	for (i = 0; i < COMM_POST_CAP; i++) {
		if (!comm_posts[session][i].live || comm_posts[session][i].seq != seq)
			continue;
		comm_posts[session][i].live = 0;
		return;
	}
}

/* The next login reuses this session index. A post left live
 * makes CLAIM fail, and that failure is logged as caste.
 */
static void post_session_clear(uint32_t session)
{
	if (session >= PROTO_CONTROL_REGION_SESSION_CAP)
		return;
	memset(comm_posts[session], 0, sizeof comm_posts[session]);
	memset(hidden_seq[session], 0, sizeof hidden_seq[session]);
	hidden_n[session] = 0;
}

static struct comm_post *post_find(uint32_t session, uint32_t seq)
{
	uint32_t i;

	for (i = 0; i < COMM_POST_CAP; i++) {
		if (comm_posts[session][i].live && comm_posts[session][i].seq == seq)
			return &comm_posts[session][i];
	}
	return NULL;
}

static void hide_seq(uint32_t session, uint32_t seq)
{
	unsigned n = hidden_n[session];

	if (n >= COMM_POST_CAP) {
		memmove(&hidden_seq[session][0], &hidden_seq[session][1],
			(COMM_POST_CAP - 1u) * sizeof hidden_seq[0][0]);
		n = COMM_POST_CAP - 1u;
	}
	hidden_seq[session][n] = seq;
	hidden_n[session] = n + 1u;
}

/* Published leaf, or 0 when the actor has no cell yet. ENTER, CLAIM,
 * and LEAVE land on leaf 0 until a body is published.
 */
static uint32_t actor_leaf(uint64_t actor_id, int caste)
{
	uint32_t leaf = 0;

	if (scaffold_base == NULL || actor_id == 0)
		return 0;
	if (scaffold_find_actor(scaffold_base, scaffold_bytes, actor_id, caste, &leaf, NULL,
				NULL) != 0)
		return 0;
	return leaf;
}

/* Caller does not hold a leaf mutex. Session mu may be held.
 * Lock order is session mu, then one leaf mu.
 */
static int actor_queued(uint64_t actor_id)
{
	uint32_t i;
	uint32_t n;

	if (queue_slab == NULL || actor_id == 0)
		return 0;
	n = queue_slab->leaf_count;
	if (n > PROTO_SCAFFOLD_LEAVES)
		n = PROTO_SCAFFOLD_LEAVES;
	for (i = 0; i < n; i++) {
		struct proto_leaf_queue *lq = &queue_slab->leaf[i];

		if (pthread_mutex_lock(&lq->mu) != 0)
			return 1;
		if (ring_holds_actor(&lq->queue, actor_id)) {
			pthread_mutex_unlock(&lq->mu);
			return 1;
		}
		pthread_mutex_unlock(&lq->mu);
	}
	return 0;
}

static void wake_owner(uint32_t leaf)
{
	uint32_t owner = 0;

	if (queue_slab == NULL || scaffold_base == NULL)
		return;
	if (scaffold_leaf_meta(scaffold_base, scaffold_bytes, leaf, NULL, NULL, &owner) != 0)
		return;
	if (owner >= queue_slab->worker_count || owner >= PROTO_SCAFFOLD_WORKERS)
		return;
	if (pthread_mutex_lock(&queue_slab->wake[owner].mu) != 0)
		return;
	pthread_cond_signal(&queue_slab->wake[owner].cv);
	pthread_mutex_unlock(&queue_slab->wake[owner].mu);
}

static int leaf_drop(uint32_t leaf, int note_full)
{
	struct proto_leaf_queue *lq;

	if (queue_slab == NULL || leaf >= queue_slab->leaf_count || leaf >= PROTO_SCAFFOLD_LEAVES)
		return -1;
	lq = &queue_slab->leaf[leaf];
	if (pthread_mutex_lock(&lq->mu) != 0)
		return -1;
	if (note_full)
		queue_note_occ(&lq->queue, PROTO_QUEUE_CAP);
	lq->queue.dropped++;
	pthread_mutex_unlock(&lq->mu);
	return 1;
}

/* Living unit minds this session may command. session_id is the
 * latest. The first PROTO_ACTOR_CAP slots remember the set.
 * write_index stays 0, so these are not commands. Simulation
 * find_session reads them to open the capability annex.
 * Caller holds session->mu.
 */
static void session_note_actor(struct proto_control_session *session, uint64_t actor)
{
	uint32_t i;
	int free_i = -1;

	if (session == NULL || actor == 0)
		return;
	session->queue.session_id = actor;
	for (i = 0; i < PROTO_ACTOR_CAP; i++) {
		if (session->queue.slot[i].actor_id == actor)
			return;
		if (session->queue.slot[i].actor_id == 0 && free_i < 0)
			free_i = (int)i;
	}
	if (free_i < 0)
		return;
	session->queue.slot[free_i].actor_id = actor;
	session->queue.slot[free_i].action_id = 0;
}

static void session_forget_actor(struct proto_control_session *session, uint64_t actor)
{
	uint32_t i;
	uint64_t keep = 0;

	if (session == NULL || actor == 0)
		return;
	for (i = 0; i < PROTO_ACTOR_CAP; i++) {
		if (session->queue.slot[i].actor_id == actor) {
			session->queue.slot[i].actor_id = 0;
			continue;
		}
		if (session->queue.slot[i].actor_id != 0)
			keep = session->queue.slot[i].actor_id;
	}
	if (session->queue.session_id == actor)
		session->queue.session_id = keep;
}

static void session_clear_actors(struct proto_control_session *session)
{
	uint32_t i;

	if (session == NULL)
		return;
	for (i = 0; i < PROTO_ACTOR_CAP; i++)
		session->queue.slot[i].actor_id = 0;
	session->queue.session_id = 0;
}

static void session_lock_note(uint32_t session_index, uint64_t actor)
{
	struct proto_control_session *session;

	if (control_region == NULL || session_index >= PROTO_CONTROL_REGION_SESSION_CAP ||
	    actor == 0)
		return;
	session = &control_region->session[session_index];
	if (pthread_mutex_lock(&session->mu) != 0)
		return;
	session_note_actor(session, actor);
	pthread_mutex_unlock(&session->mu);
}

static void session_lock_forget(uint32_t session_index, uint64_t actor)
{
	struct proto_control_session *session;

	if (control_region == NULL || session_index >= PROTO_CONTROL_REGION_SESSION_CAP ||
	    actor == 0)
		return;
	session = &control_region->session[session_index];
	if (pthread_mutex_lock(&session->mu) != 0)
		return;
	session_forget_actor(session, actor);
	pthread_mutex_unlock(&session->mu);
}

static void session_lock_clear(uint32_t session_index)
{
	struct proto_control_session *session;

	if (control_region == NULL || session_index >= PROTO_CONTROL_REGION_SESSION_CAP)
		return;
	session = &control_region->session[session_index];
	if (pthread_mutex_lock(&session->mu) != 0)
		return;
	session_clear_actors(session);
	pthread_mutex_unlock(&session->mu);
}

/* Caller holds session->mu. Wakes the leaf owner after leaf[i].mu
 * is released. Does not signal work_pending or session->data.
 * 0 queued. 1 the ring or the post table is full and dropped was
 * incremented. 2 that actor already has a command in some leaf ring.
 * -1 the capability bytes are bad or a lock could not be taken.
 * The annex is written before write_index moves.
 */
static int enqueue_locked(struct proto_control_session *session, uint32_t session_index,
			  const struct proto_action *in, uint64_t actor_id, int caste,
			  const struct proto_enter *enter, const uint8_t *cap, uint32_t cap_n,
			  int resubmit, uint32_t *seq_out)
{
	struct proto_leaf_queue *lq;
	struct proto_action_queue *queue;
	struct proto_action slot;
	uint32_t leaf;
	uint32_t used;
	uint32_t seq;
	uint32_t kept_owner = 0;
	uint32_t leaf_sequence = 0;
	int annex = -1;

	if (queue_slab == NULL || session == NULL ||
	    session_index >= PROTO_CONTROL_REGION_SESSION_CAP)
		return -1;
	slot = *in;
	slot.actor_id = actor_id;
	if (!resubmit) {
		if (in->action_id == (uint16_t)PROTO_ACTION_SPAWNUNIT ||
		    in->action_id == (uint16_t)PROTO_ACTION_CLAIM)
			kept_owner = in->reserved1;
		slot.reserved1 = 0;
		if (slot.action_id == (uint16_t)PROTO_ACTION_SPAWNUNIT ||
		    slot.action_id == (uint16_t)PROTO_ACTION_CLAIM)
			slot.reserved1 = kept_owner;
	}
	if (!resubmit && slot.action_id == (uint16_t)PROTO_ACTION_CAPABILITY) {
		if (!proto_capability_bytes_ok(cap, cap_n))
			return -1;
		annex = annex_pick(session_index);
		if (annex < 0) {
			leaf = actor_leaf(actor_id, caste);
			return leaf_drop(leaf, 0);
		}
		slot.reserved1 = (uint32_t)annex;
		session_note_actor(session, actor_id);
	}
	leaf = actor_leaf(actor_id, caste);
	/* spawn_len 0 is admitted on leaf 0, including a world
	 * suggestion. Simulation redirects an empty enter onto
	 * SIM_SPAWN_LEAF, which is also 0, and a suggestion onto
	 * the leaf that holds that world cell. A local spawn
	 * string stays on the published leaf.
	 */
	if (slot.action_id == (uint16_t)PROTO_ACTION_ENTER &&
	    (enter == NULL || enter->spawn_len == 0))
		leaf = 0;
	if (leaf >= queue_slab->leaf_count || leaf >= PROTO_SCAFFOLD_LEAVES)
		return -1;
	if (flight_checked(slot.action_id) && actor_id != 0 && actor_queued(actor_id))
		return 2;
	if (!post_space(session_index))
		return leaf_drop(leaf, 0);
	if (scaffold_leaf_meta(scaffold_base, scaffold_bytes, leaf, &leaf_sequence, NULL, NULL) !=
	    0)
		leaf_sequence = 0;
	lq = &queue_slab->leaf[leaf];
	if (pthread_mutex_lock(&lq->mu) != 0)
		return -1;
	queue = &lq->queue;
	used = queue->write_index - queue->read_index;
	if (used >= PROTO_QUEUE_CAP) {
		queue_note_occ(queue, PROTO_QUEUE_CAP);
		queue->dropped++;
		pthread_mutex_unlock(&lq->mu);
		return 1;
	}
	if (flight_checked(slot.action_id) && actor_id != 0 &&
	    ring_holds_actor(queue, actor_id)) {
		pthread_mutex_unlock(&lq->mu);
		return 2;
	}
	if (!post_space(session_index)) {
		queue->dropped++;
		pthread_mutex_unlock(&lq->mu);
		return 1;
	}
	seq = queue->write_index + 1u;
	slot.seq = seq;
	if (!resubmit && enter != NULL && slot.action_id == (uint16_t)PROTO_ACTION_ENTER)
		session->enter = *enter;
	if (!resubmit && annex >= 0) {
		struct proto_capability *dst = &session->capability[annex];

		memset(dst, 0, sizeof *dst);
		dst->nbytes = cap_n;
		memcpy(dst->bytes, cap, cap_n);
	}
	if (post_remember(session_index, leaf, seq, leaf_sequence, actor_id, caste, &slot) != 0) {
		queue->dropped++;
		pthread_mutex_unlock(&lq->mu);
		return 1;
	}
	/* session_id on the leaf queue is the control-region session
	 * that holds the ENTER annex, the capability annex, and the
	 * scan text. actor_id stays on the slot. reserved1 stays the
	 * annex index, or the owner account for SPAWNUNIT and CLAIM.
	 * A worker copies session_id with the slot under leaf[i].mu.
	 * A completed crossing records PROTO_RESULT_OK on the leaf the
	 * body left. That result is not resent. A command that reached
	 * a leaf the actor has already left, with no PROTO_RESULT_OK,
	 * is resent on the leaf the published cell names after that
	 * leaf publishes (sequence advances and is even). The resend
	 * is not shown to the client.
	 */
	queue->slot[queue->write_index % PROTO_QUEUE_CAP] = slot;
	queue_note_occ(queue, used + 1u);
	queue->write_index = seq;
	queue->session_id = session_index;
	pthread_mutex_unlock(&lq->mu);
	wake_owner(leaf);
	if (seq_out != NULL)
		*seq_out = seq;
	return 0;
}

/* 0 queued. 1 the queue is full and dropped was incremented. 2 the
 * actor is busy. -1 the lock could not be taken or the bytes are
 * bad. The caller sends no success record. actor_id is the
 * authenticated account, except an admitted unit command and a
 * caste capability, which use that unit actor id. caste 1 searches
 * unit actor ids. reserved1 stays 0 except SPAWNUNIT and CLAIM,
 * which carry the owner agent account, and CAPABILITY, which carries
 * the annex index. resubmit keeps reserved1 and does not rewrite an
 * annex. The leaf owner is woken after the session mutex is still
 * held and the leaf mutex has been released.
 */
static int enqueue_command(uint32_t session_index, const struct proto_action *in,
			   uint64_t actor_id, int caste, const struct proto_enter *enter,
			   const uint8_t *cap, uint32_t cap_n, int resubmit, uint32_t *seq_out)
{
	struct proto_control_session *session;
	int queued;

	if (control_region == NULL || session_index >= PROTO_CONTROL_REGION_SESSION_CAP)
		return -1;
	session = &control_region->session[session_index];
	if (pthread_mutex_lock(&session->mu) != 0)
		return -1;
	queued = enqueue_locked(session, session_index, in, actor_id, caste, enter, cap, cap_n,
				resubmit, seq_out);
	pthread_mutex_unlock(&session->mu);
	return queued;
}

/* One claim for this caste. actor_id is the agent account, so the
 * command does not take a unit's in-flight slot. Login does not wait.
 */
static int post_claim(uint32_t session, uint32_t caste_id, uint64_t account)
{
	struct proto_action cmd;
	uint32_t seq = 0;

	if (caste_id == 0 || account < PROTO_AGENT_ACTOR_BASE ||
	    account >= PROTO_PLAYER_OBJECT_BASE || account > 0xffffffffull)
		return -1;
	memset(&cmd, 0, sizeof cmd);
	cmd.action_id = (uint16_t)PROTO_ACTION_CLAIM;
	cmd.target_id = caste_id;
	cmd.reserved1 = (uint32_t)account;
	if (enqueue_command(session, &cmd, account, 0, NULL, NULL, 0, 0, &seq) != 0)
		return -1;
	return 0;
}

static int finish_registration(int slot, uint32_t caste_id, uint64_t account)
{
	if (store_registration(slot, caste_id, account) != 0)
		return -1;
	if (caste_id != 0 && post_claim((uint32_t)slot, caste_id, account) != 0)
		return -1;
	return 0;
}

static int chat_pad_clear(const char *field, uint8_t n, size_t cap)
{
	size_t i;

	if (n > cap)
		return 0;
	for (i = n; i < cap; i++) {
		if (field[i] != '\0')
			return 0;
	}
	return 1;
}

/* text_len matches the byte count. Counted text bytes are printable
 * ASCII. name and target_name use the profile shape. Team and world
 * leave the whisper fields empty. Whisper names a display name.
 */
static int chat_ok(const unsigned char *raw, uint32_t nbytes)
{
	struct proto_chat chat;
	uint16_t i;

	if (raw == NULL || nbytes < sizeof chat || nbytes > sizeof chat + PROTO_CHAT_MAX)
		return 0;
	memcpy(&chat, raw, sizeof chat);
	if (chat.reserved1 != 0 || chat.reserved2 != 0)
		return 0;
	for (i = 0; i < sizeof chat.reserved0; i++) {
		if (chat.reserved0[i] != 0)
			return 0;
	}
	if (chat.name_len > PROTO_USERNAME_MAX || chat.target_len > PROTO_USERNAME_MAX)
		return 0;
	if (!chat_pad_clear(chat.name, chat.name_len, sizeof chat.name) ||
	    !chat_pad_clear(chat.target_name, chat.target_len, sizeof chat.target_name))
		return 0;
	if (chat.name_len > 0 && !name_ok(chat.name, chat.name_len))
		return 0;
	if (chat.scope != PROTO_CHAT_TEAM && chat.scope != PROTO_CHAT_WORLD &&
	    chat.scope != PROTO_CHAT_WHISPER)
		return 0;
	if (chat.scope == PROTO_CHAT_WHISPER) {
		if (chat.target_len == 0 || !name_ok(chat.target_name, chat.target_len))
			return 0;
	} else if (chat.target != 0 || chat.target_len != 0)
		return 0;
	if (chat.text_len == 0 || (uint32_t)sizeof chat + (uint32_t)chat.text_len != nbytes)
		return 0;
	for (i = 0; i < chat.text_len; i++) {
		uint8_t c = raw[sizeof chat + i];

		if (c < 0x20u || c > 0x7eu)
			return 0;
	}
	return 1;
}

/* 0 and *account set when one connected player has this display name. */
static int chat_player(const char *name, uint8_t name_len, uint64_t *account)
{
	uint32_t i;
	int found = 0;
	uint64_t id = 0;

	if (name == NULL || account == NULL || name_len == 0)
		return -1;
	pthread_mutex_lock(&conn_mu);
	for (i = 0; i < PROTO_CONTROL_REGION_SESSION_CAP; i++) {
		if (!conns[i].on || conns[i].login_type != 1u)
			continue;
		if (strlen(conns[i].display_name) != name_len)
			continue;
		if (memcmp(conns[i].display_name, name, name_len) != 0)
			continue;
		found++;
		id = conns[i].login_id;
	}
	pthread_mutex_unlock(&conn_mu);
	if (found != 1)
		return -1;
	*account = id;
	return 0;
}

/* The authenticated label replaces whatever the client wrote. */
static void chat_stamp(uint32_t session, struct proto_chat *chat)
{
	size_t n;

	if (chat == NULL || session >= PROTO_CONTROL_REGION_SESSION_CAP)
		return;
	pthread_mutex_lock(&conn_mu);
	n = strlen(conns[session].display_name);
	if (conns[session].on && n > 0 && n <= PROTO_USERNAME_MAX) {
		memset(chat->name, 0, sizeof chat->name);
		memcpy(chat->name, conns[session].display_name, n);
		chat->name_len = (uint8_t)n;
	}
	pthread_mutex_unlock(&conn_mu);
}

/* Write every returned chat record waiting for this session.
 * A record that does not fit ends the connection.
 */
static int flush_chat(int fd, uint32_t slot)
{
	unsigned char buf[sizeof(struct proto_chat) + PROTO_CHAT_MAX];

	for (;;) {
		uint32_t n = 0;
		int rc = bus_take_chat(slot, buf, sizeof buf, &n);

		if (rc == 0)
			return 0;
		if (rc < 0)
			return -1;
		if (send_view(fd, (uint16_t)PROTO_VIEW_CHAT, buf, n) != 0)
			return -1;
	}
}

/* One ring payload minus the slot header and the address header. */
#define COMM_ENVELOPE_MAX                                                                      \
	((uint32_t)(PROTO_MSG_SLOT - sizeof(struct proto_msg_slot) -                               \
		    sizeof(struct proto_msg_chat_dest)))

static int discard_bytes(int fd, uint32_t n)
{
	unsigned char buf[4096];

	while (n > 0) {
		uint32_t chunk = n > (uint32_t)sizeof buf ? (uint32_t)sizeof buf : n;

		if (read_full(fd, buf, chunk) != 0)
			return -1;
		n -= chunk;
	}
	return 0;
}

static int desire_still_live(uint32_t slot, const unsigned char *buf, uint32_t n)
{
	struct proto_desire_view view;

	if (!proto_desire_open(buf, n, &view) || view.to_actor_id == 0)
		return 0;
	return admitted_actor((int)slot, view.to_actor_id);
}

static int inspect_still_live(uint32_t slot, const unsigned char *buf, uint32_t n)
{
	struct proto_inspect_view view;
	int live = 0;

	if (!proto_inspect_open(buf, n, &view) || view.to_account == 0)
		return 0;
	pthread_mutex_lock(&conn_mu);
	if (slot < PROTO_CONTROL_REGION_SESSION_CAP && conns[slot].on &&
	    conns[slot].login_type == 1u && conns[slot].login_id == view.to_account)
		live = 1;
	pthread_mutex_unlock(&conn_mu);
	return live;
}

static int request_still_live(uint32_t slot, const unsigned char *buf, uint32_t n)
{
	uint64_t from_account;
	uint64_t actor_id;

	if (!proto_inspect_request_ok(buf, n) ||
	    !proto_inspect_request_ids(buf, n, &from_account, &actor_id) || actor_id == 0)
		return 0;
	(void)from_account;
	return admitted_actor((int)slot, actor_id);
}

/* A body or account that left after the pull is dropped here.
 * That drop is local and writes no log row.
 */
static int flush_envelopes(int fd, uint32_t slot)
{
	unsigned char *buf = malloc(COMM_ENVELOPE_MAX);

	if (buf == NULL)
		return 0;
	for (;;) {
		uint32_t n = 0;
		int rc = bus_take_desire(slot, buf, COMM_ENVELOPE_MAX, &n);

		if (rc == 0)
			break;
		if (rc < 0)
			continue;
		if (!desire_still_live(slot, buf, n))
			continue;
		if (send_view(fd, (uint16_t)PROTO_VIEW_DESIRE, buf, n) != 0) {
			free(buf);
			return -1;
		}
	}
	for (;;) {
		uint32_t n = 0;
		int rc = bus_take_inspect(slot, buf, COMM_ENVELOPE_MAX, &n);

		if (rc == 0)
			break;
		if (rc < 0)
			continue;
		if (!inspect_still_live(slot, buf, n))
			continue;
		if (send_view(fd, (uint16_t)PROTO_VIEW_INSPECT, buf, n) != 0) {
			free(buf);
			return -1;
		}
	}
	for (;;) {
		uint32_t n = 0;
		int rc = bus_take_inspect_request(slot, buf, COMM_ENVELOPE_MAX, &n);

		if (rc == 0)
			break;
		if (rc < 0)
			continue;
		if (!request_still_live(slot, buf, n))
			continue;
		if (send_view(fd, (uint16_t)PROTO_VIEW_INSPECT_REQUEST, buf, n) != 0) {
			free(buf);
			return -1;
		}
	}
	free(buf);
	return 0;
}

/* Dest 0/0 is still posted. Message logs that as unreachable.
 * The public record is not rewritten.
 */
static void post_envelope(uint32_t session, uint16_t type, const void *raw, uint32_t nbytes)
{
	struct proto_msg_chat_dest dest;
	unsigned char *buf;
	uint32_t length;
	uint32_t login_type = 0;
	uint64_t login_id = 0;
	uint32_t msg_type;

	memset(&dest, 0, sizeof dest);
	if (type == (uint16_t)PROTO_VIEW_DESIRE) {
		struct proto_desire_view view;

		msg_type = PROTO_MSG_TYPE_DESIRE;
		if (proto_desire_open(raw, nbytes, &view) && view.to_actor_id != 0 &&
		    bus_actor_dest(view.to_actor_id, &login_type, &login_id)) {
			dest.dest_type = login_type;
			dest.dest_id = login_id;
		}
	} else if (type == (uint16_t)PROTO_VIEW_INSPECT_REQUEST) {
		uint64_t from_account = 0;
		uint64_t actor_id = 0;

		msg_type = PROTO_MSG_TYPE_INSPECT_REQUEST;
		if (proto_inspect_request_ids(raw, nbytes, &from_account, &actor_id) &&
		    actor_id != 0 && bus_actor_dest(actor_id, &login_type, &login_id)) {
			dest.dest_type = login_type;
			dest.dest_id = login_id;
		}
		(void)from_account;
	} else if (type == (uint16_t)PROTO_VIEW_INSPECT) {
		struct proto_inspect_view view;

		msg_type = PROTO_MSG_TYPE_INSPECT;
		if (proto_inspect_open(raw, nbytes, &view) && view.to_account != 0 &&
		    bus_account_dest(view.to_account, &login_type, &login_id)) {
			dest.dest_type = login_type;
			dest.dest_id = login_id;
		}
	} else {
		return;
	}
	length = (uint32_t)sizeof dest + nbytes;
	buf = malloc(length == 0 ? 1u : length);
	if (buf == NULL)
		return;
	memcpy(buf, &dest, sizeof dest);
	if (nbytes != 0)
		memcpy(buf + sizeof dest, raw, nbytes);
	bus_post_record(session, msg_type, buf, length);
	free(buf);
}

static void note_refused(int fd, const char *why, uint64_t account);

/* A bad desire or inspect is consumed and the socket stays up.
 * A short read is a dead socket. A length above COMM_ENVELOPE_MAX
 * closes the socket and is not drained. A legal length that cannot
 * be allocated is still drained. The wrong direction is not posted.
 */
static int take_envelope(int fd, uint32_t session, uint16_t type, uint32_t nbytes)
{
	unsigned char *raw;
	int player = 0;
	int post = 0;

	if (nbytes > COMM_ENVELOPE_MAX) {
		uint64_t account = 0;

		pthread_mutex_lock(&conn_mu);
		if (session < PROTO_CONTROL_REGION_SESSION_CAP && conns[session].on)
			account = conns[session].user_id;
		pthread_mutex_unlock(&conn_mu);
		note_refused(fd, "bad size", account);
		return -1;
	}
	raw = malloc(nbytes == 0 ? 1u : nbytes);
	if (raw == NULL) {
		if (nbytes != 0 && discard_bytes(fd, nbytes) != 0)
			return -1;
		return TAKE_ENVELOPE;
	}
	if (nbytes != 0 && read_full(fd, raw, nbytes) != 0) {
		free(raw);
		return -1;
	}
	pthread_mutex_lock(&conn_mu);
	if (session < PROTO_CONTROL_REGION_SESSION_CAP && conns[session].on)
		player = !conns[session].agent;
	pthread_mutex_unlock(&conn_mu);
	if (type == (uint16_t)PROTO_VIEW_DESIRE && player && proto_desire_ok(raw, nbytes))
		post = 1;
	if (type == (uint16_t)PROTO_VIEW_INSPECT && !player && proto_inspect_ok(raw, nbytes))
		post = 1;
	if (type == (uint16_t)PROTO_VIEW_INSPECT_REQUEST && player &&
	    proto_inspect_request_ok(raw, nbytes))
		post = 1;
	if (post)
		post_envelope(session, type, raw, nbytes);
	free(raw);
	return TAKE_ENVELOPE;
}

/* TAKE_CLOSED: the client closed. TAKE_QUEUED: one slot was taken,
 * or at least one entry of a command bundle. TAKE_REFUSED:
 * NOT_ALLOWED or BUSY was sent and nothing was queued.
 * TAKE_HEARTBEAT: an empty activity frame. It is not queued.
 * TAKE_CHAT: one spoken line was posted. It is not queued.
 * -1 ends the connection. A bad frame or a full queue with nothing
 * queued does that after the rejection is written, when the write
 * succeeds. BUSY leaves the socket up.
 */
static int sender_is_master(int slot);

static void gm_copy_name(char *dst, size_t cap, const uint8_t *src, uint8_t len)
{
	if (cap == 0)
		return;
	if (len >= cap)
		len = (uint8_t)(cap - 1);
	memcpy(dst, src, len);
	dst[len] = '\0';
}

/* Status 4 synthesized here never reached the host, so the line has
 * no worker placement except slots, which names the worker itself.
 */
static void gm_local_reply(struct proto_gm_reply *out, const struct proto_gm_admin *req,
			   uint16_t status, const char *why)
{
	char text[256];
	char worker[32];
	char key[32];
	char script[32];
	char display[64];

	memset(out, 0, sizeof *out);
	memset(worker, 0, sizeof worker);
	memset(key, 0, sizeof key);
	memset(script, 0, sizeof script);
	memset(display, 0, sizeof display);
	gm_copy_name(worker, sizeof worker, req->worker, req->worker_len);
	gm_copy_name(key, sizeof key, req->key, req->key_len);
	gm_copy_name(script, sizeof script, req->script, req->script_len);
	if (req->op == (uint16_t)PROTO_GM_UNLOAD)
		snprintf(display, sizeof display, "%s-%u", script, req->ordinal);
	out->op = req->op;
	out->status = status;
	if (req->op == (uint16_t)PROTO_GM_SLOTS)
		snprintf(text, sizeof text, "slots %s status %u %s", worker, status, why);
	else if (req->op == (uint16_t)PROTO_GM_UNLOAD)
		snprintf(text, sizeof text, "unload %s %s status %u %s", key, display,
			 status, why);
	else
		snprintf(text, sizeof text, "load %s %s status %u %s", key, script,
			 status, why);
	out->text_len = (uint16_t)strlen(text);
	if (out->text_len > 0 && out->text_len <= PROTO_GM_TEXT_MAX)
		memcpy(out->text, text, out->text_len);
}

static int gm_exchange(const struct proto_gm_admin *req, struct proto_gm_reply *out)
{
	struct proto_frame frame;
	struct proto_frame got;
	struct timeval tv;
	int fd;

	if (!agent_control_on) {
		gm_local_reply(out, req, 4, "down");
		return 0;
	}
	fd = socket(AF_INET, SOCK_STREAM | SOCK_CLOEXEC, 0);
	if (fd < 0) {
		gm_local_reply(out, req, 4, "down");
		return 0;
	}
	if (connect(fd, (struct sockaddr *)&agent_control, sizeof agent_control) != 0) {
		close(fd);
		gm_local_reply(out, req, 4, "down");
		return 0;
	}
	tv.tv_sec = 35;
	tv.tv_usec = 0;
	if (setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof tv) != 0 ||
	    setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof tv) != 0) {
		close(fd);
		gm_local_reply(out, req, 4, "down");
		return 0;
	}
	memset(&frame, 0, sizeof frame);
	frame.magic = PROTO_VIEW_MAGIC;
	frame.version = (uint16_t)PROTO_LAYOUT_VERSION;
	frame.type = (uint16_t)PROTO_VIEW_GM;
	frame.nbytes = (uint32_t)sizeof *req;
	if (write_full(fd, &frame, sizeof frame) != 0 ||
	    write_full(fd, req, sizeof *req) != 0) {
		close(fd);
		gm_local_reply(out, req, 4, "down");
		return 0;
	}
	memset(&got, 0, sizeof got);
	memset(out, 0, sizeof *out);
	if (read_full(fd, &got, sizeof got) != 0 ||
	    got.magic != PROTO_VIEW_MAGIC ||
	    got.version != (uint16_t)PROTO_LAYOUT_VERSION ||
	    got.type != (uint16_t)PROTO_VIEW_GM_REPLY ||
	    got.reserved != 0 || got.nbytes != (uint32_t)sizeof *out ||
	    read_full(fd, out, sizeof *out) != 0 ||
	    out->reserved != 0 || out->text_len > PROTO_GM_TEXT_MAX) {
		int timed = errno == EAGAIN || errno == EWOULDBLOCK || errno == ETIMEDOUT;

		close(fd);
		gm_local_reply(out, req, 4, timed ? "timeout" : "down");
		return 0;
	}
	close(fd);
	return 0;
}

/* Header plus sixteen entries, each a command entry and a sexp. */
#define COMM_COMMANDS_MAX \
	((uint32_t)sizeof(struct proto_view_commands) + \
	 PROTO_ACTOR_CAP * ((uint32_t)sizeof(struct proto_view_command_entry) + \
			    PROTO_CAPABILITY_MAX))

static int wait_applied(uint32_t session_index, uint32_t *seq_io);

/* The frame header is already consumed. Every accepted entry is
 * queued under one session lock. Each one wakes its leaf owner.
 * A busy or unadmitted entry is rejected and the others still queue.
 * Every accepted post except the last is applied here. The caller
 * applies the last. A full table refuses the batch and leaves the
 * socket open.
 */
static int take_commands(int fd, uint32_t session, uint32_t nbytes, uint32_t *seq_out)
{
	struct proto_view_commands hdr;
	struct proto_action marker;
	uint8_t *raw;
	uint32_t off;
	uint32_t i;
	uint32_t accepted = 0;
	uint32_t last_seq = 0;
	int blocked = 0;
	enum { ROW_READY = 0, ROW_DENIED = 1, ROW_BUSY = 2, ROW_FULL = 3, ROW_BAD = 4 };
	struct {
		struct proto_action marker;
		const uint8_t *text;
		uint32_t text_n;
		uint32_t seq;
		int status;
	} row[PROTO_ACTOR_CAP];

	memset(&marker, 0, sizeof marker);
	marker.action_id = (uint16_t)PROTO_ACTION_CAPABILITY;
	if (nbytes < (uint32_t)sizeof hdr || nbytes > COMM_COMMANDS_MAX) {
		send_reject(fd, PROTO_VIEW_REJECT_BAD_FIELD, marker.action_id, &marker);
		return -1;
	}
	raw = malloc(nbytes);
	if (raw == NULL) {
		send_reject(fd, PROTO_VIEW_REJECT_BAD_FIELD, marker.action_id, &marker);
		return -1;
	}
	if (read_full(fd, raw, nbytes) != 0) {
		free(raw);
		send_reject(fd, PROTO_VIEW_REJECT_BAD_FIELD, marker.action_id, &marker);
		return -1;
	}
	memset(&hdr, 0, sizeof hdr);
	memcpy(&hdr, raw, sizeof hdr);
	if (hdr.reserved != 0 || hdr.count == 0 || hdr.count > PROTO_ACTOR_CAP) {
		free(raw);
		send_reject(fd, PROTO_VIEW_REJECT_BAD_FIELD, marker.action_id, &marker);
		return -1;
	}
	if (session >= PROTO_CONTROL_REGION_SESSION_CAP || !conns[session].agent ||
	    !conns[session].registered || conns[session].caste_id < 1) {
		free(raw);
		if (send_reject(fd, PROTO_VIEW_REJECT_NOT_ALLOWED, marker.action_id, &marker) != 0)
			return -1;
		return TAKE_REFUSED;
	}
	off = (uint32_t)sizeof hdr;
	memset(row, 0, sizeof row);
	for (i = 0; i < hdr.count; i++) {
		struct proto_view_command_entry entry;

		if (off + (uint32_t)sizeof entry > nbytes) {
			free(raw);
			send_reject(fd, PROTO_VIEW_REJECT_BAD_FIELD, marker.action_id, &marker);
			return -1;
		}
		memset(&entry, 0, sizeof entry);
		memcpy(&entry, raw + off, sizeof entry);
		off += (uint32_t)sizeof entry;
		if (entry.reserved != 0 ||
		    entry.header.magic != PROTO_CAPABILITY_ACTOR_MAGIC ||
		    entry.header.reserved != 0 ||
		    entry.nbytes == 0 || entry.nbytes > PROTO_CAPABILITY_MAX ||
		    off + entry.nbytes > nbytes ||
		    !proto_capability_bytes_ok(raw + off, entry.nbytes)) {
			free(raw);
			send_reject(fd, PROTO_VIEW_REJECT_BAD_FIELD, marker.action_id, &marker);
			return -1;
		}
		row[i].marker.action_id = (uint16_t)PROTO_ACTION_CAPABILITY;
		row[i].marker.actor_id = entry.header.actor_id;
		row[i].text = raw + off;
		row[i].text_n = entry.nbytes;
		off += entry.nbytes;
		if (entry.header.actor_id == 0 ||
		    !admitted_actor((int)session, entry.header.actor_id))
			row[i].status = ROW_DENIED;
	}
	if (off != nbytes) {
		free(raw);
		send_reject(fd, PROTO_VIEW_REJECT_BAD_FIELD, marker.action_id, &marker);
		return -1;
	}
	if (control_region == NULL) {
		free(raw);
		return -1;
	}
	{
		struct proto_control_session *sess = &control_region->session[session];

		if (pthread_mutex_lock(&sess->mu) != 0) {
			free(raw);
			return -1;
		}
		for (i = 0; i < hdr.count; i++) {
			uint32_t seq = 0;
			int rc;

			if (row[i].status != ROW_READY)
				continue;
			if (blocked) {
				row[i].status = ROW_FULL;
				continue;
			}
			rc = enqueue_locked(sess, session, &row[i].marker, row[i].marker.actor_id, 1,
					    NULL, row[i].text, row[i].text_n, 0, &seq);
			if (rc == 0) {
				accepted++;
				last_seq = seq;
				row[i].seq = seq;
			} else if (rc == 2)
				row[i].status = ROW_BUSY;
			else if (rc == 1) {
				row[i].status = ROW_FULL;
				blocked = 1;
			} else {
				row[i].status = ROW_BAD;
				blocked = 1;
			}
		}
		pthread_mutex_unlock(&sess->mu);
	}
	for (i = 0; i < hdr.count; i++) {
		uint16_t reason = 0;

		if (row[i].status == ROW_DENIED)
			reason = (uint16_t)PROTO_VIEW_REJECT_NOT_ALLOWED;
		else if (row[i].status == ROW_BUSY)
			reason = (uint16_t)PROTO_VIEW_REJECT_BUSY;
		else if (row[i].status == ROW_FULL)
			reason = (uint16_t)PROTO_VIEW_REJECT_QUEUE_FULL;
		else if (row[i].status == ROW_BAD)
			reason = (uint16_t)PROTO_VIEW_REJECT_BAD_FIELD;
		else
			continue;
		if (send_reject(fd, reason, row[i].marker.action_id, &row[i].marker) != 0) {
			free(raw);
			return -1;
		}
	}
	free(raw);
	if (accepted > 0) {
		for (i = 0; i < hdr.count; i++) {
			uint32_t one;

			if (row[i].status != ROW_READY || row[i].seq == 0 || row[i].seq == last_seq)
				continue;
			one = row[i].seq;
			if (wait_applied(session, &one) != 0)
				return -1;
		}
		if (seq_out != NULL)
			*seq_out = last_seq;
		return TAKE_QUEUED;
	}
	for (i = 0; i < hdr.count; i++) {
		if (row[i].status == ROW_BAD)
			return -1;
	}
	return TAKE_REFUSED;
}

static int take_command(int fd, uint32_t session, uint64_t actor, uint32_t *seq_out)
{
	struct proto_frame frame;
	struct proto_view_command cmd;
	int queued;

	memset(&frame, 0, sizeof frame);
	memset(&cmd, 0, sizeof cmd);
	{
		int rd = read_full(fd, &frame, sizeof frame);

		if (rd > 0)
			return TAKE_CLOSED;
		if (rd != 0)
			return -1;
	}
	if (frame.magic != PROTO_VIEW_MAGIC ||
	    frame.version != (uint16_t)PROTO_LAYOUT_VERSION ||
	    frame.reserved != 0) {
		send_reject(fd, PROTO_VIEW_REJECT_BAD_FIELD, 0, NULL);
		return -1;
	}
	if (frame.type == PROTO_VIEW_HEARTBEAT || frame.type == PROTO_VIEW_REQUEST_FULL) {
		if (frame.nbytes != 0) {
			send_reject(fd, PROTO_VIEW_REJECT_BAD_FIELD, 0, NULL);
			return -1;
		}
		if (frame.type == PROTO_VIEW_REQUEST_FULL && control_region != NULL)
			__atomic_store_n(&control_region->reserved1, 1u, __ATOMIC_RELEASE);
		return TAKE_HEARTBEAT;
	}
	if (frame.type == (uint16_t)PROTO_VIEW_DESIRE ||
	    frame.type == (uint16_t)PROTO_VIEW_INSPECT ||
	    frame.type == (uint16_t)PROTO_VIEW_INSPECT_REQUEST)
		return take_envelope(fd, session, frame.type, frame.nbytes);
	if (frame.type == (uint16_t)PROTO_VIEW_CHAT) {
		unsigned char raw[sizeof(struct proto_chat) + PROTO_CHAT_MAX];

		if (frame.nbytes < sizeof(struct proto_chat) ||
		    frame.nbytes > sizeof raw ||
		    read_full(fd, raw, frame.nbytes) != 0 ||
		    !chat_ok(raw, frame.nbytes)) {
			send_reject(fd, PROTO_VIEW_REJECT_BAD_FIELD, 0, NULL);
			return -1;
		}
		{
			struct proto_chat chat;

			memcpy(&chat, raw, sizeof chat);
			if (chat.scope == PROTO_CHAT_WHISPER) {
				uint64_t account = 0;

				if (chat_player(chat.target_name, chat.target_len, &account) != 0)
					return TAKE_CHAT;
				chat.target = account;
			}
			chat_stamp(session, &chat);
			memcpy(raw, &chat, sizeof chat);
		}
		(void)actor;
		bus_post_chat(session, raw, frame.nbytes);
		return TAKE_CHAT;
	}
	if (frame.type == PROTO_VIEW_GM) {
		struct proto_gm_admin body;
		struct proto_gm_reply reply;

		memset(&body, 0, sizeof body);
		memset(&reply, 0, sizeof reply);
		if (frame.nbytes != sizeof body ||
		    read_full(fd, &body, sizeof body) != 0 ||
		    !proto_gm_admin_ok(&body)) {
			send_reject(fd, PROTO_VIEW_REJECT_BAD_FIELD, 0, NULL);
			return -1;
		}
		if (!sender_is_master((int)session)) {
			if (send_reject(fd, PROTO_VIEW_REJECT_NOT_ALLOWED, 0, NULL) != 0)
				return -1;
			return TAKE_REFUSED;
		}
		gm_exchange(&body, &reply);
		if (send_view(fd, (uint16_t)PROTO_VIEW_GM_REPLY, &reply,
			      (uint32_t)sizeof reply) != 0)
			return -1;
		return TAKE_GM;
	}
	if (frame.type == PROTO_VIEW_COMMANDS)
		return take_commands(fd, session, frame.nbytes, seq_out);
	if (frame.type == PROTO_VIEW_CAPABILITY) {
		uint8_t raw[PROTO_CAPABILITY_ACTOR_HEADER + PROTO_CAPABILITY_MAX];
		struct proto_action marker;
		const uint8_t *text;
		uint32_t text_n;
		int caste = (uint32_t)session < PROTO_CONTROL_REGION_SESSION_CAP &&
			    conns[session].agent && conns[session].registered &&
			    conns[session].caste_id >= 1;
		uint32_t max_n = caste ? PROTO_CAPABILITY_ACTOR_HEADER + PROTO_CAPABILITY_MAX
				       : PROTO_CAPABILITY_MAX;

		memset(&marker, 0, sizeof marker);
		marker.action_id = (uint16_t)PROTO_ACTION_CAPABILITY;
		if (frame.nbytes == 0 || frame.nbytes > max_n ||
		    (caste && frame.nbytes < PROTO_CAPABILITY_ACTOR_HEADER)) {
			send_reject(fd, PROTO_VIEW_REJECT_BAD_FIELD, marker.action_id, &marker);
			return -1;
		}
		if (read_full(fd, raw, frame.nbytes) != 0) {
			send_reject(fd, PROTO_VIEW_REJECT_BAD_FIELD, marker.action_id, &marker);
			return -1;
		}
		if (caste) {
			struct proto_capability_actor_header header;

			memset(&header, 0, sizeof header);
			memcpy(&header, raw, sizeof header);
			if (header.magic != PROTO_CAPABILITY_ACTOR_MAGIC || header.reserved != 0) {
				send_reject(fd, PROTO_VIEW_REJECT_BAD_FIELD, marker.action_id, &marker);
				return -1;
			}
			text = raw + sizeof header;
			text_n = frame.nbytes - (uint32_t)sizeof header;
			if (!proto_capability_bytes_ok(text, text_n)) {
				send_reject(fd, PROTO_VIEW_REJECT_BAD_FIELD, marker.action_id, &marker);
				return -1;
			}
			if (header.actor_id == 0 || !admitted_actor((int)session, header.actor_id)) {
				if (send_reject(fd, PROTO_VIEW_REJECT_NOT_ALLOWED, marker.action_id,
						&marker) != 0)
					return -1;
				return TAKE_REFUSED;
			}
			actor = header.actor_id;
		} else {
			uint32_t magic = 0;

			if (frame.nbytes >= 4)
				memcpy(&magic, raw, sizeof magic);
			if (magic == PROTO_CAPABILITY_ACTOR_MAGIC ||
			    !proto_capability_bytes_ok(raw, frame.nbytes)) {
				send_reject(fd, PROTO_VIEW_REJECT_BAD_FIELD, marker.action_id, &marker);
				return -1;
			}
			text = raw;
			text_n = frame.nbytes;
		}
		queued = enqueue_command(session, &marker, actor, caste, NULL, text, text_n, 0,
					 seq_out);
		if (queued == 1) {
			if (send_reject(fd, PROTO_VIEW_REJECT_QUEUE_FULL, marker.action_id,
					&marker) != 0)
				return -1;
			return TAKE_REFUSED;
		}
		if (queued == 2) {
			if (send_reject(fd, PROTO_VIEW_REJECT_BUSY, marker.action_id, &marker) != 0)
				return -1;
			return TAKE_REFUSED;
		}
		if (queued != 0)
			return -1;
		return TAKE_QUEUED;
	}
	if (frame.type != PROTO_VIEW_COMMAND ||
	    frame.nbytes != sizeof cmd ||
	    read_full(fd, &cmd, sizeof cmd) != 0 ||
	    cmd.action.seq != 0) {
		send_reject(fd, PROTO_VIEW_REJECT_BAD_FIELD, cmd.action.action_id, &cmd.action);
		return -1;
	}
	if (!proto_resume_token_ok(cmd.action.token_len)) {
		send_reject(fd, PROTO_VIEW_REJECT_BAD_FIELD, cmd.action.action_id, &cmd.action);
		return -1;
	}
	memset(cmd.action.resume_token + cmd.action.token_len, 0,
	       (size_t)PROTO_RESUME_TOKEN_MAX - cmd.action.token_len);
	cmd.action.reserved1 = 0;
	if (cmd.action.action_id == (uint16_t)PROTO_ACTION_CLAIM) {
		if (send_reject(fd, PROTO_VIEW_REJECT_NOT_ALLOWED, cmd.action.action_id,
				&cmd.action) != 0)
			return -1;
		return TAKE_REFUSED;
	}
	if (cmd.action.action_id == (uint16_t)PROTO_ACTION_SPAWNUNIT) {
		uint64_t owner = 0;
		uint64_t caste = cmd.action.target_id;

		if (!sender_is_master((int)session) || caste == 0 || caste > (uint64_t)INT32_MAX ||
		    !caste_owner((uint32_t)caste, &owner) ||
		    owner < PROTO_AGENT_ACTOR_BASE || owner >= PROTO_PLAYER_OBJECT_BASE) {
			if (send_reject(fd, PROTO_VIEW_REJECT_NOT_ALLOWED, cmd.action.action_id,
					&cmd.action) != 0)
				return -1;
			return TAKE_REFUSED;
		}
		cmd.action.reserved1 = (uint32_t)owner;
		queued = enqueue_command(session, &cmd.action, actor, 0, NULL, NULL, 0, 0, seq_out);
	} else if ((uint32_t)session < PROTO_CONTROL_REGION_SESSION_CAP &&
		   conns[session].agent && conns[session].registered &&
		   conns[session].caste_id >= 1) {
		if (!admitted_actor((int)session, cmd.action.actor_id) ||
		    !action_is_legal(cmd.action.actor_id, cmd.action.action_id)) {
			if (send_reject(fd, PROTO_VIEW_REJECT_NOT_ALLOWED, cmd.action.action_id,
					&cmd.action) != 0)
				return -1;
			return TAKE_REFUSED;
		}
		queued = enqueue_command(session, &cmd.action, cmd.action.actor_id, 1, NULL, NULL, 0,
					 0, seq_out);
	} else if (!action_is_legal(actor, cmd.action.action_id)) {
		if (send_reject(fd, PROTO_VIEW_REJECT_NOT_ALLOWED, cmd.action.action_id,
				&cmd.action) != 0)
			return -1;
		return TAKE_REFUSED;
	} else
		queued = enqueue_command(session, &cmd.action, actor, 0, NULL, NULL, 0, 0, seq_out);
	if (queued == 1) {
		if (send_reject(fd, PROTO_VIEW_REJECT_QUEUE_FULL, cmd.action.action_id,
				&cmd.action) != 0)
			return -1;
		return TAKE_REFUSED;
	}
	if (queued == 2) {
		if (send_reject(fd, PROTO_VIEW_REJECT_BUSY, cmd.action.action_id, &cmd.action) != 0)
			return -1;
		return TAKE_REFUSED;
	}
	if (queued != 0)
		return -1;
	return TAKE_QUEUED;
}

/* 1 when this leaf image records PROTO_RESULT_OK for seq and actor.
 * 0 when the image was read and that OK is absent. -1 when the
 * trailer could not be copied.
 */
static int result_ok_on_leaf(uint32_t leaf, uint32_t seq, uint64_t actor)
{
	unsigned char *image = NULL;
	size_t n = 0;
	const struct proto_map6_chunk *m6;
	const struct proto_map6_tail *tail;
	const struct proto_map6_pub *pubs;
	const struct proto_map6_result *results;
	uint32_t i;
	int found = 0;

	if (scaffold_copy_leaf(scaffold_base, scaffold_bytes, leaf, 1, &image, &n) != 0)
		return -1;
	m6 = (const struct proto_map6_chunk *)image;
	if (n < proto_map6_image_bytes(m6->cell_count)) {
		free(image);
		return -1;
	}
	tail = image_tail(image, (const struct proto_map_chunk *)m6);
	if (tail->result_count > PROTO_MAP6_RESULT_CAP || tail->pub_count > PROTO_MAP6_OBJECT_CAP) {
		free(image);
		return -1;
	}
	pubs = (const struct proto_map6_pub *)(tail + 1);
	results = (const struct proto_map6_result *)(pubs + PROTO_MAP6_OBJECT_CAP);
	for (i = 0; i < tail->result_count; i++) {
		if (results[i].seq == seq && results[i].actor_id == actor &&
		    results[i].result_code == (uint16_t)PROTO_RESULT_OK) {
			found = 1;
			break;
		}
	}
	free(image);
	return found;
}

/* The slot has been applied when that leaf's read_index passes seq.
 * A publish that moves the actor, with no OK result on the posted
 * leaf, is resent on the new leaf. *seq_io becomes the seq that was
 * applied. The wrong-leaf status is hidden from the client.
 */
static int wait_applied(uint32_t session_index, uint32_t *seq_io)
{
	struct timespec pause;
	unsigned odd_spins = 0;

	pause.tv_sec = 0;
	pause.tv_nsec = 1000000L;
	if (seq_io == NULL || control_region == NULL || queue_slab == NULL ||
	    session_index >= PROTO_CONTROL_REGION_SESSION_CAP)
		return -1;
	for (;;) {
		struct comm_post *post;
		struct proto_leaf_queue *lq;
		uint32_t seq;
		uint32_t leaf;
		uint32_t sequence = 0;
		int consumed;

		if (atomic_load(&comm_stop))
			return -1;
		post = post_find(session_index, *seq_io);
		if (post == NULL)
			return -1;
		seq = post->seq;
		leaf = post->leaf;
		if (leaf >= queue_slab->leaf_count || leaf >= PROTO_SCAFFOLD_LEAVES)
			return -1;
		lq = &queue_slab->leaf[leaf];
		if (pthread_mutex_lock(&lq->mu) != 0)
			return -1;
		consumed = (int32_t)(lq->queue.read_index - seq) >= 0;
		pthread_mutex_unlock(&lq->mu);
		if (!consumed) {
			odd_spins = 0;
			nanosleep(&pause, NULL);
			continue;
		}
		if (scaffold_leaf_meta(scaffold_base, scaffold_bytes, leaf, &sequence, NULL,
				       NULL) != 0)
			sequence = post->leaf_sequence;
		if (sequence & 1u) {
			if (++odd_spins >= 2000u) {
				post_clear(session_index, seq);
				return 0;
			}
			nanosleep(&pause, NULL);
			continue;
		}
		odd_spins = 0;
		if (sequence == post->leaf_sequence) {
			post_clear(session_index, seq);
			return 0;
		}
		{
			uint32_t now_leaf = 0;
			int moved = 0;
			int ok;
			struct proto_action again;
			int caste;
			uint64_t actor;
			int resubmits;
			uint32_t new_seq = 0;

			if (scaffold_find_actor(scaffold_base, scaffold_bytes, post->actor_id,
						post->caste, &now_leaf, NULL, NULL) == 0 &&
			    now_leaf != leaf)
				moved = 1;
			ok = result_ok_on_leaf(leaf, seq, post->actor_id);
			if (!(moved && ok == 0)) {
				post_clear(session_index, seq);
				return 0;
			}
			again = post->action;
			caste = post->caste;
			actor = post->actor_id;
			resubmits = post->resubmits;
			hide_seq(session_index, seq);
			post_clear(session_index, seq);
			if (resubmits >= COMM_RESUBMIT_MAX)
				return 0;
			if (enqueue_command(session_index, &again, actor, caste, NULL, NULL, 0, 1,
					    &new_seq) != 0)
				return -1;
			post = post_find(session_index, new_seq);
			if (post != NULL)
				post->resubmits = resubmits + 1;
			*seq_io = new_seq;
		}
	}
}

static int post_action(uint32_t session, uint16_t action_id, uint64_t actor, uint16_t kind,
		       const struct proto_enter *enter, uint32_t *seq)
{
	struct proto_action cmd;
	struct proto_enter annex;
	const struct proto_enter *use = enter;

	memset(&cmd, 0, sizeof cmd);
	cmd.action_id = action_id;
	if (enter != NULL && action_id == (uint16_t)PROTO_ACTION_ENTER) {
		annex = *enter;
		annex.reserved0 = kind;
		use = &annex;
	}
	if (enqueue_command(session, &cmd, actor, 0, use, NULL, 0, 0, seq) != 0)
		return -1;
	return 0;
}

static int64_t mono_sec(void)
{
	struct timespec ts;

	if (clock_gettime(CLOCK_MONOTONIC, &ts) != 0)
		return 0;
	return (int64_t)ts.tv_sec;
}

/* 0 or a positive slot. -2 the account already has a connection.
 * -1 the table is full. The caller closes a rejected socket and
 * does not delete that account's row.
 */
static int claim_slot(int fd, const struct job_result *result)
{
	uint32_t i;

	pthread_mutex_lock(&conn_mu);
	/* Players refuse a second live login. A second socket of the
	 * same agent account is accepted. close_account still stops
	 * only the first socket of that shared account.
	 */
	if (!result->agent) {
		for (i = 0; i < PROTO_CONTROL_REGION_SESSION_CAP; i++) {
			if (conns[i].on && conns[i].user_id == result->account_id) {
				pthread_mutex_unlock(&conn_mu);
				return -2;
			}
		}
	}
	for (i = 0; i < PROTO_CONTROL_REGION_SESSION_CAP; i++) {
		if (conns[i].on)
			continue;
		conns[i].on = 1;
		conns[i].fd = fd;
		conns[i].down = 0;
		conns[i].reason = COMM_DISC_CLIENT;
		conns[i].agent = result->agent;
		conns[i].kind = result->kind;
		conns[i].user_id = result->account_id;
		conns[i].login_type = result->login_type;
		conns[i].login_id = result->login_id;
		conns[i].team_id = result->team_id;
		conns[i].activity = mono_sec();
		conns[i].deadline = result->expires_unix;
		conns[i].roster_n = 0;
		memset(conns[i].roster, 0, sizeof conns[i].roster);
		conns[i].caste_id = 0;
		conns[i].registered = 0;
		conns[i].owner_account = 0;
		conns[i].admitted_n = 0;
		memset(conns[i].admitted, 0, sizeof conns[i].admitted);
		conns[i].have_origin = 0;
		conns[i].origin_x = 0;
		conns[i].origin_y = 0;
		conns[i].origin_gen = 0;
		conns[i].view_generation = 0;
		conns[i].have_pub = 0;
		conns[i].pub_sig = 0;
		memset(conns[i].display_name, 0, sizeof conns[i].display_name);
		if (result->name_len > 0 && result->name_len <= PROTO_USERNAME_MAX)
			memcpy(conns[i].display_name, result->display_name, result->name_len);
		else if (result->store_len > 0 && result->store_len <= PROTO_USERNAME_MAX)
			memcpy(conns[i].display_name, result->store_name, result->store_len);
		if (result->roster_n > 0 && result->roster_n <= COMM_ROSTER_CAP) {
			conns[i].roster_n = result->roster_n;
			memcpy(conns[i].roster, result->roster,
			       (size_t)result->roster_n * sizeof result->roster[0]);
		}
		pthread_mutex_unlock(&conn_mu);
		prime_result_floor((int)i);
		return (int)i;
	}
	pthread_mutex_unlock(&conn_mu);
	return -1;
}

static void release_slot(int slot)
{
	if (slot < 0)
		return;
	leaf_keep_clear(slot);
	pthread_mutex_lock(&conn_mu);
	if ((uint32_t)slot < PROTO_CONTROL_REGION_SESSION_CAP && conns[slot].on) {
		conns[slot].on = 0;
		conns[slot].fd = -1;
		conns[slot].down = 0;
		conns[slot].reason = COMM_DISC_CLIENT;
		conns[slot].agent = 0;
		conns[slot].kind = 0;
		conns[slot].user_id = 0;
		conns[slot].login_type = 0;
		conns[slot].login_id = 0;
		conns[slot].team_id = 0;
		conns[slot].deadline = 0;
		conns[slot].roster_n = 0;
		memset(conns[slot].roster, 0, sizeof conns[slot].roster);
		conns[slot].caste_id = 0;
		conns[slot].registered = 0;
		conns[slot].owner_account = 0;
		conns[slot].admitted_n = 0;
		memset(conns[slot].admitted, 0, sizeof conns[slot].admitted);
		conns[slot].have_origin = 0;
		conns[slot].origin_x = 0;
		conns[slot].origin_y = 0;
		conns[slot].origin_gen = 0;
		conns[slot].view_generation = 0;
		conns[slot].have_pub = 0;
		conns[slot].pub_sig = 0;
		memset(conns[slot].display_name, 0, sizeof conns[slot].display_name);
	}
	pthread_mutex_unlock(&conn_mu);
	if (slot >= 0) {
		result_ring_clear(slot);
		session_lock_clear((uint32_t)slot);
		post_session_clear((uint32_t)slot);
		bus_unbind((uint32_t)slot);
	}
}

/* An error on the way out does not replace a reason the idle
 * thread already recorded.
 */
static void note_disc(int slot, int reason)
{
	if (slot < 0)
		return;
	pthread_mutex_lock(&conn_mu);
	if ((uint32_t)slot < PROTO_CONTROL_REGION_SESSION_CAP && conns[slot].on) {
		if (reason != COMM_DISC_ERROR ||
		    (conns[slot].reason != COMM_DISC_IDLE &&
		     conns[slot].reason != COMM_DISC_EXPIRY &&
		     conns[slot].reason != COMM_DISC_KICK))
			conns[slot].reason = reason;
	}
	pthread_mutex_unlock(&conn_mu);
}

static int slot_reason(int slot)
{
	int reason = COMM_DISC_CLIENT;

	if (slot < 0)
		return reason;
	pthread_mutex_lock(&conn_mu);
	if ((uint32_t)slot < PROTO_CONTROL_REGION_SESSION_CAP && conns[slot].on)
		reason = conns[slot].reason;
	pthread_mutex_unlock(&conn_mu);
	return reason;
}

/* move_deadline is a heartbeat. A command refreshes idle only.
 */
static void note_activity(int slot, int move_deadline)
{
	time_t now;

	if (slot < 0)
		return;
	pthread_mutex_lock(&conn_mu);
	if ((uint32_t)slot < PROTO_CONTROL_REGION_SESSION_CAP && conns[slot].on) {
		conns[slot].activity = mono_sec();
		if (move_deadline) {
			now = time(NULL);
			if (now > 0)
				conns[slot].deadline = (uint64_t)now + COMM_IDLE_SEC;
		}
	}
	pthread_mutex_unlock(&conn_mu);
}

/* shutdown unblocks the connection thread's read. That thread
 * closes the fd after it clears the slot. This thread does not.
 */
static void *idle_thread(void *unused)
{
	(void)unused;
	for (;;) {
		struct timespec pause;
		uint32_t i;
		time_t now;
		int64_t mono;

		pause.tv_sec = 1;
		pause.tv_nsec = 0;
		nanosleep(&pause, NULL);
		mono = mono_sec();
		now = time(NULL);
		pthread_mutex_lock(&conn_mu);
		for (i = 0; i < PROTO_CONTROL_REGION_SESSION_CAP; i++) {
			int idle;
			int expired;

			if (!conns[i].on || conns[i].fd < 0 || conns[i].down)
				continue;
			idle = mono - conns[i].activity >= COMM_IDLE_SEC;
			expired = conns[i].deadline > 0 && now > 0 &&
				  (uint64_t)now >= conns[i].deadline;
			if (!idle && !expired)
				continue;
			/* Silence wins when both clocks have elapsed.
			 * A sender past the deadline is expiry.
			 */
			conns[i].reason = idle ? COMM_DISC_IDLE : COMM_DISC_EXPIRY;
			shutdown(conns[i].fd, SHUT_RDWR);
			conns[i].down = 1;
		}
		pthread_mutex_unlock(&conn_mu);
	}
	return NULL;
}

static uint64_t map_generation(void)
{
	if (scaffold_base == NULL)
		return 0;
	return scaffold_fingerprint(scaffold_base, scaffold_bytes);
}

static int watch_generation(int fd, int slot, uint64_t observer, uint64_t *sent_gen, int *have_base,
			    uint64_t *sent_world, int *grid_sent)
{
	uint64_t now;
	uint64_t got = 0;

	if (scaffold_base == NULL || sent_gen == NULL)
		return 0;
	now = map_generation();
	if (now == *sent_gen)
		return 0;
	if (send_observation(fd, slot, observer, &got, have_base, sent_world, grid_sent) != 0)
		return -1;
	*sent_gen = got;
	return 0;
}

/* Kick and a player destroy name the account in the result.
 * Shut that socket down. Its thread then posts LEAVE.
 * PROTO_RESULT_RELEASED is not a socket close and does not delete
 * a row. The view result is still sent to the matching observer.
 */
static void close_account(uint64_t user)
{
	uint32_t i;

	if (user == 0)
		return;
	pthread_mutex_lock(&conn_mu);
	for (i = 0; i < PROTO_CONTROL_REGION_SESSION_CAP; i++) {
		if (!conns[i].on || conns[i].user_id != user || conns[i].fd < 0 || conns[i].down)
			continue;
		conns[i].reason = COMM_DISC_KICK;
		shutdown(conns[i].fd, SHUT_RDWR);
		conns[i].down = 1;
		break;
	}
	pthread_mutex_unlock(&conn_mu);
}

static int sender_is_master(int slot)
{
	int yes = 0;

	pthread_mutex_lock(&conn_mu);
	if (slot >= 0 && (uint32_t)slot < PROTO_CONTROL_REGION_SESSION_CAP && conns[slot].on)
		yes = conns[slot].kind == (uint16_t)PROTO_ACCOUNT_GAME_MASTER;
	pthread_mutex_unlock(&conn_mu);
	return yes;
}

static void close_one_leaf(unsigned char *image, size_t image_n, uint32_t seq, uint64_t actor)
{
	const struct proto_map6_chunk *m6 = (const struct proto_map6_chunk *)image;
	const struct proto_map6_tail *tail;
	const struct proto_map6_pub *pubs;
	const struct proto_map6_result *results;
	uint32_t i;

	if (m6->magic != PROTO_MAP6_MAGIC || m6->version != (uint16_t)PROTO_MAP6_VERSION ||
	    m6->cell_count == 0 || m6->cell_count > PROTO_MAP6_CELL_CAP ||
	    image_n < proto_map6_image_bytes(m6->cell_count))
		return;
	tail = image_tail(image, (const struct proto_map_chunk *)m6);
	if (tail->result_count > PROTO_MAP6_RESULT_CAP || tail->pub_count > PROTO_MAP6_OBJECT_CAP)
		return;
	pubs = (const struct proto_map6_pub *)(tail + 1);
	results = (const struct proto_map6_result *)(pubs + PROTO_MAP6_OBJECT_CAP);
	for (i = 0; i < tail->result_count; i++) {
		const struct proto_map6_result *row = &results[i];

		if (row->seq != seq || row->actor_id != actor || row->target_id == 0)
			continue;
		if (row->result_code != (uint16_t)PROTO_RESULT_OK)
			continue;
		if (row->action_id != (uint16_t)PROTO_ACTION_KICK &&
		    row->action_id != (uint16_t)PROTO_ACTION_DESTROY)
			continue;
		close_account(row->target_id);
	}
}

static void close_removed(int slot, uint32_t seq, uint64_t actor)
{
	const struct proto_scaffold_mem_hdr *hdr;
	uint32_t i;

	if (!sender_is_master(slot) || scaffold_base == NULL)
		return;
	if (scaffold_hdr(scaffold_base, scaffold_bytes, &hdr) != 0)
		return;
	for (i = 0; i < hdr->leaf_count; i++) {
		unsigned char *image = NULL;
		size_t n = 0;

		if (scaffold_copy_leaf(scaffold_base, scaffold_bytes, i, 1, &image, &n) != 0)
			continue;
		close_one_leaf(image, n, seq, actor);
		free(image);
	}
}

/* host:port, or "unknown" when the peer cannot be named. */
static void peer_text(int fd, char *buf, size_t n)
{
	struct sockaddr_in addr;
	socklen_t len = sizeof addr;
	char host[INET_ADDRSTRLEN];

	snprintf(buf, n, "unknown");
	memset(&addr, 0, sizeof addr);
	if (getpeername(fd, (struct sockaddr *)&addr, &len) != 0)
		return;
	if (addr.sin_family != AF_INET)
		return;
	if (inet_ntop(AF_INET, &addr.sin_addr, host, sizeof host) == NULL)
		return;
	snprintf(buf, n, "%s:%u", host, (unsigned)ntohs(addr.sin_port));
}

/* Dotted address only. Empty when the peer cannot be named.
 * peer_text keeps host:port for stderr.
 */
static void peer_addr(int fd, char *buf, size_t n)
{
	struct sockaddr_in addr;
	socklen_t len = sizeof addr;

	if (n == 0)
		return;
	buf[0] = '\0';
	if (n < (size_t)INET_ADDRSTRLEN)
		return;
	memset(&addr, 0, sizeof addr);
	if (getpeername(fd, (struct sockaddr *)&addr, &len) != 0)
		return;
	if (addr.sin_family != AF_INET)
		return;
	if (inet_ntop(AF_INET, &addr.sin_addr, buf, (socklen_t)n) == NULL)
		buf[0] = '\0';
}

static const char *read_fail(int rd)
{
	if (rd < 0 && (errno == EAGAIN || errno == EWOULDBLOCK || errno == ETIMEDOUT))
		return "timeout";
	return "short read";
}

/* One line for a connection this process will not keep. account 0
 * means the key had not matched, and the id is left off the line.
 */
static void note_refused(int fd, const char *why, uint64_t account)
{
	char peer[64];

	peer_text(fd, peer, sizeof peer);
	if (account != 0)
		note("refused %s: %s account %llu\n",
			peer, why, (unsigned long long)account);
	else
		note("refused %s: %s\n", peer, why);
}

static void deny_frame(int fd, const char *why)
{
	char ip[46];

	note_refused(fd, why, 0);
	peer_addr(fd, ip, sizeof ip);
	submit_job(JOB_DENIAL, NULL, 0, 0, ip, why, NULL);
}

static int send_account(int fd, const struct job_result *result)
{
	struct proto_view_account body;
	uint8_t raw[sizeof body + PROTO_TEAM_NAME_MAX];
	uint32_t n;

	if (result == NULL)
		return -1;
	memset(&body, 0, sizeof body);
	memset(raw, 0, sizeof raw);
	body.team_map = 1;
	if (result->team_len > 0 && result->team_len <= PROTO_TEAM_NAME_MAX &&
	    proto_team_name_ok((const uint8_t *)result->team_name, result->team_len))
		body.team_len = result->team_len;
	memcpy(raw, &body, sizeof body);
	n = (uint32_t)sizeof body;
	if (body.team_len != 0) {
		memcpy(raw + n, result->team_name, body.team_len);
		n += body.team_len;
	}
	return send_view(fd, (uint16_t)PROTO_VIEW_ACCOUNT, raw, n);
}

struct team_push {
	int fd;
	int live;
	uint64_t *sent_world;
};

/* One MAP_DELTA body. Flushed when the next op would pass PROTO_DELTA_MAX. */
struct opbuf {
	uint8_t bytes[PROTO_DELTA_MAX];
	uint32_t at;
	uint32_t ops;
};

static int pack_one_delta(unsigned char **out, uint32_t *out_n,
			  const struct proto_view6_window *win, uint64_t generation,
			  uint64_t sim_tick, const uint8_t *ops, uint32_t at, uint32_t op_count)
{
	struct proto_view_map_delta hdr;
	struct proto_view6_window head;
	size_t n;
	unsigned char *buf;

	memset(&hdr, 0, sizeof hdr);
	head = *win;
	head.world_gen = win->world_gen;
	head.reserved0 = 0;
	head.reserved1 = 0;
	hdr.world_gen = win->world_gen;
	hdr.generation = generation;
	hdr.op_count = op_count;
	hdr.ruleset_id = 6u;
	hdr.sim_tick = sim_tick;
	n = sizeof hdr + sizeof head + (size_t)at;
	if (n > UINT32_MAX)
		return -1;
	buf = malloc(n);
	if (buf == NULL)
		return -1;
	memcpy(buf, &hdr, sizeof hdr);
	memcpy(buf + sizeof hdr, &head, sizeof head);
	if (at != 0)
		memcpy(buf + sizeof hdr + sizeof head, ops, at);
	*out = buf;
	*out_n = (uint32_t)n;
	return 0;
}

/* 0 sent, or the buffer was empty. -1 the socket write failed.
 * -2 the frame could not be built.
 */
static int flush_ops(int fd, const struct proto_view6_window *win, uint64_t generation,
		     uint64_t sim_tick, struct opbuf *buf)
{
	unsigned char *bytes = NULL;
	uint32_t nbytes = 0;
	int rc;

	if (buf->ops == 0)
		return 0;
	if (pack_one_delta(&bytes, &nbytes, win, generation, sim_tick, buf->bytes, buf->at,
			   buf->ops) != 0)
		return -2;
	rc = send_view(fd, (uint16_t)PROTO_VIEW_MAP_DELTA, bytes, nbytes);
	free(bytes);
	buf->at = 0;
	buf->ops = 0;
	if (rc != 0)
		return -1;
	return 0;
}

static int append_cell_op(struct opbuf *buf, const struct proto_map6_cell *cell)
{
	struct proto_delta_op op;
	uint32_t need = (uint32_t)sizeof op + (uint32_t)sizeof *cell;

	if (buf->at > PROTO_DELTA_MAX - need)
		return -1;
	memset(&op, 0, sizeof op);
	op.code = (uint16_t)PROTO_DELTA_CELL_REPLACE;
	op.nbytes = (uint32_t)sizeof *cell;
	memcpy(buf->bytes + buf->at, &op, sizeof op);
	buf->at += (uint32_t)sizeof op;
	memcpy(buf->bytes + buf->at, cell, sizeof *cell);
	buf->at += (uint32_t)sizeof *cell;
	buf->ops++;
	return 0;
}

static int append_object_op(struct opbuf *buf, const struct proto_map_object *obj,
			    const struct proto_msg_name *name)
{
	struct proto_delta_op op;
	uint16_t name_len = 0;
	uint16_t name_reserved = 0;
	uint32_t pad_n;
	uint32_t body;
	uint32_t need;

	if (name != NULL && name->name_len > 0 && name->name_len <= PROTO_VIEW_NAME_MAX)
		name_len = name->name_len;
	pad_n = (4u - ((uint32_t)name_len % 4u)) % 4u;
	body = (uint32_t)sizeof *obj + 4u + (uint32_t)name_len + pad_n;
	need = (uint32_t)sizeof op + body;
	if (need > PROTO_DELTA_MAX || buf->at > PROTO_DELTA_MAX - need)
		return -1;
	memset(&op, 0, sizeof op);
	op.code = (uint16_t)PROTO_DELTA_OBJECT_REPLACE;
	op.nbytes = body;
	memcpy(buf->bytes + buf->at, &op, sizeof op);
	buf->at += (uint32_t)sizeof op;
	memcpy(buf->bytes + buf->at, obj, sizeof *obj);
	buf->at += (uint32_t)sizeof *obj;
	memcpy(buf->bytes + buf->at, &name_len, sizeof name_len);
	buf->at += (uint32_t)sizeof name_len;
	memcpy(buf->bytes + buf->at, &name_reserved, sizeof name_reserved);
	buf->at += (uint32_t)sizeof name_reserved;
	if (name_len != 0) {
		memcpy(buf->bytes + buf->at, name->name, name_len);
		buf->at += name_len;
	}
	if (pad_n != 0) {
		memset(buf->bytes + buf->at, 0, pad_n);
		buf->at += pad_n;
	}
	buf->ops++;
	return 0;
}

/* Wire body is 28 bytes: two ids, kind, quantity, name_len 0, reserved 0.
 * A struct of those fields pads to 32, and the agent rejects any other
 * length when name_len is 0. account is the container object id.
 */
static int append_cargo_op(struct opbuf *buf, uint64_t account, uint64_t object, uint32_t kind,
			   int32_t qty)
{
	struct proto_delta_op op;
	unsigned char raw[28];
	uint32_t need = (uint32_t)sizeof op + 28u;

	if (buf->at > PROTO_DELTA_MAX - need)
		return -1;
	memset(&op, 0, sizeof op);
	memset(raw, 0, sizeof raw);
	op.code = (uint16_t)PROTO_DELTA_CARGO_REPLACE;
	op.nbytes = 28u;
	memcpy(raw + 0, &account, sizeof account);
	memcpy(raw + 8, &object, sizeof object);
	memcpy(raw + 16, &kind, sizeof kind);
	memcpy(raw + 20, &qty, sizeof qty);
	memcpy(buf->bytes + buf->at, &op, sizeof op);
	buf->at += (uint32_t)sizeof op;
	memcpy(buf->bytes + buf->at, raw, sizeof raw);
	buf->at += 28u;
	buf->ops++;
	return 0;
}

static int fit_cell(int fd, const struct proto_view6_window *win, uint64_t generation,
		    uint64_t sim_tick, struct opbuf *buf, const struct proto_map6_cell *cell)
{
	int rc;

	if (append_cell_op(buf, cell) == 0)
		return 0;
	if (buf->ops == 0)
		return -2;
	rc = flush_ops(fd, win, generation, sim_tick, buf);
	if (rc != 0)
		return rc;
	if (append_cell_op(buf, cell) != 0)
		return -2;
	return 0;
}

static int fit_object(int fd, const struct proto_view6_window *win, uint64_t generation,
		      uint64_t sim_tick, struct opbuf *buf, const struct proto_map_object *obj,
		      const struct proto_msg_name *name)
{
	int rc;

	if (append_object_op(buf, obj, name) == 0)
		return 0;
	if (buf->ops == 0)
		return -2;
	rc = flush_ops(fd, win, generation, sim_tick, buf);
	if (rc != 0)
		return rc;
	if (append_object_op(buf, obj, name) != 0)
		return -2;
	return 0;
}

static int fit_cargo(int fd, const struct proto_view6_window *win, uint64_t generation,
		     uint64_t sim_tick, struct opbuf *buf, uint64_t account, uint64_t object,
		     uint32_t kind, int32_t qty)
{
	int rc;

	if (append_cargo_op(buf, account, object, kind, qty) == 0)
		return 0;
	if (buf->ops == 0)
		return -2;
	rc = flush_ops(fd, win, generation, sim_tick, buf);
	if (rc != 0)
		return rc;
	if (append_cargo_op(buf, account, object, kind, qty) != 0)
		return -2;
	return 0;
}

/* 0 the window was sent, skipped, or could not be packed. -1 the
 * socket write failed. A generation-0 window is skipped once this
 * session has sent a real generation.
 */
static int send_team_viewport(int fd, const unsigned char *payload, uint32_t length,
			      const uint64_t *sent_world)
{
	const struct proto_msg_route *route;
	const struct proto_map_object *objs = NULL;
	const struct proto_msg_name *names = NULL;
	const struct proto_msg_pack *packs = NULL;
	struct opbuf buf;
	uint32_t npack = 0;
	uint32_t nobj;
	uint32_t i;
	int rc;

	if (payload == NULL || length < sizeof *route)
		goto skip;
	route = (const struct proto_msg_route *)payload;
	nobj = route->nobj;
	if (proto_msg_viewport_ok(payload, length, nobj, &npack, &packs) != 0)
		goto skip;
	if (route->win.world_gen == 0 && sent_world != NULL && *sent_world != 0)
		return 0;
	if (nobj != 0) {
		objs = (const struct proto_map_object *)(payload + sizeof *route);
		names = (const struct proto_msg_name *)(objs + nobj);
	}
	memset(&buf, 0, sizeof buf);
	for (i = 0; i < PROTO_VIEW6_CELLS; i++) {
		rc = fit_cell(fd, &route->win, route->generation, route->sim_tick, &buf,
			      &route->cells[i]);
		if (rc != 0)
			goto fail;
	}
	for (i = 0; i < nobj; i++) {
		rc = fit_object(fd, &route->win, route->generation, route->sim_tick, &buf, &objs[i],
				&names[i]);
		if (rc != 0)
			goto fail;
	}
	for (i = 0; i < npack; i++) {
		const struct proto_msg_pack *pack = &packs[i];
		uint32_t k;

		if (pack->object_id == 0 || pack->count > PROTO_MAP6_CARGO_CAP)
			continue;
		if (pack->count == 0) {
			rc = fit_cargo(fd, &route->win, route->generation, route->sim_tick, &buf,
				       pack->object_id, 0, 0, 0);
			if (rc != 0)
				goto fail;
			continue;
		}
		for (k = 0; k < pack->count; k++) {
			rc = fit_cargo(fd, &route->win, route->generation, route->sim_tick, &buf,
				       pack->object_id, pack->item_id[k], pack->item_kind[k],
				       pack->item_qty[k]);
			if (rc != 0)
				goto fail;
		}
	}
	rc = flush_ops(fd, &route->win, route->generation, route->sim_tick, &buf);
	if (rc != 0)
		goto fail;
	return 0;
skip:
	note("team map was not sent\n");
	return 0;
fail:
	if (rc == -1)
		return -1;
	note("team map was not sent\n");
	return 0;
}

/* Live after the first observation. The callback sees inbox bytes.
 * Encode failure keeps the socket. A write failure drops it.
 */
static int push_team_window(void *ctx, const unsigned char *payload, uint32_t length)
{
	struct team_push *push = ctx;

	if (push == NULL || !push->live)
		return 0;
	return send_team_viewport(push->fd, payload, length, push->sent_world);
}

static int host_known(const struct in_addr *addr)
{
	int i;

	for (i = 0; i < known_n; i++) {
		if (known_hosts[i].s_addr == addr->s_addr)
			return 1;
	}
	return 0;
}

/* Caller holds conn_mu. */
static int handshake_refuse(unsigned long long *count)
{
	handshake_refused++;
	if (count != NULL)
		*count = handshake_refused;
	return -1;
}

/* 0 a slot was taken. -1 the budget is full. *count is the running
 * refusal total. The caller does not insert a log row.
 */
static int handshake_take(const char *ip, struct handshake_ticket *ticket,
			  unsigned long long *count)
{
	struct in_addr addr;
	int known = 0;
	int unnamed = 1;
	int i;
	int free_slot = -1;
	int rc = 0;

	memset(ticket, 0, sizeof *ticket);
	memset(&addr, 0, sizeof addr);
	if (ip != NULL && ip[0] != '\0' && inet_pton(AF_INET, ip, &addr) == 1)
		unnamed = 0;
	if (!unnamed)
		known = host_known(&addr);
	pthread_mutex_lock(&conn_mu);
	if (handshake_out >= COMM_HANDSHAKE_MAX) {
		rc = handshake_refuse(count);
		goto out;
	}
	if (unnamed) {
		if (unknown_shakes >= COMM_HANDSHAKE_PER_ADDR) {
			rc = handshake_refuse(count);
			goto out;
		}
		unknown_shakes++;
		handshake_out++;
		ticket->unnamed = 1;
		goto out;
	}
	if (known) {
		handshake_out++;
		ticket->known = 1;
		ticket->addr = addr;
		goto out;
	}
	for (i = 0; i < COMM_HANDSHAKE_MAX; i++) {
		if (shake_used[i] && shake_addr[i].s_addr == addr.s_addr) {
			if (shake_count[i] >= COMM_HANDSHAKE_PER_ADDR) {
				rc = handshake_refuse(count);
				goto out;
			}
			shake_count[i]++;
			handshake_out++;
			ticket->addr = addr;
			goto out;
		}
		if (!shake_used[i] && free_slot < 0)
			free_slot = i;
	}
	if (free_slot < 0) {
		rc = handshake_refuse(count);
		goto out;
	}
	shake_used[free_slot] = 1;
	shake_addr[free_slot] = addr;
	shake_count[free_slot] = 1;
	handshake_out++;
	ticket->addr = addr;
out:
	pthread_mutex_unlock(&conn_mu);
	return rc;
}

static void handshake_release(const struct handshake_ticket *ticket)
{
	int i;

	if (ticket == NULL)
		return;
	pthread_mutex_lock(&conn_mu);
	if (ticket->known) {
		if (handshake_out > 0)
			handshake_out--;
		pthread_mutex_unlock(&conn_mu);
		return;
	}
	if (ticket->unnamed) {
		if (handshake_out > 0)
			handshake_out--;
		if (unknown_shakes > 0)
			unknown_shakes--;
		pthread_mutex_unlock(&conn_mu);
		return;
	}
	for (i = 0; i < COMM_HANDSHAKE_MAX; i++) {
		if (!shake_used[i] || shake_addr[i].s_addr != ticket->addr.s_addr)
			continue;
		if (shake_count[i] > 0)
			shake_count[i]--;
		if (shake_count[i] == 0)
			shake_used[i] = 0;
		if (handshake_out > 0)
			handshake_out--;
		break;
	}
	pthread_mutex_unlock(&conn_mu);
}

/* SO_RCVTIMEO covers one recv. The login deadline is the wall clock
 * from accept. 0 armed. -1 none left, or the socket option failed.
 */
static int arm_login_wait(int fd, const struct timespec *start)
{
	struct timespec now;
	struct timeval tv;
	long long elapsed_us;
	long long left_us;

	if (clock_gettime(CLOCK_MONOTONIC, &now) != 0)
		return -1;
	elapsed_us = ((long long)now.tv_sec - (long long)start->tv_sec) * 1000000LL +
		     ((long long)now.tv_nsec - (long long)start->tv_nsec) / 1000LL;
	left_us = (long long)COMM_LOGIN_DEADLINE_SEC * 1000000LL - elapsed_us;
	if (left_us <= 0)
		return -1;
	tv.tv_sec = (time_t)(left_us / 1000000LL);
	tv.tv_usec = (suseconds_t)(left_us % 1000000LL);
	if (setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof tv) != 0)
		return -1;
	return 0;
}

/* Same results as read_full. Each recv is armed with the time left,
 * so a trickle cannot restart a full 5-second timer. A deadline
 * that has already passed is ETIMEDOUT.
 */
static int read_login(int fd, void *buf, size_t n, const struct timespec *start)
{
	uint8_t *p = buf;

	while (n > 0) {
		ssize_t got;

		if (arm_login_wait(fd, start) != 0) {
			errno = ETIMEDOUT;
			return -1;
		}
		got = recv(fd, p, n, 0);
		if (got == 0)
			return 1;
		if (got < 0) {
			if (errno == EINTR)
				continue;
			return -1;
		}
		p += (size_t)got;
		n -= (size_t)got;
	}
	return 0;
}

static void handle_client(int fd, const struct handshake_ticket *ticket, int *held,
			  const struct timespec *login_start)
{
	struct proto_frame frame;
	struct proto_login_key body;
	struct job_result result;
	struct timeval tv;
	char hash[65];
	uint8_t sink;
	int rd;
	int slot = -1;
	int entered = 0;
	uint64_t sent_gen = 0;
	uint64_t sent_world = 0;
	int have_base = 0;
	int grid_sent = 0;
	int *view_base = NULL;
	uint32_t seq = 0;
	struct team_push share;
	char peer[46];
	const char *ip;
	const char *disc_cause = NULL;

	peer_addr(fd, peer, sizeof peer);
	ip = peer[0] != '\0' ? peer : NULL;
	if (login_start == NULL) {
		deny_frame(fd, "timeout");
		return;
	}
	memset(&frame, 0, sizeof frame);
	memset(&body, 0, sizeof body);
	rd = read_login(fd, &frame, sizeof frame, login_start);
	if (rd != 0) {
		deny_frame(fd, read_fail(rd));
		return;
	}
	if (frame.magic != PROTO_LOGIN_MAGIC) {
		deny_frame(fd, "bad magic");
		return;
	}
	if (frame.version != (uint16_t)PROTO_LAYOUT_VERSION) {
		deny_frame(fd, "bad version");
		return;
	}
	if (frame.type != PROTO_LOGIN_KEY && frame.type != PROTO_LOGIN_AGENT) {
		deny_frame(fd, "bad type");
		return;
	}
	if (frame.nbytes != sizeof body) {
		deny_frame(fd, "bad size");
		return;
	}
	if (frame.reserved != 0) {
		deny_frame(fd, "bad reserved");
		return;
	}
	rd = read_login(fd, &body, sizeof body, login_start);
	if (rd != 0) {
		deny_frame(fd, read_fail(rd));
		return;
	}
	hash_key(body.key, hash);
	memset(body.key, 0, sizeof body.key);
	submit_job(JOB_AUTH, hash, 0, (int)frame.type, ip, NULL, &result);
	memset(hash, 0, sizeof hash);
	if (!result.accept) {
		note_refused(fd,
			result.reason != NULL ? result.reason : "unknown key",
			result.account_id);
		return;
	}
	/* Both sockets follow the publish block. have_base starts at 0,
	 * so the first observation is a full snapshot of the current
	 * front. A later observation is a delta when the block says so.
	 * A failed apply asks for a snapshot on the next publish.
	 */
	view_base = &have_base;
	tv.tv_sec = 0;
	tv.tv_usec = 0;
	setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof tv);
	slot = claim_slot(fd, &result);
	if (slot < 0) {
		note_refused(fd, slot == -2 ? "already connected" : "server full",
			result.account_id);
		submit_job(JOB_DISC_KEEP, NULL, result.account_id,
			   slot == -2 ? COMM_DISC_SECOND_LOGIN : COMM_DISC_CLIENT,
			   ip, slot == -2 ? NULL : "server full", NULL);
		return;
	}
	if (held != NULL && *held) {
		handshake_release(ticket);
		*held = 0;
	}
	memset(&share, 0, sizeof share);
	share.fd = fd;
	share.sent_world = &sent_world;
	bus_bind((uint32_t)slot, result.login_type, result.login_id, result.team_id);
	if (scaffold_base != NULL) {
		if (!result.agent) {
			struct proto_enter annex;

			memset(&annex, 0, sizeof annex);
			if (result.spawn_len > 0 && result.spawn_len <= 56) {
				annex.spawn_len = result.spawn_len;
				memcpy(annex.spawn, result.spawn, result.spawn_len);
			}
			if (result.have_spawn) {
				annex.have_spawn = 1;
				annex.world_x = result.world_x;
				annex.world_y = result.world_y;
			}
			annex.identity_kind = result.identity_kind;
			annex.team_id = 0;
			annex.actor_id = result.account_id;
			if (post_action((uint32_t)slot, (uint16_t)PROTO_ACTION_ENTER,
					result.account_id, result.kind, &annex, &seq) != 0) {
				note_disc(slot, COMM_DISC_ERROR);
				goto out;
			}
			entered = 1;
			if (wait_applied((uint32_t)slot, &seq) != 0) {
				note_disc(slot, COMM_DISC_ERROR);
				goto out;
			}
		}
		if (send_hello(fd, &result) != 0) {
			note_disc(slot, COMM_DISC_ERROR);
			goto out;
		}
		if (result.agent) {
			if (read_registration(fd, slot, result.account_id, NULL, 0) != 0) {
				note_refused(fd, "caste", result.account_id);
				disc_cause = "caste";
				note_disc(slot, COMM_DISC_ERROR);
				goto out;
			}
		}
		if (send_account(fd, &result) != 0) {
			note_disc(slot, COMM_DISC_ERROR);
			goto out;
		}
		if (send_observation(fd, slot, result.account_id, &sent_gen, view_base,
				     &sent_world, &grid_sent) != 0) {
			note_disc(slot, COMM_DISC_ERROR);
			goto out;
		}
		/* Teammate windows follow the first observation.
		 */
		share.live = 1;
		for (;;) {
			struct pollfd pfd;
			int pr;
			int taken;

			note_team_drops();
			if (bus_apply((uint32_t)slot, push_team_window, &share) != 0) {
				note_disc(slot, COMM_DISC_ERROR);
				break;
			}
			if (flush_chat(fd, (uint32_t)slot) != 0 ||
			    flush_envelopes(fd, (uint32_t)slot) != 0) {
				note_disc(slot, COMM_DISC_ERROR);
				break;
			}
			pfd.fd = fd;
			pfd.events = POLLIN;
			pfd.revents = 0;
			pr = poll(&pfd, 1, COMM_WATCH_MS);
			if (pr < 0) {
				if (errno == EINTR)
					continue;
				note_disc(slot, COMM_DISC_ERROR);
				break;
			}
			if (watch_generation(fd, slot, result.account_id, &sent_gen, view_base,
					     &sent_world, &grid_sent) != 0) {
				note_disc(slot, COMM_DISC_ERROR);
				break;
			}
			if (pr == 0)
				continue;
			if (pfd.revents & (POLLERR | POLLNVAL)) {
				note_disc(slot, COMM_DISC_ERROR);
				break;
			}
			if ((pfd.revents & (POLLIN | POLLHUP)) == 0)
				continue;
			taken = take_command(fd, (uint32_t)slot, result.account_id, &seq);
			if (taken == TAKE_CLOSED)
				break;
			if (taken == TAKE_HEARTBEAT) {
				int durable = result.agent;

				note_activity(slot, durable ? 0 : 1);
				if (!durable)
					submit_job(JOB_TOUCH, NULL, result.account_id, 0, ip, NULL, NULL);
				continue;
			}
			if (taken == TAKE_CHAT || taken == TAKE_GM || taken == TAKE_MAP ||
			    taken == TAKE_ENVELOPE) {
				note_activity(slot, 0);
				continue;
			}
			if (taken < 0) {
				note_disc(slot, COMM_DISC_ERROR);
				break;
			}
			note_activity(slot, 0);
			if (taken == TAKE_REFUSED)
				continue;
			if (wait_applied((uint32_t)slot, &seq) != 0 ||
			    send_observation(fd, slot, result.account_id, &sent_gen, view_base,
					     &sent_world, &grid_sent) != 0) {
				note_disc(slot, COMM_DISC_ERROR);
				break;
			}
			close_removed(slot, seq, result.account_id);
		}
	} else {
		if (send_hello(fd, &result) != 0) {
			note_disc(slot, COMM_DISC_ERROR);
			goto out;
		}
		if (result.agent) {
			if (read_registration(fd, slot, result.account_id, NULL, 0) != 0) {
				note_refused(fd, "caste", result.account_id);
				disc_cause = "caste";
				note_disc(slot, COMM_DISC_ERROR);
				goto out;
			}
		}
		if (send_account(fd, &result) != 0) {
			note_disc(slot, COMM_DISC_ERROR);
			goto out;
		}
		if (send_observation(fd, slot, 0, NULL, NULL, &sent_world, &grid_sent) != 0) {
			note_disc(slot, COMM_DISC_ERROR);
			goto out;
		}
		share.live = 1;
		while ((rd = read_full(fd, &sink, 1)) == 0)
			continue;
		if (rd < 0)
			note_disc(slot, COMM_DISC_ERROR);
	}
out:
	if (entered) {
		if (post_action((uint32_t)slot, (uint16_t)PROTO_ACTION_LEAVE,
				result.account_id, 0, NULL, &seq) != 0 ||
		    wait_applied((uint32_t)slot, &seq) != 0)
			note("player object was not removed\n");
	}
	{
		int reason = slot_reason(slot);

		release_slot(slot);
		submit_job(JOB_DISC, NULL, result.account_id, reason, ip, disc_cause, NULL);
	}
}

static void *client_thread(void *arg)
{
	struct client_arg *box = arg;
	struct handshake_ticket ticket;
	struct timespec start;
	int fd;
	int held = 1;

	fd = box->fd;
	ticket = box->ticket;
	start = box->start;
	free(box);
	handle_client(fd, &ticket, &held, &start);
	close(fd);
	if (held)
		handshake_release(&ticket);
	return NULL;
}

static int ruleset_ok(const struct sim_ruleset *candidate, const char *name)
{
	if (candidate == NULL || candidate->name == NULL || name == NULL)
		return 0;
	if (candidate->version != SIM_RULESET_VERSION)
		return 0;
	if (strcmp(candidate->name, name) != 0)
		return 0;
	if (candidate->legal_actions == NULL)
		return 0;
	return 1;
}

static const struct sim_ruleset *match_ruleset(const char *name)
{
	const struct sim_ruleset *ruleset6 = sim_ruleset6_export();

	if (ruleset_ok(ruleset6, name))
		return ruleset6;
	return NULL;
}

/* 0 when agent-control is absent or one IPv4 host:port. -1 when the
 * key is repeated or the value is not an address and a port.
 */
static int read_agent_control(const char *path)
{
	FILE *fp;
	char line[1024];
	char host[INET_ADDRSTRLEN];
	int found = 0;
	int port = 0;

	memset(&agent_control, 0, sizeof agent_control);
	agent_control_on = 0;
	host[0] = '\0';
	fp = fopen(path, "r");
	if (fp == NULL) {
		if (errno == ENOENT)
			return 0;
		note("cannot read %s: %s\n", path, strerror(errno));
		return -1;
	}
	while (fgets(line, sizeof line, fp) != NULL) {
		char *p = line;
		char *eq;
		char *value;
		char *colon;
		char *end = NULL;
		long n;
		struct in_addr addr;

		while (*p == ' ' || *p == '\t')
			p++;
		if (*p == '\0' || *p == '#' || *p == '\n')
			continue;
		eq = strchr(p, '=');
		if (eq == NULL)
			continue;
		*eq = '\0';
		if (strcmp(p, "agent-control") != 0)
			continue;
		if (found) {
			note("bad agent-control in %s\n", path);
			fclose(fp);
			return -1;
		}
		value = eq + 1;
		value[strcspn(value, "\r\n")] = '\0';
		colon = strrchr(value, ':');
		if (colon == NULL || colon == value || colon[1] == '\0') {
			note("bad agent-control in %s\n", path);
			fclose(fp);
			return -1;
		}
		*colon = '\0';
		if (strlen(value) >= sizeof host || inet_pton(AF_INET, value, &addr) != 1) {
			note("bad agent-control in %s\n", path);
			fclose(fp);
			return -1;
		}
		errno = 0;
		n = strtol(colon + 1, &end, 10);
		if (errno != 0 || end == NULL || *end != '\0' || n < 1 || n > 65535) {
			note("bad agent-control in %s\n", path);
			fclose(fp);
			return -1;
		}
		memcpy(host, value, strlen(value) + 1);
		port = (int)n;
		agent_control.sin_family = AF_INET;
		agent_control.sin_addr = addr;
		agent_control.sin_port = htons((uint16_t)port);
		found = 1;
	}
	if (ferror(fp)) {
		note("cannot read %s: %s\n", path, strerror(errno));
		fclose(fp);
		return -1;
	}
	fclose(fp);
	agent_control_on = found;
	if (found)
		note("agent control %s:%d\n", host, port);
	else
		note("agent control: none\n");
	return 0;
}

/* 0 when ruleset_name is readable. A missing key, a missing file,
 * a second line, an empty value, or a value that does not fit is
 * refused. flush, simulation_trace, and pause are left unread. A
 * repeated line of an unread key is not an error.
 * root_store_location is read by read_root_store. The parent sets
 * this process's working directory to the game directory. The
 * ruleset name is checked against the exports by the caller.
 */
static int read_ruleset_name(const char *path, char *chosen, size_t chosen_cap)
{
	FILE *fp;
	char line[1024];
	int name_found = 0;

	if (chosen_cap < 2)
		return -1;
	chosen[0] = '\0';
	fp = fopen(path, "r");
	if (fp == NULL) {
		if (errno == ENOENT)
			note("bad ruleset_name in %s\n", path);
		else
			note("cannot read %s: %s\n", path, strerror(errno));
		return -1;
	}
	while (fgets(line, sizeof line, fp) != NULL) {
		char *p = line;
		char *eq;
		char *value;
		size_t n;

		while (*p == ' ' || *p == '\t')
			p++;
		if (*p == '\0' || *p == '#' || *p == '\n')
			continue;
		eq = strchr(p, '=');
		if (eq == NULL)
			continue;
		*eq = '\0';
		value = eq + 1;
		value[strcspn(value, "\r\n")] = '\0';
		if (strcmp(p, "ruleset_name") != 0)
			continue;
		if (name_found) {
			note("bad ruleset_name in %s\n", path);
			fclose(fp);
			return -1;
		}
		n = strlen(value);
		if (n == 0 || n >= chosen_cap) {
			note("bad ruleset_name in %s\n", path);
			fclose(fp);
			return -1;
		}
		memcpy(chosen, value, n + 1);
		name_found = 1;
	}
	if (ferror(fp)) {
		note("cannot read %s: %s\n", path, strerror(errno));
		fclose(fp);
		return -1;
	}
	fclose(fp);
	if (!name_found) {
		note("bad ruleset_name in %s\n", path);
		return -1;
	}
	return 0;
}

/* 0 when root_store_location is one directory component, 1..64
 * bytes. A missing key, a second line, an empty value, a longer
 * value, or a value proto_store_name_ok rejects fails startup the
 * same way a bad ruleset_name does. The store directory is not
 * opened. flush stays unread.
 */
static int read_root_store(const char *path)
{
	FILE *fp;
	char line[1024];
	int found = 0;

	root_store_location[0] = '\0';
	root_store_len = 0;
	fp = fopen(path, "r");
	if (fp == NULL) {
		if (errno == ENOENT)
			note("bad root_store_location in %s\n", path);
		else
			note("cannot read %s: %s\n", path, strerror(errno));
		return -1;
	}
	while (fgets(line, sizeof line, fp) != NULL) {
		char *p = line;
		char *eq;
		char *value;
		size_t n;

		while (*p == ' ' || *p == '\t')
			p++;
		if (*p == '\0' || *p == '#' || *p == '\n')
			continue;
		eq = strchr(p, '=');
		if (eq == NULL)
			continue;
		*eq = '\0';
		value = eq + 1;
		value[strcspn(value, "\r\n")] = '\0';
		if (strcmp(p, "root_store_location") != 0)
			continue;
		if (found) {
			note("bad root_store_location in %s\n", path);
			fclose(fp);
			return -1;
		}
		n = strlen(value);
		if (n == 0 || n > PROTO_TEAM_NAME_MAX ||
		    !proto_store_name_ok((const uint8_t *)value, (uint8_t)n)) {
			note("bad root_store_location in %s\n", path);
			fclose(fp);
			return -1;
		}
		memcpy(root_store_location, value, n + 1);
		root_store_len = (uint8_t)n;
		found = 1;
	}
	if (ferror(fp)) {
		note("cannot read %s: %s\n", path, strerror(errno));
		fclose(fp);
		return -1;
	}
	fclose(fp);
	if (!found) {
		note("bad root_store_location in %s\n", path);
		return -1;
	}
	return 0;
}

#ifndef COMMUNICATION_TEST
int main(int argc, char **argv)
{
	sigset_t block;
	pthread_t sig_thr;
	pthread_t log_thr;
	pthread_t idle_thr;
	struct proto_control_region *region;
	int supervisor = -1;
	int control = -1;
	int queue_fd = -1;
	int scaffold_fd = -1;
	int listen_fd = -1;
	int bus_read = -1;
	int bus_write = -1;
	const char *port = NULL;
	const char *catalog_text = NULL;
	const char *config_path = NULL;
	char chosen[64];
	int i;

	setvbuf(stdout, NULL, _IOLBF, 0);
	setvbuf(stderr, NULL, _IOLBF, 0);
	sigemptyset(&block);
	sigaddset(&block, SIGHUP);
	sigaddset(&block, SIGTERM);
	sigaddset(&block, SIGINT);
	sigaddset(&block, SIGCHLD);
	if (pthread_sigmask(SIG_BLOCK, &block, NULL) != 0) {
		note("cannot block signals\n");
		return 1;
	}
	if (prctl(PR_SET_PDEATHSIG, SIGTERM) != 0) {
		note("PDEATHSIG: %s\n", strerror(errno));
		return 1;
	}
	if (getppid() == 1) {
		note("parent is gone\n");
		return 1;
	}
	signal(SIGPIPE, SIG_IGN);

	for (i = 1; i < argc; i++) {
		if (strcmp(argv[i], "--supervisor-fd") == 0 && i + 1 < argc) {
			supervisor = need_fd(argv[++i]);
		} else if (strcmp(argv[i], "--control-fd") == 0 && i + 1 < argc) {
			control = need_fd(argv[++i]);
		} else if (strcmp(argv[i], "--map-fd") == 0) {
			usage();
			return 2;
		} else if (strcmp(argv[i], "--queue-fd") == 0 && i + 1 < argc) {
			queue_fd = need_fd(argv[++i]);
		} else if (strcmp(argv[i], "--scaffold-fd") == 0 && i + 1 < argc) {
			scaffold_fd = need_fd(argv[++i]);
		} else if (strcmp(argv[i], "--listen-fd") == 0 && i + 1 < argc) {
			listen_fd = need_fd(argv[++i]);
		} else if (strcmp(argv[i], "--port") == 0 && i + 1 < argc) {
			port = argv[++i];
		} else if (strcmp(argv[i], "--database") == 0 && i + 1 < argc) {
			game_database = argv[++i];
		} else if (strcmp(argv[i], "--catalog-id") == 0 && i + 1 < argc) {
			catalog_text = argv[++i];
		} else if (strcmp(argv[i], "--config") == 0 && i + 1 < argc) {
			config_path = argv[++i];
		} else if (strcmp(argv[i], "--cnf") == 0 && i + 1 < argc) {
			comm_cnf = argv[++i];
		} else if (strcmp(argv[i], "--bus-read-fd") == 0 && i + 1 < argc) {
			bus_read = need_fd(argv[++i]);
		} else if (strcmp(argv[i], "--bus-write-fd") == 0 && i + 1 < argc) {
			bus_write = need_fd(argv[++i]);
		} else {
			usage();
			return 2;
		}
	}
	if (supervisor < 0 || control < 0 || listen_fd < 0 || port == NULL ||
	    port[0] == '\0' || game_database == NULL || !ident_ok(game_database) ||
	    catalog_text == NULL || parse_catalog(catalog_text, &catalog_id) != 0 ||
	    config_path == NULL || config_path[0] == '\0' ||
	    (bus_read < 0) != (bus_write < 0)) {
		usage();
		return 2;
	}
	if (bus_read >= 0 && bus_open(bus_read, bus_write) != 0) {
		note("message ring was not opened\n");
		return 1;
	}
	set_log_game(config_path);
	note_build();
	if (read_ruleset_name(config_path, chosen, sizeof chosen) != 0)
		return 1;
	if (read_root_store(config_path) != 0)
		return 1;
	if (read_agent_control(config_path) != 0)
		return 1;
	ruleset = match_ruleset(chosen);
	if (ruleset == NULL) {
		note("bad ruleset_name in %s\n", config_path);
		return 1;
	}
	if (mysql_library_init(0, NULL, NULL) != 0) {
		note("mysql init failed\n");
		return 1;
	}
	if (pthread_create(&sig_thr, NULL, signal_thread, NULL) != 0) {
		note("signal thread failed\n");
		return 1;
	}
	if (pthread_create(&log_thr, NULL, logging_thread, NULL) != 0) {
		note("logging thread failed\n");
		return 1;
	}
	if (pthread_create(&idle_thr, NULL, idle_thread, NULL) != 0) {
		note("idle thread failed\n");
		return 1;
	}
	region = map_region(control);
	if (region == NULL || wait_ready(region) != 0) {
		note("control region: %s\n",
			region == NULL ? strerror(errno) : "bad region");
		return 1;
	}
	if (region->map_count > 1) {
		note("map: bad region\n");
		return 1;
	}
	if (region->map_count == 1) {
		if (queue_fd != 9 || scaffold_fd != 16) {
			note("map: bad region\n");
			return 1;
		}
		if (map_scaffold(scaffold_fd, region->map[0].nbytes) != 0 ||
		    map_slab(queue_fd) != 0) {
			note("map: %s\n", strerror(errno));
			return 1;
		}
	}
	control_region = region;

	pthread_attr_t attr;

	if (pthread_attr_init(&attr) != 0 ||
	    pthread_attr_setdetachstate(&attr, PTHREAD_CREATE_DETACHED) != 0) {
		note("thread attributes failed\n");
		return 1;
	}
	{
		struct timespec pause;
		int waited;

		pause.tv_sec = 0;
		pause.tv_nsec = 100000000L;
		for (waited = 0; waited < 80 && !atomic_load(&active_ready); waited++)
			nanosleep(&pause, NULL);
		if (!atomic_load(&active_ready)) {
			note("active_player was not cleared\n");
			return 1;
		}
	}
	submit_job(JOB_HOSTS, NULL, 0, 0, NULL, NULL, NULL);
	for (;;) {
		int client = accept(listen_fd, NULL, NULL);
		pthread_t thr;
		struct client_arg *box;
		struct handshake_ticket ticket;
		struct timespec start;
		unsigned long long refused = 0;
		char ip[46];
		char why[64];

		if (client < 0) {
			if (errno == EINTR || errno == ECONNABORTED)
				continue;
			note("accept: %s\n", strerror(errno));
			return 1;
		}
		fcntl(client, F_SETFD, FD_CLOEXEC);
		if (clock_gettime(CLOCK_MONOTONIC, &start) != 0) {
			note("login clock failed\n");
			close(client);
			continue;
		}
		peer_addr(client, ip, sizeof ip);
		if (handshake_take(ip[0] != '\0' ? ip : NULL, &ticket, &refused) != 0) {
			if (snprintf(why, sizeof why, "handshake full %llu", refused) < 0)
				snprintf(why, sizeof why, "handshake full");
			note_refused(client, why, 0);
			close(client);
			continue;
		}
		box = malloc(sizeof *box);
		if (box == NULL) {
			note("handshake was not started\n");
			handshake_release(&ticket);
			close(client);
			continue;
		}
		box->fd = client;
		box->ticket = ticket;
		box->start = start;
		if (pthread_create(&thr, &attr, client_thread, box) != 0) {
			note("connection thread failed\n");
			free(box);
			handshake_release(&ticket);
			close(client);
		}
	}
}
#else
static int claim_fails;

static void claim_expect(int cond, const char *what)
{
	if (cond)
		return;
	fprintf(stderr, "fail: %s\n", what);
	claim_fails++;
}

static int write_all(int fd, const void *buf, size_t n)
{
	const unsigned char *p = buf;

	while (n > 0) {
		ssize_t wrote = write(fd, p, n);

		if (wrote < 0) {
			if (errno == EINTR)
				continue;
			return -1;
		}
		p += (size_t)wrote;
		n -= (size_t)wrote;
	}
	return 0;
}

static int read_all(int fd, void *buf, size_t n)
{
	unsigned char *p = buf;

	while (n > 0) {
		ssize_t got = read(fd, p, n);

		if (got == 0)
			return -1;
		if (got < 0) {
			if (errno == EINTR)
				continue;
			return -1;
		}
		p += (size_t)got;
		n -= (size_t)got;
	}
	return 0;
}

static uint32_t claim_qlen(void)
{
	struct proto_action_queue *queue = &queue_slab->leaf[0].queue;

	return queue->write_index - queue->read_index;
}

static struct proto_action *claim_qslot(uint32_t index)
{
	struct proto_action_queue *queue = &queue_slab->leaf[0].queue;

	return &queue->slot[(queue->read_index + index) % PROTO_QUEUE_CAP];
}

/* Leaf 0 is present and empty. CLAIM and an unpublished unit step
 * both enqueue there. test_legal ignores the image bytes.
 */
static int claim_install_map(void)
{
	size_t images_off = (size_t)proto_scaffold_images_off();
	size_t stride = proto_scaffold_stride(sizeof(struct proto_map6_chunk) +
						sizeof(struct proto_map6_cell));
	size_t bytes = images_off + stride;
	unsigned char *base;
	struct proto_scaffold_mem_hdr *hdr;
	struct proto_scaffold_leaf *leaf;
	struct proto_map6_chunk *chunk;
	static struct proto_queue_slab slab;

	if (proto_queue_slab_init(&slab) != 0)
		return -1;
	queue_slab = &slab;
	base = calloc(1, bytes);
	if (base == NULL)
		return -1;
	hdr = (struct proto_scaffold_mem_hdr *)base;
	hdr->magic = PROTO_SCAFFOLD_MEM_MAGIC;
	hdr->version = (uint16_t)PROTO_SCAFFOLD_MEM_VERSION;
	hdr->side = 1;
	hdr->leaves_wide = 1;
	hdr->worker_count = 1;
	hdr->leaf_count = 1;
	hdr->stride = (uint32_t)stride;
	hdr->images_off = images_off;
	leaf = (struct proto_scaffold_leaf *)(base + sizeof *hdr);
	leaf->sequence = 2;
	leaf->present = 1;
	leaf->front = 0;
	leaf->owner = 0;
	chunk = (struct proto_map6_chunk *)(base + images_off);
	chunk->magic = PROTO_MAP6_MAGIC;
	chunk->version = (uint16_t)PROTO_MAP6_VERSION;
	chunk->cell_count = 1;
	chunk->object_count = 0;
	scaffold_base = base;
	scaffold_bytes = bytes;
	return 0;
}

static int test_legal(const struct proto_map_chunk *image, uint64_t observer, uint16_t *ids,
		      uint32_t *count)
{
	(void)image;
	(void)observer;
	if (ids == NULL || count == NULL || *count < 2)
		return -1;
	ids[0] = (uint16_t)PROTO_ACTION_W;
	ids[1] = (uint16_t)PROTO_ACTION_CLAIM;
	*count = 2;
	return 0;
}

static int peer_send(int fd, uint16_t action, uint64_t actor, uint64_t target, uint32_t reserved1)
{
	struct proto_frame frame;
	struct proto_view_command cmd;

	memset(&frame, 0, sizeof frame);
	memset(&cmd, 0, sizeof cmd);
	frame.magic = PROTO_VIEW_MAGIC;
	frame.version = (uint16_t)PROTO_LAYOUT_VERSION;
	frame.type = (uint16_t)PROTO_VIEW_COMMAND;
	frame.nbytes = (uint32_t)sizeof cmd;
	cmd.action.action_id = action;
	cmd.action.actor_id = actor;
	cmd.action.target_id = target;
	cmd.action.reserved1 = reserved1;
	cmd.action.token_len = 1;
	cmd.action.resume_token[0] = 't';
	if (write_all(fd, &frame, sizeof frame) != 0 || write_all(fd, &cmd, sizeof cmd) != 0)
		return -1;
	return 0;
}

static int roster_readable(int fd)
{
	struct pollfd p;

	memset(&p, 0, sizeof p);
	p.fd = fd;
	p.events = POLLIN;
	if (poll(&p, 1, 0) < 0)
		return -1;
	return (p.revents & POLLIN) != 0;
}

static void roster_reset(int slot, uint32_t caste)
{
	memset(&conns[slot], 0, sizeof conns[slot]);
	conns[slot].on = 1;
	conns[slot].agent = 1;
	conns[slot].registered = 1;
	conns[slot].caste_id = caste;
}

static void roster_expect_quiet(int fd, const char *what)
{
	claim_expect(roster_readable(fd) == 0, what);
}

static void roster_expect_op(int fd, uint32_t op, uint64_t actor, uint64_t object, const char *what)
{
	struct proto_frame frame;
	struct proto_view_roster body;

	claim_expect(read_all(fd, &frame, sizeof frame) == 0, what);
	claim_expect(frame.type == (uint16_t)PROTO_VIEW_ROSTER &&
			     frame.nbytes == (uint32_t)sizeof body,
		     what);
	claim_expect(read_all(fd, &body, sizeof body) == 0, what);
	claim_expect(body.op == op && body.actor_id == actor && body.object_id == object, what);
}

/* A missed copy of the leaf that held the body is not a death.
 * A copy that succeeded still is. A body in the merged list is born
 * and records that leaf even when some other leaf failed.
 */
static void roster_copy_cases(void)
{
	const int slot = 2;
	const uint32_t caste = 4;
	const uint64_t actor = PROTO_UNIT_ACTOR_BASE + 9ull;
	const uint64_t object = 1037;
	struct proto_map_object born;
	uint32_t born_leaf = 12;
	int sv[2];

	sv[0] = -1;
	sv[1] = -1;
	if (socketpair(AF_UNIX, SOCK_STREAM, 0, sv) != 0) {
		claim_expect(0, "roster socketpair");
		return;
	}

	roster_reset(slot, caste);
	conns[slot].admitted[0].actor_id = actor;
	conns[slot].admitted[0].object_id = object;
	conns[slot].admitted[0].have_leaf = 1;
	conns[slot].admitted[0].leaf = 0;
	claim_expect(emit_roster(sv[0], slot, NULL, NULL, 0, 1u << 0) == 0, "missed leaf");
	roster_expect_quiet(sv[1], "missed leaf stays quiet");
	claim_expect(conns[slot].admitted[0].actor_id == actor && conns[slot].admitted_n == 1,
		     "missed leaf keeps the actor");

	roster_reset(slot, caste);
	conns[slot].admitted[0].actor_id = actor;
	conns[slot].admitted[0].object_id = object;
	conns[slot].admitted[0].have_leaf = 1;
	conns[slot].admitted[0].leaf = 0;
	claim_expect(emit_roster(sv[0], slot, NULL, NULL, 0, 0) == 0, "copied leaf");
	roster_expect_op(sv[1], PROTO_ROSTER_DEATH, actor, object, "copied leaf deaths");
	claim_expect(conns[slot].admitted[0].actor_id == 0 && conns[slot].admitted[0].have_leaf == 0,
		     "copied leaf clears the slot");

	roster_reset(slot, caste);
	conns[slot].admitted[0].actor_id = actor;
	conns[slot].admitted[0].object_id = object;
	conns[slot].admitted[0].have_leaf = 1;
	conns[slot].admitted[0].leaf = 0;
	claim_expect(emit_roster(sv[0], slot, NULL, NULL, 0, 1u << 1) == 0, "other leaf failed");
	roster_expect_op(sv[1], PROTO_ROSTER_DEATH, actor, object, "other leaf still deaths");
	claim_expect(conns[slot].admitted[0].actor_id == 0, "other leaf clears the slot");

	roster_reset(slot, caste);
	conns[slot].admitted[0].actor_id = actor;
	conns[slot].admitted[0].object_id = object;
	claim_expect(emit_roster(sv[0], slot, NULL, NULL, 0, 1u << 3) == 0, "unstamped");
	roster_expect_quiet(sv[1], "unstamped stays quiet");
	claim_expect(conns[slot].admitted[0].actor_id == actor, "unstamped keeps the actor");

	roster_reset(slot, caste);
	memset(&born, 0, sizeof born);
	born.object_id = object;
	born.actor_id = actor;
	born.caste_id = caste;
	claim_expect(emit_roster(sv[0], slot, &born, &born_leaf, 1, 1u << 0) == 0,
		     "birth during a miss");
	roster_expect_op(sv[1], PROTO_ROSTER_BIRTH, actor, object, "birth during a miss");
	claim_expect(conns[slot].admitted[0].actor_id == actor &&
			     conns[slot].admitted[0].have_leaf == 1 &&
			     conns[slot].admitted[0].leaf == 12,
		     "birth records the leaf");

	close(sv[0]);
	close(sv[1]);
	memset(&conns[slot], 0, sizeof conns[slot]);
}

static int offer_row(const struct stitch_offers *offers, uint16_t id, uint64_t entity,
		     int32_t x, int32_t y)
{
	uint16_t i;
	uint16_t t;

	for (i = 0; i < offers->count; i++) {
		if (offers->rows[i].action_id != id)
			continue;
		for (t = 0; t < offers->rows[i].target_count; t++) {
			const struct proto_afford_target *tg = &offers->rows[i].targets[t];

			if (tg->entity_id == entity && tg->x == x && tg->y == y)
				return 1;
		}
	}
	return 0;
}

static int offer_id(const struct stitch_offers *offers, uint16_t id)
{
	uint16_t i;

	for (i = 0; i < offers->count; i++) {
		if (offers->rows[i].action_id == id)
			return 1;
	}
	return 0;
}

/* A step and a later scan can share a seq when the scan was queued
 * on another leaf. The scan is still delivered. The step is not sent
 * a second time.
 */
static void test_reused_scan_seq(void)
{
	struct proto_map6_result step;
	struct proto_map6_result scan;
	static const char step_tok[] = "player:23";
	static const char scan_tok[] = "player:62";

	memset(&step, 0, sizeof step);
	memset(&scan, 0, sizeof scan);
	step.seq = 10;
	step.actor_id = 2;
	step.action_id = (uint16_t)PROTO_ACTION_A;
	step.result_code = (uint16_t)PROTO_RESULT_OK;
	step.token_len = (uint16_t)(sizeof step_tok - 1u);
	memcpy(step.resume_token, step_tok, step.token_len);
	scan = step;
	scan.action_id = (uint16_t)PROTO_ACTION_SCAN;
	scan.token_len = (uint16_t)(sizeof scan_tok - 1u);
	memset(scan.resume_token, 0, sizeof scan.resume_token);
	memcpy(scan.resume_token, scan_tok, scan.token_len);
	result_ring_clear(0);
	claim_expect(!result_was_sent(0, 12, &step), "a new step is delivered");
	result_mark_sent(0, 12, &step);
	claim_expect(result_was_sent(0, 12, &step), "that step is not sent again");
	claim_expect(!result_was_sent(0, 12, &scan), "a scan reusing the seq is delivered");
	result_mark_sent(0, 12, &scan);
	claim_expect(result_was_sent(0, 12, &scan), "that scan is not sent again");
	claim_expect(result_was_sent(0, 12, &step), "the earlier step stays remembered");
}

/* Actor at (10, 0), hall one cell south across the leaf edge. */
static void test_stitch_offers(void)
{
	struct proto_map_object self;
	struct proto_map_object shown[3];
	struct proto_map6_pub pubs[3];
	struct proto_map6_cell cells[PROTO_VIEW6_CELLS];
	struct proto_map6_cargo_pack actor_pack;
	struct proto_map6_cargo_pack hall_pack;
	const struct proto_map6_cargo_pack *pp[2];
	struct stitch_offers offers;
	uint16_t ids[4];
	uint32_t n;

	memset(&self, 0, sizeof self);
	memset(shown, 0, sizeof shown);
	memset(pubs, 0, sizeof pubs);
	memset(cells, 0, sizeof cells);
	memset(&actor_pack, 0, sizeof actor_pack);
	memset(&hall_pack, 0, sizeof hall_pack);
	self.object_id = 1013;
	self.actor_id = PROTO_UNIT_ACTOR_BASE + 1013ull;
	self.x = 10;
	self.y = 0;
	self.designation_id = RULESET6_KIND_UNIT;
	actor_pack.account_id = self.actor_id;
	actor_pack.count = 1;
	actor_pack.cap = PROTO_MAP6_CARGO_CAP;
	actor_pack.items[0].object_id = 1052;
	actor_pack.items[0].designation_id = RULESET6_KIND_MEAT;
	actor_pack.items[0].quantity = 1;
	hall_pack.account_id = proto_cargo_container_key(1049);
	hall_pack.count = 0;
	hall_pack.cap = PROTO_MAP6_CARGO_CAP;
	shown[0].object_id = 1049;
	shown[0].x = 9;
	shown[0].y = -1;
	shown[0].designation_id = RULESET6_KIND_HALL;
	shown[1].object_id = 1100;
	shown[1].x = 10;
	shown[1].y = 1;
	shown[1].designation_id = RULESET6_KIND_DEER;
	pubs[1].quantity = 5;
	pp[0] = &actor_pack;
	pp[1] = &hall_pack;
	build_offers(&self, 10, 0, 0, cells, shown, pubs, 2, pp, 2, &offers);
	claim_expect(offer_row(&offers, (uint16_t)PROTO_ACTION_DEPOSIT, 1052, 9, -1),
		     "deposit names the meat at the hall");
	claim_expect(offer_row(&offers, (uint16_t)PROTO_ACTION_HARVEST, 1100, 10, 1),
		     "deer with quantity is harvest");
	claim_expect(!offer_id(&offers, (uint16_t)PROTO_ACTION_ATTACK),
		     "a corpse is not an attack");

	build_offers(&self, 10, 0, 0, cells, shown, pubs, 2, pp, 1, &offers);
	claim_expect(!offer_id(&offers, (uint16_t)PROTO_ACTION_DEPOSIT),
		     "a hall with no pack is not a deposit");
	claim_expect(offer_id(&offers, (uint16_t)PROTO_ACTION_HARVEST),
		     "harvest does not need the hall pack");

	shown[2].object_id = 1050;
	shown[2].x = 11;
	shown[2].y = 0;
	shown[2].designation_id = RULESET6_KIND_HALL;
	build_offers(&self, 10, 0, 0, cells, shown, pubs, 3, pp, 2, &offers);
	claim_expect(!offer_id(&offers, (uint16_t)PROTO_ACTION_DEPOSIT),
		     "a pack-less neighbor blocks deposit");

	pubs[1].quantity = INT32_MIN;
	build_offers(&self, 10, 0, 0, cells, shown, pubs, 2, pp, 2, &offers);
	claim_expect(!offer_id(&offers, (uint16_t)PROTO_ACTION_HARVEST),
		     "quantity absent is not harvest");
	pubs[1].quantity = 5;
	actor_pack.count = PROTO_MAP6_CARGO_CAP;
	build_offers(&self, 10, 0, 0, cells, shown, pubs, 2, pp, 2, &offers);
	claim_expect(!offer_id(&offers, (uint16_t)PROTO_ACTION_HARVEST),
		     "a full pack is not harvest");

	ids[0] = (uint16_t)PROTO_ACTION_W;
	ids[1] = (uint16_t)PROTO_ACTION_HARVEST;
	ids[2] = (uint16_t)PROTO_ACTION_DEPOSIT;
	n = replace_verbs(ids, 3, NULL);
	claim_expect(n == 3 && ids[2] == (uint16_t)PROTO_ACTION_DEPOSIT, "null offers keep the leaf");
	memset(&offers, 0, sizeof offers);
	offers.count = 1;
	offers.rows[0].action_id = (uint16_t)PROTO_ACTION_HARVEST;
	offers.rows[0].target_count = 1;
	n = replace_verbs(ids, 3, &offers);
	claim_expect(n == 2 && ids[0] == (uint16_t)PROTO_ACTION_W &&
			     ids[1] == (uint16_t)PROTO_ACTION_HARVEST,
		     "deposit is replaced by the window");
}

static void put_body(struct proto_map_object *obj, uint64_t id, int32_t x, int32_t y,
		     uint32_t kind, int living)
{
	memset(obj, 0, sizeof *obj);
	obj->object_id = id;
	obj->x = x;
	obj->y = y;
	obj->designation_id = kind;
	if (living)
		obj->agent_mark = 1;
}

/* A player or a kind-40 unit sees each other living body within
 * Chebyshev 1. Pause, a corpse, an empty create, a hall, a far
 * body, a carried body, and the attacker herself stay off the row.
 * replace_verbs leaves attack on the ruleset list.
 */
static void test_attack_offers(void)
{
	struct proto_map_object self;
	struct proto_map_object shown[12];
	struct proto_map6_cell cells[PROTO_VIEW6_CELLS];
	struct stitch_offers offers;
	uint16_t ids[4];
	uint32_t n;
	uint32_t nshown;

	memset(&self, 0, sizeof self);
	memset(shown, 0, sizeof shown);
	memset(cells, 0, sizeof cells);
	self.object_id = PROTO_PLAYER_OBJECT_BASE + 70ull;
	self.x = 10;
	self.y = 0;
	self.designation_id = RULESET6_KIND_PLAYER;
	self.agent_mark = 1;
	nshown = 0;
	put_body(&shown[nshown++], self.object_id, 10, 0, RULESET6_KIND_PLAYER, 1);
	put_body(&shown[nshown++], 2001, 10, 1, RULESET6_KIND_DEER_LIVE, 1);
	put_body(&shown[nshown++], 2002, 11, 0, RULESET6_KIND_DEER, 0);
	put_body(&shown[nshown++], 2003, 9, 0, RULESET6_KIND_DEER_LIVE, 0);
	put_body(&shown[nshown++], 2004, 10, -1, RULESET6_KIND_HALL, 0);
	put_body(&shown[nshown++], 2005, 11, 1, 90u, 1);
	put_body(&shown[nshown++], 2006, 12, 0, RULESET6_KIND_UNIT, 1);
	put_body(&shown[nshown++], PROTO_PLAYER_OBJECT_BASE + 71ull, 9, 1, RULESET6_KIND_PLAYER, 1);
	put_body(&shown[nshown++], 2007, 10, 1, RULESET6_KIND_DEER_LIVE, 1);
	shown[nshown - 1].flags = (uint32_t)PROTO_OBJECT_CARRIED;
	put_body(&shown[nshown++], 2008, 10, 0, RULESET6_KIND_MEAT, 0);
	put_body(&shown[nshown++], 2009, 10, 0, RULESET6_KIND_UNIT, 1);
	put_body(&shown[nshown++], 2010, 11, -1, RULESET6_KIND_DEAD_PLAYER, 1);

	build_offers(&self, 10, 0, 0, cells, shown, NULL, nshown, NULL, 0, &offers);
	claim_expect(offer_row(&offers, (uint16_t)PROTO_ACTION_ATTACK, 2001, 10, 1),
		     "a live deer is an attack");
	claim_expect(offer_row(&offers, (uint16_t)PROTO_ACTION_ATTACK, 2005, 11, 1),
		     "a live bear is an attack");
	claim_expect(offer_row(&offers, (uint16_t)PROTO_ACTION_ATTACK,
			       PROTO_PLAYER_OBJECT_BASE + 71ull, 9, 1),
		     "another player is an attack");
	claim_expect(offer_row(&offers, (uint16_t)PROTO_ACTION_ATTACK, 2009, 10, 0),
		     "a body on her cell is an attack");
	claim_expect(!offer_row(&offers, (uint16_t)PROTO_ACTION_ATTACK, self.object_id, 10, 0),
		     "she is not her own attack");
	claim_expect(!offer_row(&offers, (uint16_t)PROTO_ACTION_ATTACK, 2002, 11, 0),
		     "a corpse is not an attack");
	claim_expect(!offer_row(&offers, (uint16_t)PROTO_ACTION_ATTACK, 2003, 9, 0),
		     "an empty create is not an attack");
	claim_expect(!offer_row(&offers, (uint16_t)PROTO_ACTION_ATTACK, 2004, 10, -1),
		     "a hall is not an attack");
	claim_expect(!offer_row(&offers, (uint16_t)PROTO_ACTION_ATTACK, 2006, 12, 0),
		     "a far body is not an attack");
	claim_expect(!offer_row(&offers, (uint16_t)PROTO_ACTION_ATTACK, 2007, 10, 1),
		     "a carried body is not an attack");
	claim_expect(!offer_row(&offers, (uint16_t)PROTO_ACTION_ATTACK, 2008, 10, 0),
		     "meat is not an attack");
	claim_expect(!offer_row(&offers, (uint16_t)PROTO_ACTION_ATTACK, 2010, 11, -1),
		     "an odd kind is not an attack");

	build_offers(&self, 10, 0, (uint32_t)PROTO_MAP_PAUSED, cells, shown, NULL, nshown, NULL, 0,
		     &offers);
	claim_expect(!offer_id(&offers, (uint16_t)PROTO_ACTION_ATTACK),
		     "pause omits attack");

	self.flags = (uint32_t)PROTO_OBJECT_GM;
	build_offers(&self, 10, 0, (uint32_t)PROTO_MAP_PAUSED, cells, shown, NULL, nshown, NULL, 0,
		     &offers);
	claim_expect(!offer_id(&offers, (uint16_t)PROTO_ACTION_ATTACK),
		     "a paused game master has no attack");
	claim_expect(offer_id(&offers, (uint16_t)PROTO_ACTION_DEATH),
		     "death stays on the game-master list");

	self.flags = 0;
	self.designation_id = RULESET6_KIND_DEAD_PLAYER;
	build_offers(&self, 10, 0, 0, cells, shown, NULL, nshown, NULL, 0, &offers);
	claim_expect(!offer_id(&offers, (uint16_t)PROTO_ACTION_ATTACK),
		     "a dead player has no attack");

	self.designation_id = RULESET6_KIND_DEER_LIVE;
	self.agent_mark = 1;
	build_offers(&self, 10, 0, 0, cells, shown, NULL, nshown, NULL, 0, &offers);
	claim_expect(!offer_id(&offers, (uint16_t)PROTO_ACTION_ATTACK),
		     "a deer is not offered attack");

	self.designation_id = RULESET6_KIND_UNIT;
	self.object_id = 3000;
	self.actor_id = PROTO_UNIT_ACTOR_BASE + 3000ull;
	build_offers(&self, 10, 0, 0, cells, shown, NULL, nshown, NULL, 0, &offers);
	claim_expect(offer_row(&offers, (uint16_t)PROTO_ACTION_ATTACK, 2001, 10, 1),
		     "a unit is offered attack");

	ids[0] = (uint16_t)PROTO_ACTION_W;
	ids[1] = (uint16_t)PROTO_ACTION_ATTACK;
	ids[2] = (uint16_t)PROTO_ACTION_HARVEST;
	ids[3] = (uint16_t)PROTO_ACTION_DEPOSIT;
	memset(&offers, 0, sizeof offers);
	offers.count = 1;
	offers.rows[0].action_id = (uint16_t)PROTO_ACTION_HARVEST;
	offers.rows[0].target_count = 1;
	n = replace_verbs(ids, 4, &offers);
	claim_expect(n == 3 && ids[0] == (uint16_t)PROTO_ACTION_W &&
			     ids[1] == (uint16_t)PROTO_ACTION_ATTACK &&
			     ids[2] == (uint16_t)PROTO_ACTION_HARVEST,
		     "attack stays on the ruleset list");
}

int main(void)
{
	struct proto_control_region *region;
	static const struct sim_ruleset test_ruleset = {
		.version = SIM_RULESET_VERSION,
		.name = "test",
		.legal_actions = test_legal,
	};
	uint64_t account = PROTO_AGENT_ACTOR_BASE + 1ull;
	uint64_t unit = PROTO_UNIT_ACTOR_BASE + 9ull;
	struct proto_action *slot;
	struct proto_frame frame;
	struct proto_view_rejection rej;
	int sv[2];
	uint32_t seq = 0;
	int rc;

	region = calloc(1, sizeof *region);
	claim_expect(region != NULL, "region");
	if (region == NULL)
		return 1;
	claim_expect(proto_control_region_init(region, 0) == 0, "region init");
	control_region = region;
	claim_expect(claim_install_map() == 0, "scaffold");
	ruleset = &test_ruleset;

	conns[0].on = 1;
	conns[0].agent = 1;
	claim_expect(finish_registration(0, 0, account) == 0, "memory load");
	claim_expect(claim_qlen() == 0, "memory load queues nothing");
	claim_expect(finish_registration(0, 7, account) == 0, "caste registration");
	claim_expect(claim_qlen() == 1, "registration queues one slot");
	slot = claim_qslot(0);
	claim_expect(slot->action_id == (uint16_t)PROTO_ACTION_CLAIM, "claim action");
	claim_expect(slot->target_id == 7, "claim caste");
	claim_expect(slot->actor_id == account, "claim actor");
	claim_expect(slot->reserved1 == (uint32_t)account, "claim owner");
	claim_expect(slot->x == 0 && slot->y == 0 && slot->token_len == 0, "claim empty fields");
	conns[1].on = 1;
	claim_expect(finish_registration(1, 7, account) != 0, "caste already held");
	claim_expect(claim_qlen() == 1, "second registration queues nothing");

	conns[0].admitted[0].actor_id = unit;
	claim_expect(socketpair(AF_UNIX, SOCK_STREAM, 0, sv) == 0, "socketpair");
	claim_expect(peer_send(sv[1], (uint16_t)PROTO_ACTION_W, unit, 0, 0) == 0, "send step");
	rc = take_command(sv[0], 0, account, &seq);
	claim_expect(rc == TAKE_QUEUED, "step queued");
	claim_expect(claim_qlen() == 2, "step takes a slot");
	claim_expect(claim_qslot(1)->action_id == (uint16_t)PROTO_ACTION_W, "step action");
	claim_expect(peer_send(sv[1], (uint16_t)PROTO_ACTION_CLAIM, unit, 99, 99) == 0,
		     "send claim");
	rc = take_command(sv[0], 0, account, &seq);
	claim_expect(rc == TAKE_REFUSED, "peer claim refused");
	claim_expect(claim_qlen() == 2, "peer claim queues nothing");
	slot = claim_qslot(0);
	claim_expect(slot->action_id == (uint16_t)PROTO_ACTION_CLAIM &&
			     slot->reserved1 == (uint32_t)account && slot->target_id == 7,
		     "registration slot holds");
	claim_expect(read_all(sv[1], &frame, sizeof frame) == 0, "reject frame");
	claim_expect(frame.type == (uint16_t)PROTO_VIEW_REJECT &&
			     frame.nbytes == (uint32_t)sizeof rej,
		     "reject type");
	claim_expect(read_all(sv[1], &rej, sizeof rej) == 0, "reject body");
	claim_expect(rej.reason == (uint16_t)PROTO_VIEW_REJECT_NOT_ALLOWED &&
			     rej.action_id == (uint32_t)PROTO_ACTION_CLAIM,
		     "reject not allowed");
	close(sv[0]);
	close(sv[1]);
	roster_copy_cases();
	test_reused_scan_seq();
	test_stitch_offers();
	test_attack_offers();
	free(region);
	if (claim_fails != 0) {
		fprintf(stderr, "%d failed\n", claim_fails);
		return 1;
	}
	printf("claim_test ok\n");
	return 0;
}
#endif
