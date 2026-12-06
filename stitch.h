/* Read-only scaffold helpers. Communication maps fd 16 and copies
 * one leaf while its sequence is even and unchanged. Coordinates
 * in a leaf image are local. World is local plus the leaf origin.
 * Preview bytes are not copied onto a view or into belief.
 */
#ifndef COMMUNICATION_STITCH_H
#define COMMUNICATION_STITCH_H

#include "map/map.h"
#include "view/view.h"

#include <stddef.h>
#include <stdint.h>

/* 0 when base is an SCM6 directory this process can read. */
int scaffold_hdr(const void *base, size_t base_n, const struct proto_scaffold_mem_hdr **out);

/* Even sequence, present, and owner. -1 when the index is unusable. */
int scaffold_leaf_meta(const void *base, size_t base_n, uint32_t index,
		       uint32_t *sequence, uint32_t *present, uint32_t *owner);

/* Leaf index of a world cell. -1 when the cell is outside the world. */
int scaffold_world_leaf(const void *base, size_t base_n, int32_t x, int32_t y,
			uint32_t *index, int32_t *local_x, int32_t *local_y);

/* World origin of a leaf. */
int scaffold_leaf_origin(const void *base, size_t base_n, uint32_t index,
			 int32_t *ox, int32_t *oy);

/* Fingerprint of present-leaf sequences. Changes when a leaf publishes. */
uint64_t scaffold_fingerprint(const void *base, size_t base_n);

/* First present leaf's world_gen, or 0 when none is published. */
uint64_t scaffold_world_gen(const void *base, size_t base_n);

/* Copy one published leaf. *out is malloc'd. full 0 copies the header
 * and cells (enough to sample). full 1 also requires the MAP6 trailer.
 * -1 when the leaf is absent, the sequence is odd or torn, or the
 * image does not fit. The caller frees *out.
 */
int scaffold_copy_leaf(const void *base, size_t base_n, uint32_t index, int full,
		       unsigned char **out, size_t *out_n);

/* World cell of a published actor. caste 0 matches a player object
 * id or actor_id. caste 1 matches actor_id. -1 when no present leaf
 * publishes that actor. *leaf is the leaf index.
 */
int scaffold_find_actor(const void *base, size_t base_n, uint64_t actor, int caste,
			uint32_t *leaf, int32_t *world_x, int32_t *world_y);

/* 9×9 centered at world (cx, cy). Cells outside the world, or whose
 * leaf is absent, are terrain 0 and watermark 0. Output coordinates
 * are world coordinates. A crossing window is assembled from the
 * present leaves it touches. ruleset6_extract_viewport is not used:
 * its coordinates are local to one image.
 */
int scaffold_stitch(const void *base, size_t base_n, int32_t cx, int32_t cy,
		    struct proto_view6_window *win, struct proto_map6_cell *cells);

#endif
