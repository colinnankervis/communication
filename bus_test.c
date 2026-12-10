/* In-process ring. No database. A sibling session receives the
 * viewport here. Another login receives it only after the slot is
 * copied onto the return ring, which is what the message process does.
 */

#include "bus.h"
#include "message/bus.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <time.h>
#include <unistd.h>

struct ring {
	int fd;
	void *mem;
};

static int failed;

static void expect(int cond, const char *what)
{
	if (cond)
		return;
	fprintf(stderr, "bus_test: %s\n", what);
	failed = 1;
}

static int make_ring(struct ring *ring)
{
	struct proto_msg_ring *head;

	ring->fd = memfd_create("bus-test", 0);
	if (ring->fd < 0)
		return -1;
	if (ftruncate(ring->fd, (off_t)PROTO_MSG_BYTES) != 0)
		return -1;
	ring->mem = mmap(NULL, PROTO_MSG_BYTES, PROT_READ | PROT_WRITE, MAP_SHARED, ring->fd, 0);
	if (ring->mem == MAP_FAILED)
		return -1;
	memset(ring->mem, 0, PROTO_MSG_BYTES);
	head = ring->mem;
	head->magic = PROTO_MSG_MAGIC;
	head->version = PROTO_MSG_VERSION;
	head->slot_count = PROTO_MSG_SLOTS;
	head->slot_bytes = PROTO_MSG_SLOT;
	return 0;
}

static void fill_view(struct proto_view6_window *win, struct proto_map6_cell *cells,
		      struct proto_map_object *obj, struct proto_map6_pub *pub)
{
	uint32_t i;

	memset(win, 0, sizeof *win);
	memset(cells, 0, sizeof(struct proto_map6_cell) * PROTO_VIEW6_CELLS);
	memset(obj, 0, sizeof *obj);
	memset(pub, 0, sizeof *pub);
	win->origin_x = 0;
	win->origin_y = 0;
	win->world_gen = 7;
	for (i = 0; i < PROTO_VIEW6_CELLS; i++) {
		cells[i].x = (int32_t)(i % PROTO_VIEW6_SIDE);
		cells[i].y = (int32_t)(i / PROTO_VIEW6_SIDE);
		cells[i].terrain_id = i == 40 ? 3u : 1u;
		cells[i].watermark = 9;
	}
	obj->object_id = 42;
	obj->x = 4;
	obj->y = 4;
	pub->object_id = 42;
	pub->name_len = 4;
	memcpy(pub->name, "deer", 4);
}

static int wait_pull(void *ring, uint32_t *type, uint32_t *team, unsigned char *payload,
		     uint32_t *length)
{
	int i;

	for (i = 0; i < 1000; i++) {
		struct timespec pause;
		int rc = proto_msg_pull(ring, type, team, payload, PROTO_MSG_SLOT, length);

		if (rc == 1)
			return 1;
		if (rc < 0)
			return -1;
		pause.tv_sec = 0;
		pause.tv_nsec = 1000000L;
		nanosleep(&pause, NULL);
	}
	return 0;
}

static int pull_subscribe(void *ring, uint32_t *login_type, uint64_t *login_id, uint32_t *team)
{
	unsigned char payload[PROTO_MSG_SLOT];
	struct proto_msg_subscribe sub;
	uint32_t type = 0;
	uint32_t got_team = 0;
	uint32_t length = 0;
	int rc = wait_pull(ring, &type, &got_team, payload, &length);

	if (rc != 1 || type != PROTO_MSG_TYPE_SUBSCRIBE || length != sizeof sub)
		return 0;
	memcpy(&sub, payload, sizeof sub);
	if (sub.reserved != 0)
		return 0;
	*login_type = sub.login_type;
	*login_id = sub.login_id;
	*team = got_team;
	return 1;
}

static void drain_out(void *ring)
{
	unsigned char junk[PROTO_MSG_SLOT];
	int quiet = 0;

	while (quiet < 20) {
		struct timespec pause;
		uint32_t type = 0;
		uint32_t team = 0;
		uint32_t n = 0;

		if (proto_msg_pull(ring, &type, &team, junk, PROTO_MSG_SLOT, &n) == 1) {
			quiet = 0;
			continue;
		}
		pause.tv_sec = 0;
		pause.tv_nsec = 1000000L;
		nanosleep(&pause, NULL);
		quiet++;
	}
}

struct seen {
	int calls;
	uint32_t nobj;
	uint16_t terrain0;
	uint16_t terrain40;
	uint64_t object_id;
	uint32_t npack;
	uint64_t pack_id;
	uint32_t pack_count;
};

static int take_view(void *ctx, const unsigned char *payload, uint32_t length)
{
	struct seen *seen = ctx;
	struct proto_msg_route route;
	const struct proto_map_object *objs;
	const struct proto_msg_pack *packs = NULL;
	uint32_t npack = 0;

	if (seen == NULL || payload == NULL || length < sizeof route)
		return 0;
	memcpy(&route, payload, sizeof route);
	if (proto_msg_viewport_ok(payload, length, route.nobj, &npack, &packs) != 0)
		return 0;
	seen->calls++;
	seen->nobj = route.nobj;
	seen->terrain0 = route.cells[0].terrain_id;
	seen->terrain40 = route.cells[40].terrain_id;
	seen->npack = npack;
	if (route.nobj > 0) {
		objs = (const struct proto_map_object *)(payload + sizeof route);
		seen->object_id = objs[0].object_id;
	}
	if (npack > 0 && packs != NULL) {
		seen->pack_id = packs[0].object_id;
		seen->pack_count = packs[0].count;
	}
	return 0;
}

/* 1 a viewport arrived. 0 the inbox stayed empty. -1 the callback failed. */
static int wait_apply(uint32_t slot, struct seen *seen)
{
	int before;
	int i;

	if (seen == NULL)
		return -1;
	before = seen->calls;
	for (i = 0; i < 1000; i++) {
		struct timespec pause;
		int rc = bus_apply(slot, take_view, seen);

		if (rc != 0)
			return rc;
		if (seen->calls != before)
			return 1;
		pause.tv_sec = 0;
		pause.tv_nsec = 1000000L;
		nanosleep(&pause, NULL);
	}
	return 0;
}

int main(void)
{
	struct ring inbound;
	struct ring outbound;
	struct proto_view6_window win;
	struct proto_map6_cell cells[PROTO_VIEW6_CELLS];
	struct proto_map_object obj;
	struct proto_map6_pub pub;
	struct seen sibling;
	struct seen other;
	struct seen clear;
	unsigned char payload[PROTO_MSG_SLOT];
	struct proto_msg_route route;
	const struct proto_msg_name *names;
	uint32_t type = 0;
	uint32_t team = 0;
	uint32_t length = 0;
	int rc;

	if (make_ring(&inbound) != 0 || make_ring(&outbound) != 0)
		return 1;
	if (bus_open(inbound.fd, outbound.fd) != 0)
		return 1;
	fill_view(&win, cells, &obj, &pub);
	bus_bind(0, 1, 2, 1, 1);
	bus_bind(1, 1, 2, 1, 1);
	bus_bind(2, 1, 3, 1, 1);
	bus_bind(3, 1, 4, 1, 0);
	{
		int seen2 = 0;
		int seen3 = 0;
		int seen4 = 0;
		int i;

		for (i = 0; i < 3; i++) {
			uint32_t login_type = 0;
			uint64_t login_id = 0;
			uint32_t sub_team = 0;

			expect(pull_subscribe(outbound.mem, &login_type, &login_id, &sub_team) == 1,
			       "subscribe");
			if (login_type == 1u && login_id == 2u && sub_team == 1u)
				seen2++;
			if (login_type == 1u && login_id == 3u && sub_team == 1u)
				seen3++;
			if (login_type == 1u && login_id == 4u && sub_team == 1u)
				seen4++;
		}
		expect(seen2 == 1 && seen3 == 1 && seen4 == 1, "three logins announced once");
	}
	expect(bus_publish(0, &win, cells, &obj, 1, &pub, 1, 11, 22, NULL, 0) == 0, "publish");
	memset(&sibling, 0, sizeof sibling);
	expect(bus_apply(1, take_view, &sibling) == 0, "sibling apply");
	expect(sibling.calls == 1, "sibling copy");
	expect(sibling.terrain40 == 3u, "sibling terrain");
	expect(sibling.nobj == 1u && sibling.object_id == 42u, "sibling object");
	{
		struct seen waiting;

		memset(&waiting, 0, sizeof waiting);
		expect(bus_apply(2, take_view, &waiting) == 0, "other login waits for the ring");
		expect(waiting.calls == 0, "other login is unchanged");
	}
	expect(bus_publish(3, &win, cells, &obj, 1, &pub, 1, 11, 22, NULL, 0) == 0,
	       "flag clear publish");
	rc = wait_pull(outbound.mem, &type, &team, payload, &length);
	expect(rc == 1, "outbound slot");
	expect(type == PROTO_MSG_TYPE_VIEWPORT && team == 1u, "outbound header");
	expect(length >= sizeof route, "outbound length");
	if (rc == 1 && length >= sizeof route) {
		const struct proto_map_object *objs;

		memcpy(&route, payload, sizeof route);
		objs = (const struct proto_map_object *)(payload + sizeof route);
		names = (const struct proto_msg_name *)(objs + route.nobj);
		expect(route.source_type == 1u && route.source_id == 2u, "source login");
		expect(route.dest_id == 0 && route.dest_type == 0, "unset destination");
		expect(route.nobj == 1u && route.cells[40].terrain_id == 3u, "packed cells");
		expect(length == proto_msg_viewport_base(route.nobj), "old length");
		expect(proto_msg_viewport_ok(payload, length, route.nobj, NULL, NULL) == 0,
		       "old viewport");
		expect(names[0].name_len == 4 && memcmp(names[0].name, "deer", 4) == 0, "packed name");
		expect(proto_msg_pull(outbound.mem, &type, &team, payload, PROTO_MSG_SLOT,
				      &length) == 0,
		       "flag clear did not post");
		route.dest_type = 1;
		route.dest_id = 3;
		memcpy(payload, &route, sizeof route);
		expect(proto_msg_post(inbound.mem, PROTO_MSG_TYPE_VIEWPORT, 1, payload, length) == 0,
		       "return post");
	}
	memset(&other, 0, sizeof other);
	expect(wait_apply(2, &other) == 1, "other login copy");
	expect(other.terrain0 == 1u, "other terrain");
	memset(&clear, 0, sizeof clear);
	if (rc == 1 && length >= sizeof route) {
		struct timespec pause;

		route.dest_id = 4;
		memcpy(payload, &route, sizeof route);
		expect(proto_msg_post(inbound.mem, PROTO_MSG_TYPE_VIEWPORT, 1, payload, length) == 0,
		       "flag clear post");
		pause.tv_sec = 0;
		pause.tv_nsec = 20000000L;
		nanosleep(&pause, NULL);
	}
	expect(bus_apply(3, take_view, &clear) == 0, "flag clear ignores the copy");
	expect(clear.calls == 0, "flag clear map");
	expect(bus_apply(0, NULL, NULL) == 0, "null callback");
	bus_unbind(1);
	{
		unsigned char junk[PROTO_MSG_SLOT];
		uint32_t junk_type = 0;
		uint32_t junk_team = 0;
		uint32_t junk_n = 0;
		struct timespec pause;

		pause.tv_sec = 0;
		pause.tv_nsec = 20000000L;
		nanosleep(&pause, NULL);
		expect(proto_msg_pull(outbound.mem, &junk_type, &junk_team, junk, PROTO_MSG_SLOT,
				      &junk_n) == 0,
		       "one caste unbind posts nothing");
	}
	expect(bus_publish(0, &win, cells, &obj, 1, &pub, 1, 12, 23, NULL, 0) == 0, "second publish");
	expect(bus_apply(1, take_view, &sibling) == 0, "unbound sibling");
	expect(sibling.calls == 1, "unbound sibling gets no copy");
	{
		struct proto_chat chat;
		unsigned char raw[sizeof chat + 2];
		unsigned char back[sizeof(struct proto_msg_chat_dest) + sizeof raw];
		unsigned char got[sizeof raw];
		struct proto_msg_chat_dest dest;
		uint32_t got_n = 0;
		int pulls;

		memset(&chat, 0, sizeof chat);
		chat.from_account = 2;
		chat.scope = PROTO_CHAT_TEAM;
		chat.text_len = 2;
		memcpy(raw, &chat, sizeof chat);
		memcpy(raw + sizeof chat, "hi", 2);
		expect(bus_post_chat(0, raw, sizeof raw) == 0, "post chat");
		type = 0;
		for (pulls = 0; pulls < 4; pulls++) {
			rc = wait_pull(outbound.mem, &type, &team, payload, &length);
			if (rc == 1 && type == PROTO_MSG_TYPE_CHAT)
				break;
		}
		expect(rc == 1 && type == PROTO_MSG_TYPE_CHAT, "outbound chat");
		expect(length == sizeof raw && memcmp(payload, raw, sizeof raw) == 0,
		       "chat posted unchanged");
		memset(&dest, 0, sizeof dest);
		dest.dest_type = 1;
		dest.dest_id = 3;
		memcpy(back, &dest, sizeof dest);
		memcpy(back + sizeof dest, raw, sizeof raw);
		expect(proto_msg_post(inbound.mem, PROTO_MSG_TYPE_CHAT, 1, back,
				      (uint32_t)sizeof dest + (uint32_t)sizeof raw) == 0,
		       "return chat");
		got_n = 0;
		rc = 0;
		for (pulls = 0; pulls < 50 && rc == 0; pulls++) {
			struct timespec pause;

			rc = bus_take_chat(2, got, sizeof got, &got_n);
			pause.tv_sec = 0;
			pause.tv_nsec = 1000000L;
			nanosleep(&pause, NULL);
		}
		expect(rc == 1 && got_n == sizeof raw && memcmp(got, raw, sizeof raw) == 0,
		       "login 3 receives the chat");
		expect(bus_take_chat(0, got, sizeof got, &got_n) == 0, "speaker has no copy");
		expect(bus_take_chat(3, got, sizeof got, &got_n) == 0, "other login has no copy");
		bus_bind(4, 2, 9, 1, 0);
		{
			uint32_t login_type = 0;
			uint64_t login_id = 0;
			uint32_t sub_team = 0;

			expect(pull_subscribe(outbound.mem, &login_type, &login_id, &sub_team) == 1,
			       "caste subscribe");
			expect(login_type == 2u && login_id == 9u && sub_team == 1u, "caste team");
		}
		dest.dest_type = 0;
		dest.dest_id = 0;
		memcpy(back, &dest, sizeof dest);
		expect(proto_msg_post(inbound.mem, PROTO_MSG_TYPE_CHAT, 0, back,
				      (uint32_t)sizeof dest + (uint32_t)sizeof raw) == 0,
		       "world chat");
		rc = 0;
		for (pulls = 0; pulls < 50 && rc == 0; pulls++) {
			struct timespec pause;

			rc = bus_take_chat(3, got, sizeof got, &got_n);
			pause.tv_sec = 0;
			pause.tv_nsec = 1000000L;
			nanosleep(&pause, NULL);
		}
		expect(rc == 1 && got_n == sizeof raw, "flag-clear session receives world");
		expect(bus_take_chat(4, got, sizeof got, &got_n) == 0, "caste has no world chat");
		dest.dest_type = 2;
		dest.dest_id = 9;
		memcpy(back, &dest, sizeof dest);
		expect(proto_msg_post(inbound.mem, PROTO_MSG_TYPE_CHAT, 1, back,
				      (uint32_t)sizeof dest + (uint32_t)sizeof raw) == 0,
		       "team chat addressed to a caste");
		rc = 0;
		for (pulls = 0; pulls < 50; pulls++) {
			struct timespec pause;

			if (bus_take_chat(4, got, sizeof got, &got_n) != 0)
				rc = 1;
			pause.tv_sec = 0;
			pause.tv_nsec = 1000000L;
			nanosleep(&pause, NULL);
		}
		expect(rc == 0, "caste has no team chat");
		dest.dest_type = 1;
		dest.dest_id = 9;
		memcpy(back, &dest, sizeof dest);
		expect(proto_msg_post(inbound.mem, PROTO_MSG_TYPE_CHAT, 0, back,
				      (uint32_t)sizeof dest + (uint32_t)sizeof raw) == 0,
		       "whisper addressed as a player");
		rc = 0;
		for (pulls = 0; pulls < 50; pulls++) {
			struct timespec pause;

			if (bus_take_chat(4, got, sizeof got, &got_n) != 0)
				rc = 1;
			pause.tv_sec = 0;
			pause.tv_nsec = 1000000L;
			nanosleep(&pause, NULL);
		}
		expect(rc == 0, "caste has no whisper");
	}
	{
		unsigned char rec[32];
		unsigned char packed[sizeof(struct proto_msg_chat_dest) + 32];
		unsigned char got[32];
		struct proto_msg_chat_dest dest;
		uint64_t actor = 1001;
		uint64_t account = 15;
		uint32_t rec_n;
		uint32_t got_n = 0;
		int pulls;
		int saw;

		memset(rec, 0, sizeof rec);
		memcpy(rec + 8, &actor, 8);
		rec[16] = 0;
		rec[17] = 1;
		rec[19] = 't';
		rec_n = 24;
		memset(&dest, 0, sizeof dest);
		dest.dest_type = 2;
		dest.dest_id = 9;
		memcpy(packed, &dest, sizeof dest);
		memcpy(packed + sizeof dest, rec, rec_n);
		bus_bind(4, 2, 9, 0, 0);
		{
			uint32_t login_type = 0;
			uint64_t login_id = 0;
			uint32_t sub_team = 0;

			expect(pull_subscribe(outbound.mem, &login_type, &login_id, &sub_team) == 1,
			       "caste clear");
			expect(login_type == 2u && login_id == 9u && sub_team == 0u, "caste team cleared");
		}
		bus_note_actor(4, actor);
		expect(proto_msg_post(inbound.mem, PROTO_MSG_TYPE_DESIRE, 0, packed,
				      (uint32_t)sizeof dest + rec_n) == 0,
		       "desire post");
		rc = 0;
		for (pulls = 0; pulls < 50 && rc == 0; pulls++) {
			struct timespec pause;

			rc = bus_take_desire(4, got, sizeof got, &got_n);
			pause.tv_sec = 0;
			pause.tv_nsec = 1000000L;
			nanosleep(&pause, NULL);
		}
		expect(rc == 1 && got_n == rec_n && memcmp(got, rec, rec_n) == 0,
		       "flag-clear agent receives the desire");
		expect(bus_take_desire(3, got, sizeof got, &got_n) == 0, "player has no desire");
		bus_clear_actor(4, actor);
		expect(proto_msg_post(inbound.mem, PROTO_MSG_TYPE_DESIRE, 0, packed,
				      (uint32_t)sizeof dest + rec_n) == 0,
		       "released desire post");
		saw = 0;
		for (pulls = 0; pulls < 50; pulls++) {
			struct timespec pause;

			if (bus_take_desire(4, got, sizeof got, &got_n) != 0)
				saw = 1;
			pause.tv_sec = 0;
			pause.tv_nsec = 1000000L;
			nanosleep(&pause, NULL);
		}
		expect(!saw, "released actor is not delivered");

		memset(rec, 0, sizeof rec);
		memcpy(rec, &actor, 8);
		memcpy(rec + 8, &account, 8);
		rec[19] = 1;
		rec[21] = 'x';
		rec_n = 22;
		dest.dest_type = 1;
		dest.dest_id = account;
		memcpy(packed, &dest, sizeof dest);
		memcpy(packed + sizeof dest, rec, rec_n);
		bus_bind(5, 1, account, 0, 0);
		{
			unsigned char junk[PROTO_MSG_SLOT];
			uint32_t junk_type = 0;
			uint32_t junk_team = 0;
			uint32_t junk_n = 0;
			struct timespec pause;

			pause.tv_sec = 0;
			pause.tv_nsec = 20000000L;
			nanosleep(&pause, NULL);
			expect(proto_msg_pull(outbound.mem, &junk_type, &junk_team, junk, PROTO_MSG_SLOT,
					      &junk_n) == 0,
			       "team 0 bind posts nothing");
		}
		expect(proto_msg_post(inbound.mem, PROTO_MSG_TYPE_INSPECT, 0, packed,
				      (uint32_t)sizeof dest + rec_n) == 0,
		       "inspect post");
		rc = 0;
		for (pulls = 0; pulls < 50 && rc == 0; pulls++) {
			struct timespec pause;

			rc = bus_take_inspect(5, got, sizeof got, &got_n);
			pause.tv_sec = 0;
			pause.tv_nsec = 1000000L;
			nanosleep(&pause, NULL);
		}
		expect(rc == 1 && got_n == rec_n && memcmp(got, rec, rec_n) == 0,
		       "flag-clear player receives the inspect");
		expect(bus_take_inspect(3, got, sizeof got, &got_n) == 0, "other player has no inspect");
		{
			struct seen none;

			memset(&none, 0, sizeof none);
			expect(bus_apply(5, take_view, &none) == 0,
			       "flag-clear inspect is not a viewport");
			expect(none.calls == 0, "inspect did not deliver a viewport");
		}

		memset(rec, 0, sizeof rec);
		memcpy(rec, &account, 8);
		memcpy(rec + 8, &actor, 8);
		rec[16] = 0;
		rec[17] = 6;
		memcpy(rec + 19, "token1", 6);
		rec_n = 25;
		dest.dest_type = 2;
		dest.dest_id = 9;
		memcpy(packed, &dest, sizeof dest);
		memcpy(packed + sizeof dest, rec, rec_n);
		bus_note_actor(4, actor);
		expect(proto_msg_post(inbound.mem, PROTO_MSG_TYPE_INSPECT_REQUEST, 1, packed,
				      (uint32_t)sizeof dest + rec_n) == 0,
		       "request post");
		rc = 0;
		for (pulls = 0; pulls < 50 && rc == 0; pulls++) {
			struct timespec pause;

			rc = bus_take_inspect_request(4, got, sizeof got, &got_n);
			pause.tv_sec = 0;
			pause.tv_nsec = 1000000L;
			nanosleep(&pause, NULL);
		}
		expect(rc == 1 && got_n == rec_n && memcmp(got, rec, rec_n) == 0,
		       "flag-clear agent receives the request");
		expect(bus_take_inspect_request(5, got, sizeof got, &got_n) == 0,
		       "player has no request");
		bus_clear_actor(4, actor);
		expect(proto_msg_post(inbound.mem, PROTO_MSG_TYPE_INSPECT_REQUEST, 1, packed,
				      (uint32_t)sizeof dest + rec_n) == 0,
		       "released request post");
		saw = 0;
		for (pulls = 0; pulls < 50; pulls++) {
			struct timespec pause;

			if (bus_take_inspect_request(4, got, sizeof got, &got_n) != 0)
				saw = 1;
			pause.tv_sec = 0;
			pause.tv_nsec = 1000000L;
			nanosleep(&pause, NULL);
		}
		expect(!saw, "released actor is not given the request");
	}
	{
		struct proto_msg_pack pack;
		struct seen recv;
		unsigned char got[PROTO_MSG_SLOT];
		struct proto_msg_route route;
		const struct proto_msg_pack *held = NULL;
		uint32_t npack = 0;
		uint32_t got_type = 0;
		uint32_t got_team = 0;
		uint32_t got_n = 0;

		memset(&pack, 0, sizeof pack);
		pack.object_id = 1049;
		pack.count = 0;
		pack.cap = 8;
		memset(&recv, 0, sizeof recv);
		drain_out(outbound.mem);
		bus_bind(6, 1, 20, 3, 1);
		bus_bind(7, 1, 20, 3, 1);
		{
			uint32_t login_type = 0;
			uint64_t login_id = 0;
			uint32_t sub_team = 0;

			expect(pull_subscribe(outbound.mem, &login_type, &login_id, &sub_team) == 1,
			       "pack subscribe");
			expect(login_type == 1u && login_id == 20u && sub_team == 3u, "pack team");
		}
		expect(bus_publish(6, &win, cells, &obj, 1, &pub, 1, 40, 41, NULL, 0) == 0,
		       "packless publish");
		expect(bus_apply(7, take_view, &recv) == 0, "cells apply");
		expect(recv.calls == 1 && recv.terrain40 == 3u, "cells arrive");
		expect(wait_pull(outbound.mem, &got_type, &got_team, got, &got_n) == 1,
		       "packless outbound");
		if (got_n >= sizeof route) {
			memcpy(&route, got, sizeof route);
			expect(got_n == proto_msg_viewport_base(route.nobj), "packless length");
		}
		expect(bus_publish(6, &win, cells, &obj, 1, &pub, 1, 40, 41, &pack, 1) == 0,
		       "pack publish");
		expect(bus_apply(7, take_view, &recv) == 0, "pack apply");
		expect(recv.calls == 2 && recv.npack == 1 && recv.pack_id == 1049 &&
			       recv.pack_count == 0,
		       "empty hall pack on the copy");
		expect(wait_pull(outbound.mem, &got_type, &got_team, got, &got_n) == 1,
		       "pack outbound");
		expect(got_n >= sizeof route, "pack outbound length");
		if (got_n >= sizeof route) {
			memcpy(&route, got, sizeof route);
			expect(proto_msg_viewport_ok(got, got_n, route.nobj, &npack, &held) == 0,
			       "pack suffix");
			expect(npack == 1 && held != NULL && held->object_id == 1049 &&
				       held->count == 0 && held->cap == 8,
			       "empty hall pack");
		}
		expect(bus_publish(6, &win, cells, &obj, 1, &pub, 1, 40, 41, &pack, 1) == 0,
		       "same pack publish");
		expect(bus_apply(7, take_view, &recv) == 0, "identical pack apply");
		expect(recv.calls == 3, "identical viewport is delivered");
		expect(wait_pull(outbound.mem, &got_type, &got_team, got, &got_n) == 1,
		       "drain identical publish");
		bus_unbind(6);
		bus_unbind(7);
		{
			uint32_t login_type = 0;
			uint64_t login_id = 0;
			uint32_t sub_team = 0;

			expect(pull_subscribe(outbound.mem, &login_type, &login_id, &sub_team) == 1,
			       "pack unbind");
			expect(login_type == 1u && login_id == 20u && sub_team == 0u,
			       "pack team cleared");
		}
	}
	{
		struct seen kin;
		uint64_t drops;
		uint32_t pub_id;
		int before;

		memset(&kin, 0, sizeof kin);
		drain_out(outbound.mem);
		bus_bind(8, 2, 30, 5, 1);
		bus_bind(9, 2, 30, 5, 1);
		{
			uint32_t login_type = 0;
			uint64_t login_id = 0;
			uint32_t sub_team = 0;

			expect(pull_subscribe(outbound.mem, &login_type, &login_id, &sub_team) == 1,
			       "publisher subscribe");
			expect(login_type == 2u && login_id == 30u && sub_team == 5u,
			       "publisher team");
		}
		cells[40].terrain_id = 3;
		for (pub_id = 1; pub_id <= 16u; pub_id++) {
			win.publisher = pub_id;
			expect(bus_publish(8, &win, cells, &obj, 1, &pub, 1, 40, 41, NULL, 0) == 0,
			       "sixteen publish");
		}
		expect(bus_apply(9, take_view, &kin) == 0, "sixteen apply");
		expect(kin.calls == 16, "sixteen publishers delivered");
		win.publisher = 1;
		cells[40].terrain_id = 50;
		expect(bus_publish(8, &win, cells, &obj, 1, &pub, 1, 40, 41, NULL, 0) == 0,
		       "replace first");
		cells[40].terrain_id = 99;
		expect(bus_publish(8, &win, cells, &obj, 1, &pub, 1, 40, 41, NULL, 0) == 0,
		       "replace second");
		before = kin.calls;
		expect(bus_apply(9, take_view, &kin) == 0, "replace apply");
		expect(kin.calls == before + 1 && kin.terrain40 == 99, "newer window replaces");
		drops = bus_viewport_drops();
		before = kin.calls;
		for (pub_id = 1; pub_id <= 129u; pub_id++) {
			win.publisher = pub_id;
			cells[40].terrain_id = 3;
			expect(bus_publish(8, &win, cells, &obj, 1, &pub, 1, 40, 41, NULL, 0) == 0,
			       "overflow publish");
		}
		expect(bus_apply(9, take_view, &kin) == 0, "overflow apply");
		expect(kin.calls == before + 128, "one hundred twenty-eight publishers kept");
		expect(bus_viewport_drops() >= drops + 1u, "one hundred twenty-ninth publisher counted");
		drain_out(outbound.mem);
		bus_unbind(8);
		bus_unbind(9);
		{
			uint32_t login_type = 0;
			uint64_t login_id = 0;
			uint32_t sub_team = 0;

			expect(pull_subscribe(outbound.mem, &login_type, &login_id, &sub_team) == 1,
			       "publisher unbind");
			expect(login_type == 2u && login_id == 30u && sub_team == 0u,
			       "publisher cleared");
		}
		drain_out(outbound.mem);
		win.publisher = 0;
		cells[40].terrain_id = 3;
	}
	bus_unbind(0);
	{
		uint32_t login_type = 0;
		uint64_t login_id = 0;
		uint32_t sub_team = 0;

		expect(pull_subscribe(outbound.mem, &login_type, &login_id, &sub_team) == 1,
		       "last unbind");
		expect(login_type == 1u && login_id == 2u && sub_team == 0u, "login cleared");
	}
	return failed ? 1 : 0;
}
