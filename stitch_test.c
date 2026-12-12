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

static void set_terrain(unsigned char *base, uint32_t index, int32_t lx, int32_t ly,
			uint32_t terrain)
{
	struct proto_scaffold_mem_hdr *hdr = (struct proto_scaffold_mem_hdr *)base;
	unsigned char *img = proto_scaffold_image(base, index, 0);
	struct proto_map6_chunk *chunk = (struct proto_map6_chunk *)img;
	struct proto_map6_cell *cells = (struct proto_map6_cell *)(chunk + 1);

	cells[(uint32_t)ly * hdr->side + (uint32_t)lx].terrain_id = terrain;
}

static void plant_body(unsigned char *base, uint32_t index, int32_t lx, int32_t ly,
		       uint32_t flags)
{
	unsigned char *img = proto_scaffold_image(base, index, 0);
	struct proto_map6_chunk *chunk = (struct proto_map6_chunk *)img;
	struct proto_map6_cell *cells = (struct proto_map6_cell *)(chunk + 1);
	struct proto_map_object *obj = (struct proto_map_object *)(cells + chunk->cell_count);

	memset(obj, 0, sizeof *obj);
	obj->object_id = 99;
	obj->x = lx;
	obj->y = ly;
	obj->flags = flags;
	chunk->object_count = 1;
}

static const struct proto_map6_cell *at(const struct proto_map6_cell *cells, int32_t x,
					int32_t y, int32_t ox, int32_t oy)
{
	return &cells[(uint32_t)(y - oy) * PROTO_VIEW6_SIDE + (uint32_t)(x - ox)];
}

static void fill_plains(struct proto_map6_cell *cells)
{
	int y;
	int x;

	for (y = 0; y < (int)PROTO_VIEW6_SIDE; y++) {
		for (x = 0; x < (int)PROTO_VIEW6_SIDE; x++) {
			struct proto_map6_cell *c =
				&cells[(uint32_t)y * PROTO_VIEW6_SIDE + (uint32_t)x];

			memset(c, 0, sizeof *c);
			c->x = x;
			c->y = y;
			c->terrain_id = PROTO_TERRAIN_PLAINS;
			c->flags = 7;
			c->watermark = 9;
		}
	}
}

static int north_hidden(int x, int y)
{
	return (x == 4 && y == 6) || (x == 3 && y == 7) || (x == 4 && y == 7) ||
	       (x == 5 && y == 7) || (x == 2 && y == 8) || (x == 3 && y == 8) ||
	       (x == 4 && y == 8) || (x == 5 && y == 8) || (x == 6 && y == 8);
}

static void expect_open(const struct proto_map6_cell *cells, const char *what)
{
	uint32_t i;

	for (i = 0; i < PROTO_VIEW6_CELLS; i++) {
		expect(cells[i].terrain_id == PROTO_TERRAIN_PLAINS && cells[i].flags == 7 &&
			       cells[i].watermark == 9,
		       what);
	}
}

static void fog_cases(void)
{
	struct proto_map6_cell cells[PROTO_VIEW6_CELLS];
	int x;
	int y;

	fill_plains(cells);
	cells[5u * PROTO_VIEW6_SIDE + 4u].terrain_id = PROTO_TERRAIN_FOREST;
	stitch_fog(cells);
	for (y = 0; y < (int)PROTO_VIEW6_SIDE; y++) {
		for (x = 0; x < (int)PROTO_VIEW6_SIDE; x++) {
			const struct proto_map6_cell *c =
				&cells[(uint32_t)y * PROTO_VIEW6_SIDE + (uint32_t)x];

			if (north_hidden(x, y)) {
				expect(c->terrain_id == 0 && c->flags == 0 && c->watermark == 0 &&
					       c->x == x && c->y == y,
				       "north forest hides");
				continue;
			}
			if (x == 4 && y == 5) {
				expect(c->terrain_id == PROTO_TERRAIN_FOREST && c->flags == 7,
				       "north forest stays");
				continue;
			}
			expect(c->terrain_id == PROTO_TERRAIN_PLAINS && c->flags == 7 &&
				       c->watermark == 9,
			       "north forest leaves the rest");
		}
	}

	fill_plains(cells);
	cells[5u * PROTO_VIEW6_SIDE + 4u].terrain_id = PROTO_TERRAIN_MOUNTAIN;
	stitch_fog(cells);
	for (y = 0; y < (int)PROTO_VIEW6_SIDE; y++) {
		for (x = 0; x < (int)PROTO_VIEW6_SIDE; x++) {
			const struct proto_map6_cell *c =
				&cells[(uint32_t)y * PROTO_VIEW6_SIDE + (uint32_t)x];

			if (north_hidden(x, y))
				expect(c->terrain_id == 0 && c->flags == 0 && c->watermark == 0,
				       "north mountain hides");
			else if (x == 4 && y == 5)
				expect(c->terrain_id == PROTO_TERRAIN_MOUNTAIN, "north mountain stays");
			else
				expect(c->terrain_id == PROTO_TERRAIN_PLAINS, "north mountain rest");
		}
	}

	fill_plains(cells);
	cells[5u * PROTO_VIEW6_SIDE + 4u].terrain_id = PROTO_TERRAIN_WATER;
	stitch_fog(cells);
	expect(cells[5u * PROTO_VIEW6_SIDE + 4u].terrain_id == PROTO_TERRAIN_WATER, "water stays");
	for (y = 0; y < (int)PROTO_VIEW6_SIDE; y++) {
		for (x = 0; x < (int)PROTO_VIEW6_SIDE; x++) {
			if (x == 4 && y == 5)
				continue;
			expect(cells[(uint32_t)y * PROTO_VIEW6_SIDE + (uint32_t)x].terrain_id ==
				       PROTO_TERRAIN_PLAINS,
			       "water hides nothing");
		}
	}

	fill_plains(cells);
	cells[8u * PROTO_VIEW6_SIDE + 4u].terrain_id = PROTO_TERRAIN_FOREST;
	stitch_fog(cells);
	for (y = 0; y < (int)PROTO_VIEW6_SIDE; y++) {
		for (x = 0; x < (int)PROTO_VIEW6_SIDE; x++) {
			uint32_t terrain = PROTO_TERRAIN_PLAINS;

			if (x == 4 && y == 8)
				terrain = PROTO_TERRAIN_FOREST;
			expect(cells[(uint32_t)y * PROTO_VIEW6_SIDE + (uint32_t)x].terrain_id ==
				       terrain,
			       "edge forest hides nothing past itself");
		}
	}

	fill_plains(cells);
	for (y = PROTO_VIEW6_CENTER - 1; y <= PROTO_VIEW6_CENTER + 1; y++) {
		for (x = PROTO_VIEW6_CENTER - 1; x <= PROTO_VIEW6_CENTER + 1; x++) {
			if (x == PROTO_VIEW6_CENTER && y == PROTO_VIEW6_CENTER)
				continue;
			cells[(uint32_t)y * PROTO_VIEW6_SIDE + (uint32_t)x].terrain_id =
				PROTO_TERRAIN_FOREST;
		}
	}
	stitch_fog(cells);
	for (y = 0; y < (int)PROTO_VIEW6_SIDE; y++) {
		for (x = 0; x < (int)PROTO_VIEW6_SIDE; x++) {
			int near = x >= PROTO_VIEW6_CENTER - 1 && x <= PROTO_VIEW6_CENTER + 1 &&
				   y >= PROTO_VIEW6_CENTER - 1 && y <= PROTO_VIEW6_CENTER + 1;
			const struct proto_map6_cell *c =
				&cells[(uint32_t)y * PROTO_VIEW6_SIDE + (uint32_t)x];

			if (near && x == PROTO_VIEW6_CENTER && y == PROTO_VIEW6_CENTER)
				expect(c->terrain_id == PROTO_TERRAIN_PLAINS, "deep center stays");
			else if (near)
				expect(c->terrain_id == PROTO_TERRAIN_FOREST, "deep neighbor stays");
			else
				expect(c->terrain_id == 0 && c->flags == 0 && c->watermark == 0,
				       "deep forest hides the rest");
		}
	}

	fill_plains(cells);
	stitch_fog(cells);
	expect_open(cells, "open window stays");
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
	bytes = proto_scaffold_mem_bytes(stride);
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
	fill_leaf(base, 3, 13, 1);
	fill_leaf(base, 5, 15, 1);
	fill_leaf(base, 6, 16, 1);
	fill_leaf(base, 15, 19, 1);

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
	 * must not leak. The window stays inside leaf 0.
	 */
	expect(scaffold_stitch(base, bytes, 4, 4, &win, cells) == 0, "absent window");
	expect(win.origin_x == 0 && win.origin_y == 0, "absent origin");
	for (i = 0; i < PROTO_VIEW6_CELLS; i++) {
		expect(cells[i].terrain_id == 0 && cells[i].watermark == 0, "absent leaf is empty");
	}
	/* (0, 0) hangs off the world. The wire coordinate stays
	 * negative. Terrain comes from the wrapped leaf.
	 */
	expect(scaffold_stitch(base, bytes, 0, 0, &win, cells) == 0, "edge window");
	c = at(cells, -1, -1, win.origin_x, win.origin_y);
	expect(c->x == -1 && c->y == -1 && c->terrain_id == 19 && c->flags == 199 &&
		       c->watermark == 1015,
	       "wrapped corner");
	c = at(cells, -1, 0, win.origin_x, win.origin_y);
	expect(c->x == -1 && c->y == 0 && c->terrain_id == 13 && c->flags == 199 &&
		       c->watermark == 1003,
	       "wrapped west");

	/* Spawn cell (400, 200) is local (0, 0) of leaf 6. South and
	 * west leave the leaf. North and east stay on it.
	 */
	set_terrain(base, 2, 0, 199, PROTO_TERRAIN_COAST);
	expect(scaffold_cross_enterable(base, bytes, 400, 200, 0, -1, 6) == 1, "south coast");
	set_terrain(base, 2, 0, 199, PROTO_TERRAIN_WATER);
	expect(scaffold_cross_enterable(base, bytes, 400, 200, 0, -1, 6) == 0, "south water");
	set_terrain(base, 2, 0, 199, PROTO_TERRAIN_MOUNTAIN);
	expect(scaffold_cross_enterable(base, bytes, 400, 200, 0, -1, 6) == 0, "south mountain");
	set_terrain(base, 2, 0, 199, 0);
	expect(scaffold_cross_enterable(base, bytes, 400, 200, 0, -1, 6) == 1, "south unseen");
	set_terrain(base, 2, 0, 199, PROTO_TERRAIN_PLAINS);
	plant_body(base, 2, 0, 199, 0);
	expect(scaffold_cross_enterable(base, bytes, 400, 200, 0, -1, 6) == 0, "south occupied");
	plant_body(base, 2, 0, 199, PROTO_OBJECT_CARRIED);
	expect(scaffold_cross_enterable(base, bytes, 400, 200, 0, -1, 6) == 1, "south carried");
	{
		unsigned char *img = proto_scaffold_image(base, 2, 0);
		struct proto_map6_chunk *chunk = (struct proto_map6_chunk *)img;

		chunk->object_count = 0;
	}
	expect(scaffold_cross_enterable(base, bytes, 400, 200, -1, 0, 6) == 1, "west leaf");
	expect(scaffold_cross_enterable(base, bytes, 400, 200, 0, 1, 6) == 0, "north stays");
	expect(scaffold_cross_enterable(base, bytes, 400, 200, 1, 0, 6) == 0, "east stays");
	expect(scaffold_cross_enterable(base, bytes, 400, 200, 1, 1, 6) == 0, "diagonal");
	expect(scaffold_cross_enterable(base, bytes, 0, 200, -1, 0, 4) == 0, "west wrap absent");
	fill_leaf(base, 7, PROTO_TERRAIN_PLAINS, 1);
	expect(scaffold_cross_enterable(base, bytes, 0, 200, -1, 0, 4) == 1, "west wrap plains");

	free(base);
	fog_cases();
	if (failed != 0) {
		fprintf(stderr, "%d failed\n", failed);
		return 1;
	}
	printf("stitch_test ok\n");
	return 0;
}
