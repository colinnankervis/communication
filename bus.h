/* Communication end of the two message rings.
 * The bus thread is the only thread that posts or pulls.
 * A session thread hands it a viewport and applies what comes back.
 * Bind and unbind queue a subscribe for that login ahead of other
 * posts. With no rings open, every call does nothing.
 */
#ifndef COMMUNICATION_BUS_H
#define COMMUNICATION_BUS_H

#include "message/bus.h"

#include <stdint.h>

struct proto_view6_window;
struct proto_map6_cell;
struct proto_map_object;
struct proto_map6_pub;

/* 0 the rings are mapped and the thread is running. -1 they are
 * not a message ring. read_fd is message → comm. write_fd is
 * comm → message.
 */
int bus_open(int read_fd, int write_fd);

/* slot is the communication session. team_map is 0 when the flag
 * is clear: the session is recorded and map traffic is ignored.
 */
void bus_bind(uint32_t slot, uint32_t login_type, uint64_t login_id,
	      uint32_t team_id, int team_map);
void bus_unbind(uint32_t slot);

/* After a stitched window is sent. Other sessions of this login are
 * queued here. Other team members are posted to the ring. One
 * pending window is kept per publisher. A newer copy replaces it.
 * A full out queue or a publisher past the inbox cap drops the
 * copy and counts it. Returns 0.
 */
int bus_publish(uint32_t slot, const struct proto_view6_window *win,
		const struct proto_map6_cell *cells,
		const struct proto_map_object *objs, uint32_t nobj,
		const struct proto_map6_pub *pubs, uint32_t npub,
		uint64_t generation, uint64_t sim_tick,
		const struct proto_msg_pack *packs, uint32_t npack);

/* Hand each queued viewport to on_viewport. 0 when the inbox was
 * drained, -1 when on_viewport returns non-zero. A clear flag
 * returns 0. NULL on_viewport drops the copies. The payload is
 * freed after the callback returns.
 */
int bus_apply(uint32_t slot,
	      int (*on_viewport)(void *ctx, const unsigned char *payload, uint32_t length),
	      void *ctx);

/* Windows dropped because the out queue or a session inbox could
 * not take another publisher. The count does not go backward.
 */
uint64_t bus_viewport_drops(void);

/* Post a client chat record unchanged. team_id is this session's
 * team and may be 0. A full ring drops the copy. Returns 0.
 */
int bus_post_chat(uint32_t slot, const void *payload, uint32_t length);

/* 1 copied one returned chat record. 0 the inbox is empty.
 * -1 the record did not fit and was discarded.
 */
int bus_take_chat(uint32_t slot, void *out, uint32_t cap, uint32_t *length);

/* The session thread records bodies it has admitted. The bus thread
 * reads this list and does not take the connection lock. actor_id 0
 * is ignored. A full list drops the new id.
 */
void bus_note_actor(uint32_t slot, uint64_t actor_id);
void bus_clear_actor(uint32_t slot, uint64_t actor_id);
void bus_clear_actors(uint32_t slot);

/* 1 when a bound session owns the id. team_map is not consulted.
 * Desire matches an admitted actor. Inspect matches login type 1.
 */
int bus_actor_dest(uint64_t actor_id, uint32_t *login_type, uint64_t *login_id);
int bus_account_dest(uint64_t account, uint32_t *login_type, uint64_t *login_id);

/* Post a desire, inspect, or inspect-request slot. payload is the
 * address header and then the public record. type is
 * PROTO_MSG_TYPE_DESIRE, PROTO_MSG_TYPE_INSPECT, or
 * PROTO_MSG_TYPE_INSPECT_REQUEST. team_id is this session's team
 * and may be 0. A full ring drops the copy. Returns 0.
 */
int bus_post_record(uint32_t slot, uint32_t type, const void *payload, uint32_t length);

/* 1 copied one public record, without the address header.
 * 0 the inbox is empty. -1 the record did not fit and was discarded.
 * A body or account that was not live at pull time is not queued.
 */
int bus_take_desire(uint32_t slot, void *out, uint32_t cap, uint32_t *length);
int bus_take_inspect(uint32_t slot, void *out, uint32_t cap, uint32_t *length);
int bus_take_inspect_request(uint32_t slot, void *out, uint32_t cap, uint32_t *length);

/* Logger sample of the ring this process posts (comm → message).
 * capacity 0 means the ring is not mapped. Does not take bus_mu.
 */
void bus_admin_read(uint32_t *current, uint32_t *max_occ, uint32_t *last,
		    uint32_t *capacity);
void bus_admin_set_threshold(uint32_t threshold);

#endif
