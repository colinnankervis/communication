#include "stitch.h"

#include <stdlib.h>
#include <string.h>

static const struct proto_scaffold_leaf *leaf_at(const struct proto_scaffold_mem_hdr *hdr,
						 uint32_t index)
{
	const unsigned char *p = (const unsigned char *)hdr;

	return (const struct proto_scaffold_leaf *)(p + sizeof *hdr) + index;
}

int scaffold_hdr(const void *base, size_t base_n, const struct proto_scaffold_mem_hdr **out)
{
	const struct proto_scaffold_mem_hdr *hdr = base;
	size_t dir;

	if (out != NULL)
		*out = NULL;
	if (base == NULL || base_n < sizeof *hdr)
		return -1;
	if (hdr->magic != PROTO_SCAFFOLD_MEM_MAGIC ||
	    hdr->version != (uint16_t)PROTO_SCAFFOLD_MEM_VERSION)
		return -1;
	if (hdr->side == 0 || hdr->leaves_wide == 0 || hdr->leaf_count == 0 ||
	    hdr->leaf_count > PROTO_SCAFFOLD_LEAVES || hdr->stride == 0)
		return -1;
	if ((uint32_t)hdr->leaves_wide * (uint32_t)hdr->leaves_wide != hdr->leaf_count)
		return -1;
	if ((uint32_t)hdr->side > PROTO_MAP6_SIDE_MAX)
		return -1;
	dir = sizeof *hdr + (size_t)hdr->leaf_count * sizeof(struct proto_scaffold_leaf);
	if (base_n < dir || hdr->images_off < dir || hdr->images_off > base_n)
		return -1;
	if (out != NULL)
		*out = hdr;
	return 0;
}

int scaffold_leaf_meta(const void *base, size_t base_n, uint32_t index,
		       uint32_t *sequence, uint32_t *present, uint32_t *owner)
{
	const struct proto_scaffold_mem_hdr *hdr;
	const struct proto_scaffold_leaf *leaf;

	if (scaffold_hdr(base, base_n, &hdr) != 0 || index >= hdr->leaf_count)
		return -1;
	leaf = leaf_at(hdr, index);
	if (sequence != NULL)
		*sequence = __atomic_load_n(&leaf->sequence, __ATOMIC_ACQUIRE);
	if (present != NULL)
		*present = __atomic_load_n(&leaf->present, __ATOMIC_ACQUIRE);
	if (owner != NULL)
		*owner = __atomic_load_n(&leaf->owner, __ATOMIC_ACQUIRE);
	return 0;
}

static int32_t wrap_axis(int32_t v, int32_t world)
{
	if (world <= 0)
		return v;
	v %= world;
	if (v < 0)
		v += world;
	return v;
}

int scaffold_world_leaf(const void *base, size_t base_n, int32_t x, int32_t y,
			uint32_t *index, int32_t *local_x, int32_t *local_y)
{
	const struct proto_scaffold_mem_hdr *hdr;
	int32_t world;
	int32_t lx;
	int32_t ly;

	if (scaffold_hdr(base, base_n, &hdr) != 0)
		return -1;
	world = (int32_t)hdr->side * (int32_t)hdr->leaves_wide;
	if (x < 0 || y < 0 || x >= world || y >= world)
		return -1;
	lx = x / (int32_t)hdr->side;
	ly = y / (int32_t)hdr->side;
	if (index != NULL)
		*index = (uint32_t)ly * hdr->leaves_wide + (uint32_t)lx;
	if (local_x != NULL)
		*local_x = x - lx * (int32_t)hdr->side;
	if (local_y != NULL)
		*local_y = y - ly * (int32_t)hdr->side;
	return 0;
}

int scaffold_leaf_origin(const void *base, size_t base_n, uint32_t index,
			 int32_t *ox, int32_t *oy)
{
	const struct proto_scaffold_mem_hdr *hdr;
	uint32_t lx;
	uint32_t ly;

	if (scaffold_hdr(base, base_n, &hdr) != 0 || index >= hdr->leaf_count)
		return -1;
	lx = index % hdr->leaves_wide;
	ly = index / hdr->leaves_wide;
	if (ox != NULL)
		*ox = (int32_t)lx * (int32_t)hdr->side;
	if (oy != NULL)
		*oy = (int32_t)ly * (int32_t)hdr->side;
	return 0;
}

uint64_t scaffold_fingerprint(const void *base, size_t base_n)
{
	const struct proto_scaffold_mem_hdr *hdr;
	uint64_t fp = 0;
	uint32_t i;

	if (scaffold_hdr(base, base_n, &hdr) != 0)
		return 0;
	for (i = 0; i < hdr->leaf_count; i++) {
		uint32_t sequence = 0;
		uint32_t present = 0;

		if (scaffold_leaf_meta(base, base_n, i, &sequence, &present, NULL) != 0)
			continue;
		fp = fp * 131u + ((uint64_t)present << 32) + sequence + 1u;
	}
	return fp;
}

static int image_span(const struct proto_scaffold_mem_hdr *hdr, size_t base_n,
		      uint32_t index, uint32_t front, size_t need, const unsigned char **img)
{
	size_t off;

	if (front >= PROTO_SCAFFOLD_COPIES || index >= hdr->leaf_count)
		return -1;
	off = (size_t)hdr->images_off +
	      ((size_t)index * PROTO_SCAFFOLD_COPIES + front) * hdr->stride;
	if (need > hdr->stride || off > base_n || need > base_n - off)
		return -1;
	*img = (const unsigned char *)hdr + off;
	return 0;
}

static int chunk_ok(const struct proto_map6_chunk *chunk, size_t have, size_t *cells_n,
		    size_t *full_n)
{
	size_t cells;
	size_t full;

	if (have < sizeof *chunk)
		return -1;
	if (chunk->magic != PROTO_MAP6_MAGIC ||
	    chunk->version != (uint16_t)PROTO_MAP6_VERSION || chunk->cell_count == 0 ||
	    chunk->cell_count > PROTO_MAP6_CELL_CAP)
		return -1;
	cells = sizeof *chunk + (size_t)chunk->cell_count * sizeof(struct proto_map6_cell);
	full = proto_map6_image_bytes(chunk->cell_count);
	if (cells > have)
		return -1;
	if (cells_n != NULL)
		*cells_n = cells;
	if (full_n != NULL)
		*full_n = full;
	return 0;
}

int scaffold_copy_leaf(const void *base, size_t base_n, uint32_t index, int full,
		       unsigned char **out, size_t *out_n)
{
	const struct proto_scaffold_mem_hdr *hdr;
	const struct proto_scaffold_leaf *leaf;
	int attempt;

	if (out != NULL)
		*out = NULL;
	if (out_n != NULL)
		*out_n = 0;
	if (out == NULL || out_n == NULL || scaffold_hdr(base, base_n, &hdr) != 0 ||
	    index >= hdr->leaf_count)
		return -1;
	leaf = leaf_at(hdr, index);
	for (attempt = 0; attempt < 1000; attempt++) {
		uint32_t s1;
		uint32_t s2;
		uint32_t present;
		uint32_t front;
		const unsigned char *img;
		struct proto_map6_chunk chunk;
		size_t cells_n = 0;
		size_t full_n = 0;
		size_t n;
		unsigned char *dst;

		s1 = __atomic_load_n(&leaf->sequence, __ATOMIC_RELAXED);
		if (s1 & 1u)
			continue;
		__atomic_thread_fence(__ATOMIC_ACQUIRE);
		present = __atomic_load_n(&leaf->present, __ATOMIC_ACQUIRE);
		front = __atomic_load_n(&leaf->front, __ATOMIC_RELAXED);
		if (present != 1u || front >= PROTO_SCAFFOLD_COPIES)
			return -1;
		if (image_span(hdr, base_n, index, front, sizeof chunk, &img) != 0)
			continue;
		memcpy(&chunk, img, sizeof chunk);
		if (chunk_ok(&chunk, hdr->stride, &cells_n, &full_n) != 0)
			continue;
		n = cells_n;
		if (chunk.object_count > 0 && chunk.object_count <= PROTO_MAP6_OBJECT_CAP) {
			size_t with_obj = cells_n + (size_t)chunk.object_count *
							    sizeof(struct proto_map_object);

			if (with_obj <= hdr->stride)
				n = with_obj;
		}
		if (full) {
			if (full_n > hdr->stride)
				return -1;
			n = full_n;
		}
		if (image_span(hdr, base_n, index, front, n, &img) != 0)
			continue;
		dst = malloc(n);
		if (dst == NULL)
			return -1;
		memcpy(dst, img, n);
		__atomic_thread_fence(__ATOMIC_ACQUIRE);
		s2 = __atomic_load_n(&leaf->sequence, __ATOMIC_RELAXED);
		if (s1 == s2 && (s2 & 1u) == 0u) {
			*out = dst;
			*out_n = n;
			return 0;
		}
		free(dst);
	}
	return -1;
}

uint64_t scaffold_world_gen(const void *base, size_t base_n)
{
	const struct proto_scaffold_mem_hdr *hdr;
	uint32_t i;

	if (scaffold_hdr(base, base_n, &hdr) != 0)
		return 0;
	for (i = 0; i < hdr->leaf_count; i++) {
		unsigned char *image = NULL;
		size_t n = 0;
		struct proto_map6_chunk chunk;
		uint64_t gen;

		if (scaffold_copy_leaf(base, base_n, i, 0, &image, &n) != 0)
			continue;
		memcpy(&chunk, image, sizeof chunk);
		gen = chunk.world_gen;
		free(image);
		return gen;
	}
	return 0;
}

static int actor_hit(const struct proto_map_object *obj, uint64_t actor, int caste)
{
	if (caste)
		return obj->actor_id == actor;
	return obj->object_id == PROTO_PLAYER_OBJECT_BASE + actor || obj->actor_id == actor;
}

int scaffold_find_actor(const void *base, size_t base_n, uint64_t actor, int caste,
			uint32_t *leaf, int32_t *world_x, int32_t *world_y)
{
	const struct proto_scaffold_mem_hdr *hdr;
	uint32_t i;

	if (actor == 0 || scaffold_hdr(base, base_n, &hdr) != 0)
		return -1;
	for (i = 0; i < hdr->leaf_count; i++) {
		unsigned char *image = NULL;
		size_t n = 0;
		struct proto_map6_chunk chunk;
		const struct proto_map_object *objs;
		size_t cells_n;
		uint32_t o;
		int32_t ox = 0;
		int32_t oy = 0;

		if (scaffold_copy_leaf(base, base_n, i, 0, &image, &n) != 0)
			continue;
		memcpy(&chunk, image, sizeof chunk);
		cells_n = sizeof chunk + (size_t)chunk.cell_count * sizeof(struct proto_map6_cell);
		if (chunk.object_count > PROTO_MAP6_OBJECT_CAP ||
		    cells_n > n ||
		    (size_t)chunk.object_count * sizeof(struct proto_map_object) > n - cells_n) {
			free(image);
			continue;
		}
		if (scaffold_leaf_origin(base, base_n, i, &ox, &oy) != 0) {
			free(image);
			continue;
		}
		objs = (const struct proto_map_object *)(image + cells_n);
		for (o = 0; o < chunk.object_count; o++) {
			if (!actor_hit(&objs[o], actor, caste))
				continue;
			if (leaf != NULL)
				*leaf = i;
			if (world_x != NULL)
				*world_x = objs[o].x + ox;
			if (world_y != NULL)
				*world_y = objs[o].y + oy;
			free(image);
			return 0;
		}
		free(image);
	}
	return -1;
}

static const struct proto_map6_cell *sample_local(const unsigned char *image, size_t n,
						  int32_t lx, int32_t ly, uint32_t side);

/* 1 a positioned body occupies the cell. 0 the cell is clear.
 * -1 the object table is not in this copy.
 */
static int body_blocks(const unsigned char *image, size_t n, int32_t lx, int32_t ly)
{
	const struct proto_map6_chunk *chunk;
	size_t cells_n = 0;
	const struct proto_map_object *objs;
	uint32_t i;

	if (image == NULL || n < sizeof *chunk)
		return -1;
	chunk = (const struct proto_map6_chunk *)image;
	if (chunk_ok(chunk, n, &cells_n, NULL) != 0)
		return -1;
	if (chunk->object_count == 0)
		return 0;
	if (chunk->object_count > PROTO_MAP6_OBJECT_CAP || cells_n > n ||
	    (size_t)chunk->object_count * sizeof *objs > n - cells_n)
		return -1;
	objs = (const struct proto_map_object *)(image + cells_n);
	for (i = 0; i < chunk->object_count; i++) {
		if (objs[i].x != lx || objs[i].y != ly)
			continue;
		if ((objs[i].flags & (uint32_t)PROTO_OBJECT_CARRIED) != 0)
			continue;
		return 1;
	}
	return 0;
}

int scaffold_cross_enterable(const void *base, size_t base_n, int32_t x, int32_t y,
			     int32_t dx, int32_t dy, uint32_t src)
{
	const struct proto_scaffold_mem_hdr *hdr;
	int32_t world;
	int32_t nx;
	int32_t ny;
	uint32_t dst = 0;
	int32_t lx = 0;
	int32_t ly = 0;
	unsigned char *image = NULL;
	size_t n = 0;
	const struct proto_map6_cell *cell;
	int blocks;
	int cardinal;

	if (scaffold_hdr(base, base_n, &hdr) != 0)
		return 0;
	cardinal = (dx == 0 && (dy == 1 || dy == -1)) || (dy == 0 && (dx == 1 || dx == -1));
	if (!cardinal)
		return 0;
	world = (int32_t)hdr->side * (int32_t)hdr->leaves_wide;
	nx = wrap_axis(x + dx, world);
	ny = wrap_axis(y + dy, world);
	if (scaffold_world_leaf(base, base_n, nx, ny, &dst, &lx, &ly) != 0)
		return 0;
	if (dst == src)
		return 0;
	if (scaffold_copy_leaf(base, base_n, dst, 0, &image, &n) != 0)
		return 0;
	cell = sample_local(image, n, lx, ly, hdr->side);
	if (cell == NULL || cell->terrain_id == PROTO_TERRAIN_WATER ||
	    cell->terrain_id == PROTO_TERRAIN_MOUNTAIN) {
		free(image);
		return 0;
	}
	blocks = body_blocks(image, n, lx, ly);
	free(image);
	if (blocks != 0)
		return 0;
	return 1;
}

static const struct proto_map6_cell *sample_local(const unsigned char *image, size_t n,
						  int32_t lx, int32_t ly, uint32_t side)
{
	const struct proto_map6_chunk *chunk;
	const struct proto_map6_cell *src;
	size_t cells_n;
	uint32_t i;

	if (image == NULL || n < sizeof *chunk || lx < 0 || ly < 0 ||
	    (uint32_t)lx >= side || (uint32_t)ly >= side)
		return NULL;
	chunk = (const struct proto_map6_chunk *)image;
	if (chunk_ok(chunk, n, &cells_n, NULL) != 0)
		return NULL;
	src = (const struct proto_map6_cell *)(chunk + 1);
	if (chunk->cell_count == side * side) {
		const struct proto_map6_cell *c =
			&src[(uint32_t)ly * side + (uint32_t)lx];

		if (c->x == lx && c->y == ly)
			return c;
	}
	for (i = 0; i < chunk->cell_count; i++) {
		if (src[i].x == lx && src[i].y == ly)
			return &src[i];
	}
	return NULL;
}

static int slot_abs(int v)
{
	return v < 0 ? -v : v;
}

static int sight_blocked(uint32_t terrain)
{
	return terrain == PROTO_TERRAIN_FOREST || terrain == PROTO_TERRAIN_MOUNTAIN;
}

/* Integer Bresenham, strict inequalities. The center never stops a ray.
 * A forest or mountain is marked, then the ray stops.
 */
static void fog_ray(struct proto_map6_cell *cells, unsigned char *seen, int x1, int y1)
{
	int x0 = PROTO_VIEW6_CENTER;
	int y0 = PROTO_VIEW6_CENTER;
	int dx = slot_abs(x1 - x0);
	int dy = slot_abs(y1 - y0);
	int sx = x0 < x1 ? 1 : -1;
	int sy = y0 < y1 ? 1 : -1;
	int err = dx - dy;

	for (;;) {
		int idx = y0 * (int)PROTO_VIEW6_SIDE + x0;
		int e2;

		seen[idx] = 1;
		if (!(x0 == PROTO_VIEW6_CENTER && y0 == PROTO_VIEW6_CENTER) &&
		    sight_blocked(cells[idx].terrain_id))
			return;
		if (x0 == x1 && y0 == y1)
			return;
		e2 = err * 2;
		if (e2 > -dy) {
			err -= dy;
			x0 += sx;
		}
		if (e2 < dx) {
			err += dx;
			y0 += sy;
		}
	}
}

void stitch_fog(struct proto_map6_cell *cells)
{
	unsigned char seen[PROTO_VIEW6_CELLS];
	int y;
	int x;

	if (cells == NULL)
		return;
	memset(seen, 0, sizeof seen);
	for (y = 0; y < (int)PROTO_VIEW6_SIDE; y++) {
		for (x = 0; x < (int)PROTO_VIEW6_SIDE; x++) {
			if (x != 0 && x != (int)PROTO_VIEW6_SIDE - 1 && y != 0 &&
			    y != (int)PROTO_VIEW6_SIDE - 1)
				continue;
			fog_ray(cells, seen, x, y);
		}
	}
	for (y = 0; y < (int)PROTO_VIEW6_SIDE; y++) {
		for (x = 0; x < (int)PROTO_VIEW6_SIDE; x++) {
			uint32_t idx = (uint32_t)y * PROTO_VIEW6_SIDE + (uint32_t)x;
			struct proto_map6_cell *cell = &cells[idx];

			if (seen[idx])
				continue;
			cell->terrain_id = 0;
			cell->flags = 0;
			cell->watermark = 0;
		}
	}
}

int scaffold_stitch(const void *base, size_t base_n, int32_t cx, int32_t cy,
		    struct proto_view6_window *win, struct proto_map6_cell *cells)
{
	const struct proto_scaffold_mem_hdr *hdr;
	unsigned char *copied[PROTO_SCAFFOLD_LEAVES];
	size_t copied_n[PROTO_SCAFFOLD_LEAVES];
	int ly;
	int lx;
	uint32_t i;

	if (win == NULL || cells == NULL || scaffold_hdr(base, base_n, &hdr) != 0)
		return -1;
	memset(copied, 0, sizeof copied);
	memset(copied_n, 0, sizeof copied_n);
	memset(win, 0, sizeof *win);
	win->origin_x = cx - (int32_t)PROTO_VIEW6_CENTER;
	win->origin_y = cy - (int32_t)PROTO_VIEW6_CENTER;
	win->world_gen = scaffold_world_gen(base, base_n);
	for (ly = 0; ly < (int)PROTO_VIEW6_SIDE; ly++) {
		for (lx = 0; lx < (int)PROTO_VIEW6_SIDE; lx++) {
			struct proto_map6_cell *out =
				&cells[(uint32_t)ly * PROTO_VIEW6_SIDE + (uint32_t)lx];
			int32_t wx = win->origin_x + lx;
			int32_t wy = win->origin_y + ly;
			int32_t world = (int32_t)hdr->side * (int32_t)hdr->leaves_wide;
			int32_t sx = wrap_axis(wx, world);
			int32_t sy = wrap_axis(wy, world);
			uint32_t index = 0;
			int32_t local_x = 0;
			int32_t local_y = 0;
			const struct proto_map6_cell *found;

			memset(out, 0, sizeof *out);
			out->x = wx;
			out->y = wy;
			if (scaffold_world_leaf(base, base_n, sx, sy, &index, &local_x,
						&local_y) != 0)
				continue;
			if (index >= PROTO_SCAFFOLD_LEAVES)
				continue;
			if (copied[index] == NULL && copied_n[index] == 0) {
				if (scaffold_copy_leaf(base, base_n, index, 0, &copied[index],
						       &copied_n[index]) != 0) {
					copied[index] = NULL;
					copied_n[index] = 1;
				}
			}
			if (copied[index] == NULL)
				continue;
			found = sample_local(copied[index], copied_n[index], local_x, local_y,
					     hdr->side);
			if (found == NULL)
				continue;
			out->terrain_id = found->terrain_id;
			out->flags = found->flags;
			out->watermark = found->watermark;
			out->x = wx;
			out->y = wy;
		}
	}
	for (i = 0; i < PROTO_SCAFFOLD_LEAVES; i++)
		free(copied[i]);
	stitch_fog(cells);
	return 0;
}
