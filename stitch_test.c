/* In-memory scaffold. Leaves 1, 2, 5, and 6 are present. A window
 * centered at world (400, 200) is the corner of those four leaves
 * (side 200, leaves_wide 4, leaf 6 origin (400, 200)). No socket.
 */
#include "stitch.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int failed;

static void expect(int cond, const char *what)
{
	if (cond)
		return;
	fprintf(stderr, "fail: %s\n", what);
	failed++;
}

static void fill_leaf(unsigned char *base, uint32_t index, uint32_t terrain, int present)
{
	struct proto_scaffold_mem_hdr *hdr = (struct proto_scaffold_mem_hdr *)base;
	struct proto_scaffold_leaf *leaf =
		(struct proto_scaffold_leaf *)(base + sizeof *hdr) + index;
	unsigned char *img = proto_scaffold_image(base, index, 0);
	struct proto_map6_chunk *chunk = (struct proto_map6_chunk *)img;
	struct proto_map6_cell *cells = (struct proto_map6_cell *)(chunk + 1);
	uint32_t side = hdr->side;
	uint32_t y;
	uint32_t x;

	leaf->sequence = present ? 2u : 0u;
	leaf->present = present ? 1u : 0u;
	leaf->front = 0;
	leaf->owner = 0;
	leaf->phase = 0;
	memset(chunk, 0, sizeof *chunk);
	chunk->magic = PROTO_MAP6_MAGIC;
	chunk->version = (uint16_t)PROTO_MAP6_VERSION;
	chunk->world_gen = 42;
	chunk->cell_count = side * side;
	for (y = 0; y < side; y++) {
		for (x = 0; x < side; x++) {
			struct proto_map6_cell *c = &cells[y * side + x];

			c->x = (int32_t)x;
			c->y = (int32_t)y;
			c->terrain_id = terrain;
			c->flags = x;
			c->watermark = 1000u + index;
		}
	}
}

static const struct proto_map6_cell *at(const struct proto_map6_cell *cells, int32_t x,
					int32_t y, int32_t ox, int32_t oy)
{
	return &cells[(uint32_t)(y - oy) * PROTO_VIEW6_SIDE + (uint32_t)(x - ox)];
}

int main(void)
{
	struct proto_scaffold_mem_hdr *hdr;
	unsigned char *base;
	size_t bytes;
	uint32_t stride;
	size_t image_n;
	struct proto_view6_window win;
	struct proto_map6_cell cells[PROTO_VIEW6_CELLS];
	const struct proto_map6_cell *c;
	int32_t ox;
	int32_t oy;
	uint32_t i;

	image_n = sizeof(struct proto_map6_chunk) +
		  (size_t)200u * 200u * sizeof(struct proto_map6_cell);
	stride = proto_scaffold_stride(image_n);
	bytes = (size_t)proto_scaffold_images_off() +
		((size_t)6u * PROTO_SCAFFOLD_COPIES + 1u) * stride;
	base = calloc(1, bytes);
	expect(base != NULL, "scaffold bytes");
	if (base == NULL)
		return 1;
	hdr = (struct proto_scaffold_mem_hdr *)base;
	hdr->magic = PROTO_SCAFFOLD_MEM_MAGIC;
	hdr->version = (uint16_t)PROTO_SCAFFOLD_MEM_VERSION;
	hdr->side = 200;
	hdr->leaves_wide = 4;
	hdr->branch_tile = 2;
	hdr->worker_count = 3;
	hdr->seed = 1;
	hdr->leaf_count = 16;
	hdr->stride = stride;
	hdr->images_off = proto_scaffold_images_off();

	/* Leaf 0 is absent but its image is planted. A stitch must
	 * not read it.
	 */
	fill_leaf(base, 0, 77, 0);
	fill_leaf(base, 1, 11, 1);
	fill_leaf(base, 2, 12, 1);
	fill_leaf(base, 5, 15, 1);
	fill_leaf(base, 6, 16, 1);

	expect(scaffold_stitch(base, bytes, 400, 200, &win, cells) == 0, "stitch");
	ox = win.origin_x;
	oy = win.origin_y;
	expect(ox == 396 && oy == 196, "origin");
	expect(win.world_gen == 42, "world_gen");

	c = at(cells, 396, 196, ox, oy);
	expect(c->x == 396 && c->y == 196 && c->terrain_id == 11 && c->flags == 196 &&
		       c->watermark == 1001,
	       "leaf 1 world cell");
	c = at(cells, 400, 196, ox, oy);
	expect(c->x == 400 && c->y == 196 && c->terrain_id == 12 && c->flags == 0 &&
		       c->watermark == 1002,
	       "leaf 2 world cell");
	c = at(cells, 396, 200, ox, oy);
	expect(c->x == 396 && c->y == 200 && c->terrain_id == 15 && c->flags == 196 &&
		       c->watermark == 1005,
	       "leaf 5 world cell");
	c = at(cells, 400, 200, ox, oy);
	expect(c->x == 400 && c->y == 200 && c->terrain_id == 16 && c->flags == 0 &&
		       c->watermark == 1006,
	       "leaf 6 world cell");
	c = at(cells, 404, 204, ox, oy);
	expect(c->x == 404 && c->y == 204 && c->terrain_id == 16 && c->flags == 4, "leaf 6 corner");

	for (i = 0; i < PROTO_VIEW6_CELLS; i++) {
		uint32_t leaf = 0;
		int32_t lx = 0;
		int32_t ly = 0;

		expect(cells[i].x == ox + (int32_t)(i % PROTO_VIEW6_SIDE) &&
			       cells[i].y == oy + (int32_t)(i / PROTO_VIEW6_SIDE),
		       "world coordinate");
		expect(scaffold_world_leaf(base, bytes, cells[i].x, cells[i].y, &leaf, &lx,
					   &ly) == 0,
		       "cell in world");
		expect(leaf == 1 || leaf == 2 || leaf == 5 || leaf == 6, "four present leaves");
		expect(cells[i].terrain_id == 10u + leaf, "terrain from that leaf");
		expect(cells[i].watermark == 1000u + leaf, "watermark from that leaf");
		expect(cells[i].flags == (uint32_t)lx, "local column");
	}

	/* Center (4, 4) sits in absent leaf 0. The planted terrain
	 * must not leak. Outside 0..799 is also empty.
	 */
	expect(scaffold_stitch(base, bytes, 4, 4, &win, cells) == 0, "absent window");
	expect(win.origin_x == 0 && win.origin_y == 0, "absent origin");
	for (i = 0; i < PROTO_VIEW6_CELLS; i++) {
		expect(cells[i].terrain_id == 0 && cells[i].watermark == 0, "absent leaf is empty");
	}
	expect(scaffold_stitch(base, bytes, 0, 0, &win, cells) == 0, "edge window");
	c = at(cells, -1, -1, win.origin_x, win.origin_y);
	expect(c->x == -1 && c->y == -1 && c->terrain_id == 0 && c->watermark == 0,
	       "outside world");

	free(base);
	if (failed != 0) {
		fprintf(stderr, "%d failed\n", failed);
		return 1;
	}
	printf("stitch_test ok\n");
	return 0;
}
