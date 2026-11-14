/* Communication end of the two message rings.
 * The bus thread is the only thread that posts or pulls.
 * A session thread hands it a viewport and applies what comes back.
 * With no rings open, every call does nothing.
 */
#ifndef COMMUNICATION_BUS_H
#define COMMUNICATION_BUS_H

#include "belief.h"

#include <stdint.h>

struct proto_view6_window;
struct proto_map6_cell;
struct proto_map_object;
struct proto_map5_pub;

/* 0 the rings are mapped and the thread is running. -1 they are
 * not a message ring. read_fd is message → comm. write_fd is
 * comm → message.
 */
int bus_open(int read_fd, int write_fd);

/* slot is the communication session. belief is 0 when the flag
 * is clear: the session is recorded and map traffic is ignored.
 */
void bus_bind(uint32_t slot, uint32_t login_type, uint64_t login_id,
	      uint32_t team_id, int belief);
void bus_unbind(uint32_t slot);

/* After the local merge. Other sessions of this login are queued
 * here. Other team members are posted to the ring. A full ring
 * drops the copy. Returns 0.
 */
int bus_publish(uint32_t slot, const struct proto_view6_window *win,
		const struct proto_map6_cell *cells,
		const struct proto_map_object *objs, uint32_t nobj,
		const struct proto_map5_pub *pubs, uint32_t npub,
		uint64_t generation, uint64_t sim_tick);

/* Merge queued viewports into this session's map. 1 when the
 * image changed, 0 when it did not, -1 when a viewport was unusable.
 * NULL belief returns 0. on_change runs after a merge that changed
 * the image. NULL skips that call. A non-zero return from on_change
 * makes this function return -1.
 */
int bus_apply(uint32_t slot, struct belief_map *belief,
	      int (*on_change)(void *ctx, const struct proto_view6_window *win,
			       uint64_t generation, uint64_t sim_tick),
	      void *ctx);

/* Post a client chat record unchanged. team_id is this session's
 * team and may be 0. A full ring drops the copy. Returns 0.
 */
int bus_post_chat(uint32_t slot, const void *payload, uint32_t length);

/* 1 copied one returned chat record. 0 the inbox is empty.
 * -1 the record did not fit and was discarded.
 */
int bus_take_chat(uint32_t slot, void *out, uint32_t cap, uint32_t *length);

#endif
