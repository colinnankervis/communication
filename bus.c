/* Communication end of the two message rings.
 * One thread posts comm → message and pulls message → comm.
 * Session threads queue a viewport and forward what comes back.
 * With no rings open, every call does nothing.
 */

#include "bus.h"
#include "message/bus.h"
#include "region/region.h"

#include <pthread.h>
#include <stdatomic.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <time.h>

#define BUS_INBOX 8u
/* Posts waiting for the bus thread to copy them onto the ring. */
#define BUS_OUT 128u
/* One pending window per publisher. A burst of one caste fits,
 * and a newer window for that publisher replaces the old one.
 * A distinct publisher past this cap is dropped and counted.
 */
#define BUS_VIEWS 128u

struct bus_view {
	int used;
	uint32_t source_type;
	uint64_t source_id;
	uint64_t publisher;
	unsigned char *bytes;
	uint32_t length;
};

struct bus_slot {
	int on;
	int team_map;
	uint32_t login_type;
	uint64_t login_id;
	uint32_t team_id;
	struct bus_view view[BUS_VIEWS];
	unsigned char *chat[BUS_INBOX];
	uint32_t chat_len[BUS_INBOX];
	uint32_t chat_n;
	uint64_t actors[PROTO_ACTOR_CAP];
	uint32_t actor_n;
	unsigned char *desire[BUS_INBOX];
	uint32_t desire_len[BUS_INBOX];
	uint32_t desire_n;
	unsigned char *inspect[BUS_INBOX];
	uint32_t inspect_len[BUS_INBOX];
	uint32_t inspect_n;
	unsigned char *request[BUS_INBOX];
	uint32_t request_len[BUS_INBOX];
	uint32_t request_n;
};

struct bus_out {
	uint32_t type;
	uint32_t team_id;
	uint32_t length;
	unsigned char *bytes;
};

static struct bus_slot slots[PROTO_CONTROL_REGION_SESSION_CAP];
static struct bus_out outq[BUS_OUT];
static uint32_t out_head;
static uint32_t out_n;
static pthread_mutex_t bus_mu = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t bus_cv = PTHREAD_COND_INITIALIZER;
static pthread_t bus_thr;
static atomic_int bus_stop;
static int bus_on;
static void *read_ring;
static void *write_ring;
static atomic_uint_fast64_t viewport_drops;

/* One row per login. pending means message has not yet been told want. */
struct sub_note {
	int used;
	int pending;
	int have_ack;
	uint32_t login_type;
	uint64_t login_id;
	uint32_t want;
	uint32_t acked;
};

static struct sub_note subs[PROTO_CONTROL_REGION_SESSION_CAP];

_Static_assert(sizeof(struct proto_msg_route) +
		       PROTO_VIEW_MAX_OBJECTS * sizeof(struct proto_map_object) +
		       PROTO_VIEW_MAX_OBJECTS * sizeof(struct proto_msg_name) +
		       sizeof(struct proto_msg_slot) <=
		   PROTO_MSG_SLOT,
	       "viewport fits in a ring slot");

static void slot_clear(struct bus_slot *slot)
{
	uint32_t i;

	for (i = 0; i < BUS_VIEWS; i++)
		free(slot->view[i].bytes);
	for (i = 0; i < slot->chat_n; i++)
		free(slot->chat[i]);
	for (i = 0; i < slot->desire_n; i++)
		free(slot->desire[i]);
	for (i = 0; i < slot->inspect_n; i++)
		free(slot->inspect[i]);
	for (i = 0; i < slot->request_n; i++)
		free(slot->request[i]);
	memset(slot, 0, sizeof *slot);
}

static void count_drop(void)
{
	atomic_fetch_add_explicit(&viewport_drops, 1, memory_order_relaxed);
}

/* Caller holds bus_mu. The same publisher keeps one slot. A newer
 * copy replaces the bytes. A new publisher past BUS_VIEWS is counted.
 */
static int enqueue_view(struct bus_slot *slot, const unsigned char *payload, uint32_t length)
{
	struct proto_msg_route route;
	unsigned char *copy;
	uint32_t i;
	uint32_t free_at = BUS_VIEWS;

	if (payload == NULL || length < sizeof route) {
		count_drop();
		return -1;
	}
	memcpy(&route, payload, sizeof route);
	for (i = 0; i < BUS_VIEWS; i++) {
		struct bus_view *view = &slot->view[i];

		if (!view->used) {
			if (free_at == BUS_VIEWS)
				free_at = i;
			continue;
		}
		if (view->source_type != route.source_type || view->source_id != route.source_id ||
		    view->publisher != route.win.publisher)
			continue;
		copy = malloc(length == 0 ? 1 : length);
		if (copy == NULL) {
			count_drop();
			return -1;
		}
		if (length != 0)
			memcpy(copy, payload, length);
		free(view->bytes);
		view->bytes = copy;
		view->length = length;
		return 0;
	}
	if (free_at == BUS_VIEWS) {
		count_drop();
		return -1;
	}
	copy = malloc(length == 0 ? 1 : length);
	if (copy == NULL) {
		count_drop();
		return -1;
	}
	if (length != 0)
		memcpy(copy, payload, length);
	slot->view[free_at].used = 1;
	slot->view[free_at].source_type = route.source_type;
	slot->view[free_at].source_id = route.source_id;
	slot->view[free_at].publisher = route.win.publisher;
	slot->view[free_at].bytes = copy;
	slot->view[free_at].length = length;
	return 0;
}

uint64_t bus_viewport_drops(void)
{
	return atomic_load_explicit(&viewport_drops, memory_order_relaxed);
}

static int enqueue_chat(struct bus_slot *slot, const unsigned char *payload, uint32_t length)
{
	unsigned char *copy;

	if (slot->chat_n >= BUS_INBOX)
		return -1;
	copy = malloc(length == 0 ? 1 : length);
	if (copy == NULL)
		return -1;
	if (length != 0)
		memcpy(copy, payload, length);
	slot->chat[slot->chat_n] = copy;
	slot->chat_len[slot->chat_n] = length;
	slot->chat_n++;
	return 0;
}

static int enqueue_list(unsigned char **q, uint32_t *lens, uint32_t *n,
			const unsigned char *payload, uint32_t length)
{
	unsigned char *copy;

	if (*n >= BUS_INBOX)
		return -1;
	copy = malloc(length == 0 ? 1 : length);
	if (copy == NULL)
		return -1;
	if (length != 0)
		memcpy(copy, payload, length);
	q[*n] = copy;
	lens[*n] = length;
	(*n)++;
	return 0;
}

static uint32_t login_team(uint32_t login_type, uint64_t login_id, uint32_t prefer)
{
	uint32_t team = 0;
	int prefer_live = 0;
	uint32_t i;

	for (i = 0; i < PROTO_CONTROL_REGION_SESSION_CAP; i++) {
		if (!slots[i].on || slots[i].login_type != login_type || slots[i].login_id != login_id)
			continue;
		if (prefer != 0 && slots[i].team_id == prefer)
			prefer_live = 1;
		if (slots[i].team_id != 0)
			team = slots[i].team_id;
	}
	if (prefer_live)
		return prefer;
	return team;
}

/* 1 when a subscribe is waiting. Caller holds bus_mu. */
static int queue_login(uint32_t login_type, uint64_t login_id, uint32_t prefer)
{
	struct sub_note *row = NULL;
	struct sub_note *free_row = NULL;
	uint32_t want;
	uint32_t i;

	if (login_id == 0 || (login_type != 1u && login_type != 2u))
		return 0;
	want = login_team(login_type, login_id, prefer);
	for (i = 0; i < PROTO_CONTROL_REGION_SESSION_CAP; i++) {
		if (subs[i].used && subs[i].login_type == login_type && subs[i].login_id == login_id)
			row = &subs[i];
		else if (!subs[i].used && free_row == NULL)
			free_row = &subs[i];
	}
	if (row == NULL) {
		if (want == 0 || free_row == NULL)
			return 0;
		row = free_row;
		memset(row, 0, sizeof *row);
		row->used = 1;
		row->login_type = login_type;
		row->login_id = login_id;
	}
	if (!row->have_ack && want == 0) {
		memset(row, 0, sizeof *row);
		return 0;
	}
	if (row->have_ack && row->acked == want) {
		row->want = want;
		row->pending = 0;
		return 0;
	}
	row->want = want;
	row->pending = 1;
	return 1;
}

static int take_sub(uint32_t *login_type, uint64_t *login_id, uint32_t *team)
{
	uint32_t i;

	for (i = 0; i < PROTO_CONTROL_REGION_SESSION_CAP; i++) {
		if (!subs[i].used || !subs[i].pending)
			continue;
		*login_type = subs[i].login_type;
		*login_id = subs[i].login_id;
		*team = subs[i].want;
		return 1;
	}
	return 0;
}

static void ack_sub(uint32_t login_type, uint64_t login_id, uint32_t team)
{
	uint32_t i;

	for (i = 0; i < PROTO_CONTROL_REGION_SESSION_CAP; i++) {
		struct sub_note *row = &subs[i];

		if (!row->used || !row->pending)
			continue;
		if (row->login_type != login_type || row->login_id != login_id || row->want != team)
			continue;
		row->acked = team;
		row->have_ack = 1;
		row->pending = 0;
		if (team == 0)
			memset(row, 0, sizeof *row);
		return;
	}
}

static void deliver(const unsigned char *payload, uint32_t length, uint32_t team)
{
	struct proto_msg_route route;
	uint32_t i;

	if (length < sizeof route)
		return;
	memcpy(&route, payload, sizeof route);
	pthread_mutex_lock(&bus_mu);
	for (i = 0; i < PROTO_CONTROL_REGION_SESSION_CAP; i++) {
		struct bus_slot *slot = &slots[i];

		if (!slot->on || !slot->team_map || slot->team_id != team)
			continue;
		if (slot->login_type != route.dest_type || slot->login_id != route.dest_id)
			continue;
		/* The publishing session already sent its window. A
		 * colliding slot index on another login still receives
		 * the copy.
		 */
		if (i == route.source_slot && slot->login_type == route.source_type &&
		    slot->login_id == route.source_id)
			continue;
		(void)enqueue_view(slot, payload, length);
	}
	pthread_mutex_unlock(&bus_mu);
}

/* dest 0/0 addresses every bound player session. Any other dest matches
 * one player login. A caste slot is login_type 2 and is never a copy.
 * The bytes queued are the chat record, without the destination header.
 */
static void deliver_chat(const unsigned char *payload, uint32_t length)
{
	struct proto_msg_chat_dest dest;
	struct proto_chat chat;
	const unsigned char *body;
	uint32_t body_n;
	uint32_t i;

	if (length < sizeof dest + sizeof chat)
		return;
	memcpy(&dest, payload, sizeof dest);
	body = payload + sizeof dest;
	body_n = length - (uint32_t)sizeof dest;
	if (body_n < sizeof chat || body_n > sizeof chat + PROTO_CHAT_MAX)
		return;
	memcpy(&chat, body, sizeof chat);
	if (chat.reserved1 != 0 || chat.reserved2 != 0 ||
	    (uint32_t)sizeof chat + (uint32_t)chat.text_len != body_n)
		return;
	pthread_mutex_lock(&bus_mu);
	for (i = 0; i < PROTO_CONTROL_REGION_SESSION_CAP; i++) {
		struct bus_slot *slot = &slots[i];
		int match;

		if (!slot->on || slot->login_type != 1u)
			continue;
		if (dest.dest_type == 0 && dest.dest_id == 0)
			match = 1;
		else
			match = slot->login_type == dest.dest_type &&
				slot->login_id == dest.dest_id;
		if (match)
			(void)enqueue_chat(slot, body, body_n);
	}
	pthread_mutex_unlock(&bus_mu);
}

/* The queued bytes are the public record. team_map is not a gate.
 * A body or account that is not on a live slot is not queued.
 */
static void deliver_record(const unsigned char *payload, uint32_t length, int inspect)
{
	const unsigned char *body;
	uint32_t body_n;
	uint64_t id;
	uint32_t i;

	if (length < sizeof(struct proto_msg_chat_dest))
		return;
	body = payload + sizeof(struct proto_msg_chat_dest);
	body_n = length - (uint32_t)sizeof(struct proto_msg_chat_dest);
	if (inspect) {
		struct proto_inspect_view view;

		if (!proto_inspect_open(body, body_n, &view))
			return;
		id = view.to_account;
	} else {
		struct proto_desire_view view;

		if (!proto_desire_open(body, body_n, &view))
			return;
		id = view.to_actor_id;
	}
	if (id == 0)
		return;
	pthread_mutex_lock(&bus_mu);
	for (i = 0; i < PROTO_CONTROL_REGION_SESSION_CAP; i++) {
		struct bus_slot *slot = &slots[i];
		int match = 0;
		uint32_t a;

		if (!slot->on)
			continue;
		if (inspect) {
			match = slot->login_type == 1u && slot->login_id == id;
		} else {
			for (a = 0; a < slot->actor_n; a++) {
				if (slot->actors[a] == id) {
					match = 1;
					break;
				}
			}
		}
		if (!match)
			continue;
		if (inspect)
			(void)enqueue_list(slot->inspect, slot->inspect_len, &slot->inspect_n, body,
					   body_n);
		else
			(void)enqueue_list(slot->desire, slot->desire_len, &slot->desire_n, body,
					   body_n);
	}
	pthread_mutex_unlock(&bus_mu);
}

/* The queued bytes are the public request. team_map is not a gate.
 * A body that is not on a live slot is not queued.
 */
static void deliver_request(const unsigned char *payload, uint32_t length)
{
	const unsigned char *body;
	uint32_t body_n;
	uint64_t from_account;
	uint64_t actor_id;
	uint32_t i;

	if (length < sizeof(struct proto_msg_chat_dest))
		return;
	body = payload + sizeof(struct proto_msg_chat_dest);
	body_n = length - (uint32_t)sizeof(struct proto_msg_chat_dest);
	if (!proto_inspect_request_ok(body, body_n) ||
	    !proto_inspect_request_ids(body, body_n, &from_account, &actor_id))
		return;
	(void)from_account;
	if (actor_id == 0)
		return;
	pthread_mutex_lock(&bus_mu);
	for (i = 0; i < PROTO_CONTROL_REGION_SESSION_CAP; i++) {
		struct bus_slot *slot = &slots[i];
		uint32_t a;
		int match = 0;

		if (!slot->on)
			continue;
		for (a = 0; a < slot->actor_n; a++) {
			if (slot->actors[a] == actor_id) {
				match = 1;
				break;
			}
		}
		if (!match)
			continue;
		(void)enqueue_list(slot->request, slot->request_len, &slot->request_n, body,
				   body_n);
	}
	pthread_mutex_unlock(&bus_mu);
}

static void *bus_main(void *unused)
{
	(void)unused;
	while (!atomic_load(&bus_stop)) {
		struct bus_out item;
		struct proto_msg_subscribe sub;
		uint32_t sub_type = 0;
		uint64_t sub_id = 0;
		uint32_t sub_team = 0;
		int have_sub = 0;
		int have = 0;

		pthread_mutex_lock(&bus_mu);
		have_sub = take_sub(&sub_type, &sub_id, &sub_team);
		if (!have_sub && out_n == 0) {
			struct timespec ts;

			if (clock_gettime(CLOCK_REALTIME, &ts) == 0) {
				ts.tv_nsec += 1000000L;
				if (ts.tv_nsec >= 1000000000L) {
					ts.tv_sec++;
					ts.tv_nsec -= 1000000000L;
				}
				pthread_cond_timedwait(&bus_cv, &bus_mu, &ts);
			}
			have_sub = take_sub(&sub_type, &sub_id, &sub_team);
		}
		if (!have_sub && out_n > 0) {
			item = outq[out_head];
			out_head = (out_head + 1u) % BUS_OUT;
			out_n--;
			memset(&outq[out_head == 0 ? BUS_OUT - 1u : out_head - 1u], 0,
			       sizeof outq[0]);
			have = 1;
		}
		pthread_mutex_unlock(&bus_mu);
		if (have_sub) {
			memset(&sub, 0, sizeof sub);
			sub.login_type = sub_type;
			sub.login_id = sub_id;
			if (proto_msg_post(write_ring, PROTO_MSG_TYPE_SUBSCRIBE, sub_team, &sub,
					   sizeof sub) != 0) {
				struct timespec pause;

				pause.tv_sec = 0;
				pause.tv_nsec = 1000000L;
				nanosleep(&pause, NULL);
			} else {
				pthread_mutex_lock(&bus_mu);
				ack_sub(sub_type, sub_id, sub_team);
				pthread_mutex_unlock(&bus_mu);
			}
		} else if (have) {
			(void)proto_msg_post(write_ring, item.type, item.team_id, item.bytes,
					     item.length);
			free(item.bytes);
		}
		for (;;) {
			unsigned char payload[PROTO_MSG_SLOT];
			uint32_t type = 0;
			uint32_t team = 0;
			uint32_t length = 0;
			int rc;

			rc = proto_msg_pull(read_ring, &type, &team, payload, sizeof payload,
					    &length);
			if (rc == 0)
				break;
			if (rc < 0)
				continue;
			if (type == PROTO_MSG_TYPE_CHAT) {
				deliver_chat(payload, length);
				continue;
			}
			if (type == PROTO_MSG_TYPE_DESIRE) {
				deliver_record(payload, length, 0);
				continue;
			}
			if (type == PROTO_MSG_TYPE_INSPECT) {
				deliver_record(payload, length, 1);
				continue;
			}
			if (type == PROTO_MSG_TYPE_INSPECT_REQUEST) {
				deliver_request(payload, length);
				continue;
			}
			if (type != PROTO_MSG_TYPE_VIEWPORT || team == 0)
				continue;
			deliver(payload, length, team);
		}
	}
	return NULL;
}

static int map_ring(int fd, void **out)
{
	struct stat st;
	void *mem;
	struct proto_msg_ring head;

	if (fstat(fd, &st) != 0 || st.st_size < (off_t)PROTO_MSG_BYTES)
		return -1;
	mem = mmap(NULL, PROTO_MSG_BYTES, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
	if (mem == MAP_FAILED)
		return -1;
	memcpy(&head, mem, sizeof head);
	if (head.magic != PROTO_MSG_MAGIC || head.version != PROTO_MSG_VERSION ||
	    head.slot_count != PROTO_MSG_SLOTS || head.slot_bytes != PROTO_MSG_SLOT) {
		munmap(mem, PROTO_MSG_BYTES);
		return -1;
	}
	*out = mem;
	return 0;
}

void bus_admin_read(uint32_t *current, uint32_t *max_occ, uint32_t *last,
		    uint32_t *capacity)
{
	struct proto_msg_ring *head = write_ring;
	uint32_t post;
	uint32_t pull;
	uint32_t occ;

	if (current != NULL)
		*current = 0;
	if (max_occ != NULL)
		*max_occ = 0;
	if (last != NULL)
		*last = 0;
	if (capacity != NULL)
		*capacity = 0;
	if (head == NULL)
		return;
	post = atomic_load_explicit((_Atomic uint32_t *)&head->post, memory_order_acquire);
	pull = atomic_load_explicit((_Atomic uint32_t *)&head->pull, memory_order_acquire);
	occ = post - pull;
	if (occ > PROTO_MSG_SLOTS)
		occ = PROTO_MSG_SLOTS;
	if (current != NULL)
		*current = occ;
	if (max_occ != NULL)
		*max_occ = atomic_load_explicit((_Atomic uint32_t *)&head->max_occupancy,
						memory_order_acquire);
	if (last != NULL)
		*last = atomic_load_explicit((_Atomic uint32_t *)&head->last_threshold,
					     memory_order_acquire);
	if (capacity != NULL)
		*capacity = PROTO_MSG_SLOTS;
}

void bus_admin_set_threshold(uint32_t threshold)
{
	struct proto_msg_ring *head = write_ring;

	if (head == NULL)
		return;
	atomic_store_explicit((_Atomic uint32_t *)&head->last_threshold, threshold,
			      memory_order_release);
}

int bus_open(int read_fd, int write_fd)
{
	if (bus_on)
		return 0;
	if (map_ring(read_fd, &read_ring) != 0)
		return -1;
	if (map_ring(write_fd, &write_ring) != 0) {
		munmap(read_ring, PROTO_MSG_BYTES);
		read_ring = NULL;
		return -1;
	}
	atomic_store(&bus_stop, 0);
	if (pthread_create(&bus_thr, NULL, bus_main, NULL) != 0) {
		munmap(read_ring, PROTO_MSG_BYTES);
		munmap(write_ring, PROTO_MSG_BYTES);
		read_ring = NULL;
		write_ring = NULL;
		return -1;
	}
	bus_on = 1;
	return 0;
}

void bus_bind(uint32_t slot, uint32_t login_type, uint64_t login_id, uint32_t team_id, int team_map)
{
	int wake = 0;
	int old_on = 0;
	uint32_t old_type = 0;
	uint64_t old_id = 0;

	if (!bus_on || slot >= PROTO_CONTROL_REGION_SESSION_CAP)
		return;
	pthread_mutex_lock(&bus_mu);
	if (slots[slot].on) {
		old_on = 1;
		old_type = slots[slot].login_type;
		old_id = slots[slot].login_id;
	}
	slot_clear(&slots[slot]);
	slots[slot].on = 1;
	slots[slot].team_map = team_map ? 1 : 0;
	slots[slot].login_type = login_type;
	slots[slot].login_id = login_id;
	slots[slot].team_id = team_id;
	if (old_on && (old_type != login_type || old_id != login_id))
		wake |= queue_login(old_type, old_id, 0);
	wake |= queue_login(login_type, login_id, team_id);
	if (wake)
		pthread_cond_signal(&bus_cv);
	pthread_mutex_unlock(&bus_mu);
}

void bus_unbind(uint32_t slot)
{
	int wake = 0;
	int old_on = 0;
	uint32_t old_type = 0;
	uint64_t old_id = 0;

	if (!bus_on || slot >= PROTO_CONTROL_REGION_SESSION_CAP)
		return;
	pthread_mutex_lock(&bus_mu);
	if (slots[slot].on) {
		old_on = 1;
		old_type = slots[slot].login_type;
		old_id = slots[slot].login_id;
	}
	slot_clear(&slots[slot]);
	if (old_on)
		wake = queue_login(old_type, old_id, 0);
	if (wake)
		pthread_cond_signal(&bus_cv);
	pthread_mutex_unlock(&bus_mu);
}

void bus_note_actor(uint32_t slot, uint64_t actor_id)
{
	struct bus_slot *s;
	uint32_t i;

	if (!bus_on || actor_id == 0 || slot >= PROTO_CONTROL_REGION_SESSION_CAP)
		return;
	pthread_mutex_lock(&bus_mu);
	s = &slots[slot];
	if (!s->on) {
		pthread_mutex_unlock(&bus_mu);
		return;
	}
	for (i = 0; i < s->actor_n; i++) {
		if (s->actors[i] == actor_id) {
			pthread_mutex_unlock(&bus_mu);
			return;
		}
	}
	if (s->actor_n < PROTO_ACTOR_CAP)
		s->actors[s->actor_n++] = actor_id;
	pthread_mutex_unlock(&bus_mu);
}

void bus_clear_actor(uint32_t slot, uint64_t actor_id)
{
	struct bus_slot *s;
	uint32_t i;

	if (!bus_on || actor_id == 0 || slot >= PROTO_CONTROL_REGION_SESSION_CAP)
		return;
	pthread_mutex_lock(&bus_mu);
	s = &slots[slot];
	for (i = 0; i < s->actor_n; i++) {
		if (s->actors[i] != actor_id)
			continue;
		s->actor_n--;
		s->actors[i] = s->actors[s->actor_n];
		s->actors[s->actor_n] = 0;
		break;
	}
	pthread_mutex_unlock(&bus_mu);
}

void bus_clear_actors(uint32_t slot)
{
	if (!bus_on || slot >= PROTO_CONTROL_REGION_SESSION_CAP)
		return;
	pthread_mutex_lock(&bus_mu);
	slots[slot].actor_n = 0;
	memset(slots[slot].actors, 0, sizeof slots[slot].actors);
	pthread_mutex_unlock(&bus_mu);
}

int bus_actor_dest(uint64_t actor_id, uint32_t *login_type, uint64_t *login_id)
{
	uint32_t i;
	uint32_t a;

	if (!bus_on || actor_id == 0 || login_type == NULL || login_id == NULL)
		return 0;
	pthread_mutex_lock(&bus_mu);
	for (i = 0; i < PROTO_CONTROL_REGION_SESSION_CAP; i++) {
		struct bus_slot *s = &slots[i];

		if (!s->on)
			continue;
		for (a = 0; a < s->actor_n; a++) {
			if (s->actors[a] != actor_id)
				continue;
			*login_type = s->login_type;
			*login_id = s->login_id;
			pthread_mutex_unlock(&bus_mu);
			return 1;
		}
	}
	pthread_mutex_unlock(&bus_mu);
	return 0;
}

int bus_account_dest(uint64_t account, uint32_t *login_type, uint64_t *login_id)
{
	uint32_t i;

	if (!bus_on || account == 0 || login_type == NULL || login_id == NULL)
		return 0;
	pthread_mutex_lock(&bus_mu);
	for (i = 0; i < PROTO_CONTROL_REGION_SESSION_CAP; i++) {
		struct bus_slot *s = &slots[i];

		if (!s->on || s->login_type != 1u || s->login_id != account)
			continue;
		*login_type = s->login_type;
		*login_id = s->login_id;
		pthread_mutex_unlock(&bus_mu);
		return 1;
	}
	pthread_mutex_unlock(&bus_mu);
	return 0;
}

static void fill_name(struct proto_msg_name *dst, uint64_t object_id,
		      const struct proto_map6_pub *pubs, uint32_t npub)
{
	uint32_t i;

	memset(dst, 0, sizeof *dst);
	if (pubs == NULL)
		return;
	for (i = 0; i < npub; i++) {
		if (pubs[i].object_id != object_id)
			continue;
		if (pubs[i].name_len == 0 || pubs[i].name_len > PROTO_MAP6_NAME_MAX)
			return;
		dst->name_len = pubs[i].name_len;
		memcpy(dst->name, pubs[i].name, pubs[i].name_len);
		return;
	}
}

int bus_publish(uint32_t slot, const struct proto_view6_window *win,
		const struct proto_map6_cell *cells, const struct proto_map_object *objs,
		uint32_t nobj, const struct proto_map6_pub *pubs, uint32_t npub,
		uint64_t generation, uint64_t sim_tick, const struct proto_msg_pack *packs,
		uint32_t npack)
{
	struct proto_msg_route route;
	unsigned char *packed;
	uint32_t team_id;
	uint32_t login_type;
	uint64_t login_id;
	uint32_t length;
	uint32_t i;
	size_t need;
	size_t limit;

	if (!bus_on || win == NULL || cells == NULL || slot >= PROTO_CONTROL_REGION_SESSION_CAP)
		return 0;
	if (nobj > PROTO_VIEW_MAX_OBJECTS)
		nobj = PROTO_VIEW_MAX_OBJECTS;
	if (nobj > 0 && objs == NULL)
		return 0;
	if (packs == NULL)
		npack = 0;
	if (npack > 32u)
		npack = 32u;
	pthread_mutex_lock(&bus_mu);
	if (!slots[slot].on || !slots[slot].team_map || slots[slot].team_id == 0) {
		pthread_mutex_unlock(&bus_mu);
		return 0;
	}
	team_id = slots[slot].team_id;
	login_type = slots[slot].login_type;
	login_id = slots[slot].login_id;
	pthread_mutex_unlock(&bus_mu);

	need = proto_msg_viewport_base(nobj);
	limit = PROTO_MSG_SLOT - sizeof(struct proto_msg_slot);
	while (npack > 0 &&
	       need + sizeof(struct proto_msg_pack_hdr) +
		       (size_t)npack * sizeof(struct proto_msg_pack) >
		   limit)
		npack--;
	if (npack > 0)
		need += sizeof(struct proto_msg_pack_hdr) +
			(size_t)npack * sizeof(struct proto_msg_pack);
	if (need > limit)
		return 0;
	packed = malloc(need);
	if (packed == NULL)
		return 0;
	memset(&route, 0, sizeof route);
	route.dest_type = 0;
	route.source_slot = slot;
	route.dest_id = 0;
	route.source_id = login_id;
	route.source_type = login_type;
	route.nobj = nobj;
	route.generation = generation;
	route.sim_tick = sim_tick;
	route.win = *win;
	memcpy(route.cells, cells, sizeof route.cells);
	memcpy(packed, &route, sizeof route);
	if (nobj != 0) {
		struct proto_map_object *out_objs =
			(struct proto_map_object *)(packed + sizeof route);
		struct proto_msg_name *out_names =
			(struct proto_msg_name *)(out_objs + nobj);

		memcpy(out_objs, objs, (size_t)nobj * sizeof *out_objs);
		for (i = 0; i < nobj; i++)
			fill_name(&out_names[i], objs[i].object_id, pubs, npub);
	}
	if (npack > 0) {
		struct proto_msg_pack_hdr hdr;
		unsigned char *suf = packed + proto_msg_viewport_base(nobj);

		memset(&hdr, 0, sizeof hdr);
		hdr.count = npack;
		memcpy(suf, &hdr, sizeof hdr);
		memcpy(suf + sizeof hdr, packs, (size_t)npack * sizeof *packs);
	}
	length = (uint32_t)need;

	pthread_mutex_lock(&bus_mu);
	if (!slots[slot].on || !slots[slot].team_map || slots[slot].team_id != team_id ||
	    slots[slot].login_id != login_id || slots[slot].login_type != login_type) {
		pthread_mutex_unlock(&bus_mu);
		free(packed);
		return 0;
	}
	for (i = 0; i < PROTO_CONTROL_REGION_SESSION_CAP; i++) {
		if (i == slot || !slots[i].on || !slots[i].team_map)
			continue;
		if (slots[i].login_type != login_type || slots[i].login_id != login_id)
			continue;
		if (slots[i].team_id != team_id)
			continue;
		(void)enqueue_view(&slots[i], packed, length);
	}
	if (out_n < BUS_OUT) {
		uint32_t at = (out_head + out_n) % BUS_OUT;

		outq[at].type = PROTO_MSG_TYPE_VIEWPORT;
		outq[at].team_id = team_id;
		outq[at].length = length;
		outq[at].bytes = packed;
		out_n++;
		packed = NULL;
		pthread_cond_signal(&bus_cv);
	} else {
		count_drop();
	}
	pthread_mutex_unlock(&bus_mu);
	free(packed);
	return 0;
}

int bus_apply(uint32_t slot,
	      int (*on_viewport)(void *ctx, const unsigned char *payload, uint32_t length),
	      void *ctx)
{
	unsigned char *inbox[BUS_VIEWS];
	uint32_t lens[BUS_VIEWS];
	uint32_t n = 0;
	uint32_t i;
	int bad = 0;

	if (!bus_on || slot >= PROTO_CONTROL_REGION_SESSION_CAP)
		return 0;
	pthread_mutex_lock(&bus_mu);
	if (slots[slot].on && slots[slot].team_map) {
		for (i = 0; i < BUS_VIEWS; i++) {
			if (!slots[slot].view[i].used)
				continue;
			inbox[n] = slots[slot].view[i].bytes;
			lens[n] = slots[slot].view[i].length;
			slots[slot].view[i].bytes = NULL;
			slots[slot].view[i].length = 0;
			slots[slot].view[i].used = 0;
			n++;
		}
	}
	pthread_mutex_unlock(&bus_mu);
	for (i = 0; i < n; i++) {
		if (on_viewport != NULL &&
		    on_viewport(ctx, inbox[i], lens[i]) != 0)
			bad = 1;
		free(inbox[i]);
	}
	if (bad)
		return -1;
	return 0;
}

int bus_post_chat(uint32_t slot, const void *payload, uint32_t length)
{
	unsigned char *packed;
	uint32_t team_id;

	if (!bus_on || payload == NULL || length == 0 ||
	    slot >= PROTO_CONTROL_REGION_SESSION_CAP)
		return 0;
	if (length > PROTO_MSG_SLOT - sizeof(struct proto_msg_slot))
		return 0;
	pthread_mutex_lock(&bus_mu);
	if (!slots[slot].on) {
		pthread_mutex_unlock(&bus_mu);
		return 0;
	}
	team_id = slots[slot].team_id;
	pthread_mutex_unlock(&bus_mu);
	packed = malloc(length);
	if (packed == NULL)
		return 0;
	memcpy(packed, payload, length);
	pthread_mutex_lock(&bus_mu);
	if (!slots[slot].on) {
		pthread_mutex_unlock(&bus_mu);
		free(packed);
		return 0;
	}
	if (out_n < BUS_OUT) {
		uint32_t at = (out_head + out_n) % BUS_OUT;

		outq[at].type = PROTO_MSG_TYPE_CHAT;
		outq[at].team_id = team_id;
		outq[at].length = length;
		outq[at].bytes = packed;
		out_n++;
		packed = NULL;
		pthread_cond_signal(&bus_cv);
	}
	pthread_mutex_unlock(&bus_mu);
	free(packed);
	return 0;
}

int bus_take_chat(uint32_t slot, void *out, uint32_t cap, uint32_t *length)
{
	unsigned char *copy;
	uint32_t n;
	uint32_t i;

	if (length == NULL || !bus_on || slot >= PROTO_CONTROL_REGION_SESSION_CAP)
		return 0;
	pthread_mutex_lock(&bus_mu);
	if (!slots[slot].on || slots[slot].chat_n == 0) {
		pthread_mutex_unlock(&bus_mu);
		return 0;
	}
	copy = slots[slot].chat[0];
	n = slots[slot].chat_len[0];
	for (i = 1; i < slots[slot].chat_n; i++) {
		slots[slot].chat[i - 1] = slots[slot].chat[i];
		slots[slot].chat_len[i - 1] = slots[slot].chat_len[i];
	}
	slots[slot].chat_n--;
	slots[slot].chat[slots[slot].chat_n] = NULL;
	slots[slot].chat_len[slots[slot].chat_n] = 0;
	pthread_mutex_unlock(&bus_mu);
	if (n > cap || out == NULL) {
		free(copy);
		return -1;
	}
	if (n != 0)
		memcpy(out, copy, n);
	free(copy);
	*length = n;
	return 1;
}

int bus_post_record(uint32_t slot, uint32_t type, const void *payload, uint32_t length)
{
	unsigned char *packed;
	uint32_t team_id;

	if (!bus_on || payload == NULL || length == 0 ||
	    slot >= PROTO_CONTROL_REGION_SESSION_CAP)
		return 0;
	if (type != PROTO_MSG_TYPE_DESIRE && type != PROTO_MSG_TYPE_INSPECT &&
	    type != PROTO_MSG_TYPE_INSPECT_REQUEST)
		return 0;
	if (length > PROTO_MSG_SLOT - sizeof(struct proto_msg_slot))
		return 0;
	pthread_mutex_lock(&bus_mu);
	if (!slots[slot].on) {
		pthread_mutex_unlock(&bus_mu);
		return 0;
	}
	team_id = slots[slot].team_id;
	pthread_mutex_unlock(&bus_mu);
	packed = malloc(length);
	if (packed == NULL)
		return 0;
	memcpy(packed, payload, length);
	pthread_mutex_lock(&bus_mu);
	if (!slots[slot].on) {
		pthread_mutex_unlock(&bus_mu);
		free(packed);
		return 0;
	}
	if (out_n < BUS_OUT) {
		uint32_t at = (out_head + out_n) % BUS_OUT;

		outq[at].type = type;
		outq[at].team_id = team_id;
		outq[at].length = length;
		outq[at].bytes = packed;
		out_n++;
		packed = NULL;
		pthread_cond_signal(&bus_cv);
	}
	pthread_mutex_unlock(&bus_mu);
	free(packed);
	return 0;
}

static int take_list(uint32_t slot, int inspect, void *out, uint32_t cap, uint32_t *length)
{
	unsigned char **q;
	uint32_t *lens;
	uint32_t *count;
	unsigned char *copy;
	uint32_t n;
	uint32_t i;

	if (length == NULL || !bus_on || slot >= PROTO_CONTROL_REGION_SESSION_CAP)
		return 0;
	pthread_mutex_lock(&bus_mu);
	if (!slots[slot].on) {
		pthread_mutex_unlock(&bus_mu);
		return 0;
	}
	if (inspect == 1) {
		q = slots[slot].inspect;
		lens = slots[slot].inspect_len;
		count = &slots[slot].inspect_n;
	} else if (inspect == 2) {
		q = slots[slot].request;
		lens = slots[slot].request_len;
		count = &slots[slot].request_n;
	} else {
		q = slots[slot].desire;
		lens = slots[slot].desire_len;
		count = &slots[slot].desire_n;
	}
	if (*count == 0) {
		pthread_mutex_unlock(&bus_mu);
		return 0;
	}
	copy = q[0];
	n = lens[0];
	for (i = 1; i < *count; i++) {
		q[i - 1] = q[i];
		lens[i - 1] = lens[i];
	}
	(*count)--;
	q[*count] = NULL;
	lens[*count] = 0;
	pthread_mutex_unlock(&bus_mu);
	if (n > cap || out == NULL) {
		free(copy);
		return -1;
	}
	if (n != 0)
		memcpy(out, copy, n);
	free(copy);
	*length = n;
	return 1;
}

int bus_take_desire(uint32_t slot, void *out, uint32_t cap, uint32_t *length)
{
	return take_list(slot, 0, out, cap, length);
}

int bus_take_inspect(uint32_t slot, void *out, uint32_t cap, uint32_t *length)
{
	return take_list(slot, 1, out, cap, length);
}

int bus_take_inspect_request(uint32_t slot, void *out, uint32_t cap, uint32_t *length)
{
	return take_list(slot, 2, out, cap, length);
}
