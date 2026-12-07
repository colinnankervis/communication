#include "belief.h"

#include <errno.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

static int failed;

static void expect(int cond, const char *what)
{
	if (cond)
		return;
	fprintf(stderr, "fail: %s\n", what);
	failed = 1;
}

static void fill_window(struct proto_view6_window *win, struct proto_map6_cell *cells,
			int32_t cx, int32_t cy, int32_t width, int32_t height,
			uint64_t world_gen, uint32_t terrain, uint64_t watermark)
{
	int ly;
	int lx;

	memset(win, 0, sizeof *win);
	win->origin_x = cx - (int32_t)PROTO_VIEW6_CENTER;
	win->origin_y = cy - (int32_t)PROTO_VIEW6_CENTER;
	win->world_gen = world_gen;
	for (ly = 0; ly < (int)PROTO_VIEW6_SIDE; ly++) {
		for (lx = 0; lx < (int)PROTO_VIEW6_SIDE; lx++) {
			struct proto_map6_cell *cell =
				&cells[(uint32_t)ly * PROTO_VIEW6_SIDE + (uint32_t)lx];

			memset(cell, 0, sizeof *cell);
			cell->x = win->origin_x + lx;
			cell->y = win->origin_y + ly;
			if (cell->x >= 0 && cell->y >= 0 && cell->x < width && cell->y < height) {
				cell->terrain_id = terrain;
				cell->watermark = watermark;
			}
		}
	}
}

static const struct proto_map6_cell *at(const struct belief_map *map, int x, int y)
{
	return &belief_cells(map)[(uint32_t)y * belief_width(map) + (uint32_t)x];
}

static void test_merge_and_file(void)
{
	struct belief_map *map;
	struct belief_map *again;
	struct proto_view6_window win;
	struct proto_map6_cell cells[PROTO_VIEW6_CELLS];
	struct proto_map_object obj;
	struct proto_map_object far_obj;
	char dir[] = "/tmp/belief-test-XXXXXX";
	char saved[PATH_MAX];
	const char *path;

	expect(mkdtemp(dir) != NULL, "temp dir");
	expect(getcwd(saved, sizeof saved) != NULL, "getcwd");
	expect(chdir(dir) == 0, "chdir");
	map = belief_new(20, 20, 7);
	expect(map != NULL, "new");
	expect(belief_object_count(map) == 0, "no objects");
	expect(at(map, 0, 0)->terrain_id == 0 && at(map, 19, 19)->watermark == 0, "empty cells");
	fill_window(&win, cells, 1, 1, 20, 20, 7, 4, 2);
	memset(&obj, 0, sizeof obj);
	obj.object_id = 11;
	obj.x = 1;
	obj.y = 1;
	obj.designation_id = 51;
	expect(belief_merge(map, &win, cells, PROTO_VIEW6_CELLS, &obj, 1, NULL, 0, 3, 2) == 1,
	       "merge changes");
	expect(at(map, 1, 1)->terrain_id == 4 && at(map, 1, 1)->watermark == 2, "seen cell");
	fill_window(&win, cells, 1, 1, 20, 20, 0, 0, 0);
	expect(belief_merge(map, &win, cells, PROTO_VIEW6_CELLS, &obj, 1, NULL, 0, 3, 2) == 0,
	       "missed generation stays quiet");
	expect(belief_world_gen(map) == 7 && at(map, 1, 1)->terrain_id == 4, "kept the cell");
	fill_window(&win, cells, 1, 1, 20, 20, 7, 0, 0);
	belief_hold_terrain(map, cells, PROTO_VIEW6_CELLS);
	expect(cells[PROTO_VIEW6_CENTER * PROTO_VIEW6_SIDE + PROTO_VIEW6_CENTER].terrain_id == 4,
	       "blank window keeps stored terrain");
	expect(at(map, 10, 10)->terrain_id == 0, "unseen stays 0");
	expect(belief_object_count(map) == 1, "object stored");
	memset(&far_obj, 0, sizeof far_obj);
	far_obj.object_id = 12;
	far_obj.x = 18;
	far_obj.y = 18;
	far_obj.designation_id = 20;
	fill_window(&win, cells, 18, 18, 20, 20, 7, 6, 4);
	expect(belief_merge(map, &win, cells, PROTO_VIEW6_CELLS, &far_obj, 1, NULL, 0, 4, 4) == 1,
	       "second merge");
	expect(belief_object_count(map) == 2, "both objects");
	fill_window(&win, cells, 1, 1, 20, 20, 7, 4, 2);
	expect(belief_merge(map, &win, cells, PROTO_VIEW6_CELLS, NULL, 0, NULL, 0, 5, 5) == 1,
	       "drop in window");
	expect(belief_object_count(map) == 1, "near object dropped");
	expect(belief_objects(map)[0].object_id == 12, "far object remains");
	fill_window(&win, cells, 18, 18, 20, 20, 7, 6, 4);
	expect(belief_merge(map, &win, cells, PROTO_VIEW6_CELLS, &far_obj, 1, NULL, 0, 9, 9) == 0,
	       "clock alone");
	expect(belief_generation(map) == 9 && belief_sim_tick(map) == 9, "clock stored");
	expect(belief_object_count(map) == 1 && belief_objects(map)[0].object_id == 12,
	       "clock keeps the object");
	expect(at(map, 18, 18)->terrain_id == 6 && at(map, 18, 18)->watermark == 4, "clock keeps the cell");
	{
		struct proto_map6_pub pub;
		uint16_t name_len = 0;
		const uint8_t *stored;

		memset(&pub, 0, sizeof pub);
		pub.object_id = 12;
		pub.name_len = 4;
		memcpy(pub.name, "hall", 4);
		expect(belief_merge(map, &win, cells, PROTO_VIEW6_CELLS, &far_obj, 1, &pub, 1, 9,
				    9) == 1,
		       "name change");
		stored = belief_object_name(map, 0, &name_len);
		expect(stored != NULL && name_len == 4 && memcmp(stored, "hall", 4) == 0,
		       "stored name");
		expect(belief_merge(map, &win, cells, PROTO_VIEW6_CELLS, &far_obj, 1, &pub, 1, 10,
				    10) == 0,
		       "same name");
	}
	expect(belief_set_file(map, 0, "Ada", NULL, "world.str", 1) == 0, "player path");
	path = belief_path(map);
	expect(path != NULL && strstr(path, "/players/Ada/world.str") != NULL, "player file");
	expect(belief_open(map) == 0, "create missing");
	expect(access(path, F_OK) == 0, "file exists");
	again = belief_new(20, 20, 7);
	expect(belief_set_file(again, 0, "Ada", NULL, "world.str", 1) == 0, "reload path");
	expect(belief_open(again) == 0, "reload");
	expect(at(again, 1, 1)->terrain_id == at(map, 1, 1)->terrain_id, "reloaded terrain");
	expect(belief_object_count(again) == 1 && belief_objects(again)[0].object_id == 12,
	       "reloaded object");
	belief_free(again);
	belief_free(map);
	expect(chdir(saved) == 0, "restore cwd");
	(void)dir;
}

static void test_frames(void)
{
	struct belief_map *map;
	struct proto_view6_window win;
	struct proto_map6_cell cells[PROTO_VIEW6_CELLS];
	struct proto_view_map_request req;
	struct belief_frame *frames = NULL;
	uint32_t count = 0;
	uint32_t i;
	struct proto_view_snapshot snap;
	struct proto_view6_window got;

	map = belief_new(4, 3, 9);
	fill_window(&win, cells, 1, 1, 4, 3, 9, 2, 1);
	expect(belief_merge(map, &win, cells, PROTO_VIEW6_CELLS, NULL, 0, NULL, 0, 1, 1) == 1,
	       "seed");
	expect(belief_encode(map, NULL, -1, &frames, &count) == 0, "full encode");
	expect(count == 3, "one frame per row");
	for (i = 0; i < count; i++) {
		expect(frames[i].type == (uint16_t)PROTO_VIEW_MAP_IMAGE, "image type");
		expect(frames[i].nbytes >= sizeof snap + sizeof got, "frame size");
		memcpy(&snap, frames[i].bytes, sizeof snap);
		memcpy(&got, frames[i].bytes + sizeof snap, sizeof got);
		expect(got.origin_x == 0 && got.origin_y == (int32_t)i, "row origin");
		expect(snap.cell_count == 4, "row width");
		if (i + 1u < count)
			expect((snap.flags & (uint32_t)PROTO_VIEW_MORE) != 0, "more set");
		else
			expect((snap.flags & (uint32_t)PROTO_VIEW_MORE) == 0, "last clear");
	}
	belief_frames_free(frames, count);
	frames = NULL;
	memset(&req, 0, sizeof req);
	req.world_gen = 9;
	req.watermark = 0;
	req.have_base = 1;
	expect(belief_encode(map, &req, -1, &frames, &count) == 0, "delta encode");
	expect(count == 1 && frames[0].type == (uint16_t)PROTO_VIEW_MAP_DELTA, "one delta");
	{
		struct proto_view_map_delta delta;

		memcpy(&delta, frames[0].bytes, sizeof delta);
		expect(delta.world_gen == 9 && delta.base_watermark == 0, "delta names base");
		expect(delta.op_count > 0, "newer cells");
	}
	belief_frames_free(frames, count);
	frames = NULL;
	req.world_gen = 8;
	expect(belief_encode(map, &req, -1, &frames, &count) == 0, "mismatch encode");
	expect(count == 3 && frames[0].type == (uint16_t)PROTO_VIEW_MAP_IMAGE, "full fallback");
	belief_frames_free(frames, count);
	frames = NULL;
	expect(belief_encode_window(map, &win, 4, 6, &frames, &count) == 0, "window encode");
	expect(count == 1 && frames[0].type == (uint16_t)PROTO_VIEW_MAP_DELTA, "window delta");
	{
		struct proto_view_map_delta delta;

		memcpy(&delta, frames[0].bytes, sizeof delta);
		expect(delta.world_gen == 9 && delta.ruleset_id == 6u, "window names the map");
		expect(delta.generation == 4 && delta.sim_tick == 6, "window names the tick");
		expect(delta.op_count > 0 && (delta.flags & (uint32_t)PROTO_VIEW_MORE) == 0,
		       "window cells");
	}
	belief_frames_free(frames, count);
	belief_free(map);
}

static void test_agent_path(void)
{
	struct belief_map *map;
	struct belief_map *second;
	struct belief_map *typed;
	struct belief_map *bad;
	char dir[] = "/tmp/belief-agent-XXXXXX";
	char saved[PATH_MAX];
	const char *path;
	const char *other;

	expect(mkdtemp(dir) != NULL, "agent temp");
	expect(getcwd(saved, sizeof saved) != NULL, "agent getcwd");
	expect(chdir(dir) == 0, "agent chdir");
	map = belief_new(2, 2, 1);
	expect(belief_set_file(map, 1, "Scout", "harvest-1", "root.str", 0) == 0, "agent path set");
	path = belief_path(map);
	expect(path != NULL && strstr(path, "/agents/Scout/harvest-1/root.str") != NULL,
	       "agent file");
	expect(belief_open(map) == 0, "ram open");
	expect(access(path, F_OK) != 0, "flush off writes nothing");
	belief_free(map);
	typed = belief_new(2, 2, 1);
	expect(belief_set_file(typed, 1, "Scout", "tree-cutter-12", "root.str", 0) == 0,
	       "hyphen in caste type");
	path = belief_path(typed);
	expect(path != NULL && strstr(path, "/agents/Scout/tree-cutter-12/root.str") != NULL,
	       "typed caste file");
	belief_free(typed);
	map = belief_new(2, 2, 1);
	expect(belief_set_file(map, 1, "Scout", "harvest-1", "root.str", 1) == 0, "first caste");
	path = belief_path(map);
	expect(belief_open(map) == 0, "create first");
	expect(path != NULL && access(path, F_OK) == 0, "first file exists");
	second = belief_new(2, 2, 1);
	expect(belief_set_file(second, 1, "Scout", "harvest-2", "root.str", 1) == 0, "second caste");
	other = belief_path(second);
	expect(other != NULL && strstr(other, "/agents/Scout/harvest-2/root.str") != NULL,
	       "second file");
	expect(path != NULL && other != NULL && strcmp(path, other) != 0, "distinct paths");
	expect(belief_open(second) == 0, "create second");
	expect(access(other, F_OK) == 0, "second file exists");
	bad = belief_new(2, 2, 1);
	expect(belief_set_file(bad, 1, "Scout", "harvest", "root.str", 1) != 0,
	       "caste needs an ordinal");
	expect(belief_path(bad) == NULL, "bare caste stores no path");
	expect(belief_set_file(bad, 1, "Scout", "harvest-01", "root.str", 1) != 0,
	       "no leading zero");
	expect(belief_path(bad) == NULL, "leading zero stores no path");
	expect(belief_set_file(bad, 1, "Scout", "harvest/1", "root.str", 1) != 0, "caste slash");
	expect(belief_path(bad) == NULL, "slash stores no path");
	expect(belief_set_file(bad, 1, "Scout", NULL, "root.str", 1) != 0, "agent caste required");
	belief_free(bad);
	belief_free(second);
	belief_free(map);
	expect(chdir(saved) == 0, "agent restore");
}

static int cells_in_box(const struct belief_frame *frame, int32_t x0, int32_t x1, int32_t y0,
		       int32_t y1)
{
	struct proto_view_snapshot snap;
	const struct proto_map6_cell *got;
	uint32_t i;
	size_t need;

	if (frame->nbytes < sizeof snap + sizeof(struct proto_view6_window))
		return 0;
	memcpy(&snap, frame->bytes, sizeof snap);
	need = sizeof snap + sizeof(struct proto_view6_window) +
	       (size_t)snap.cell_count * sizeof *got;
	if (frame->nbytes < need)
		return 0;
	got = (const struct proto_map6_cell *)(frame->bytes + sizeof snap +
					       sizeof(struct proto_view6_window));
	for (i = 0; i < snap.cell_count; i++) {
		if (got[i].x < x0 || got[i].x >= x1 || got[i].y < y0 || got[i].y >= y1)
			return 0;
	}
	return snap.cell_count > 0;
}

static void paint_window(struct proto_view6_window *win, struct proto_map6_cell *cells, int32_t cx,
			 int32_t cy, uint64_t world_gen, uint32_t terrain)
{
	int ly;
	int lx;

	memset(win, 0, sizeof *win);
	win->origin_x = cx - (int32_t)PROTO_VIEW6_CENTER;
	win->origin_y = cy - (int32_t)PROTO_VIEW6_CENTER;
	win->world_gen = world_gen;
	for (ly = 0; ly < (int)PROTO_VIEW6_SIDE; ly++) {
		for (lx = 0; lx < (int)PROTO_VIEW6_SIDE; lx++) {
			struct proto_map6_cell *cell =
				&cells[(uint32_t)ly * PROTO_VIEW6_SIDE + (uint32_t)lx];

			memset(cell, 0, sizeof *cell);
			cell->x = win->origin_x + lx;
			cell->y = win->origin_y + ly;
			cell->terrain_id = terrain;
			cell->watermark = 3;
		}
	}
}

static void test_leaves(void)
{
	struct belief_map *map;
	struct proto_view6_window win;
	struct proto_map6_cell cells[PROTO_VIEW6_CELLS];
	struct proto_view_leaf_grid grid;
	struct proto_map6_cell got;
	struct proto_map_object obj;
	struct belief_frame *frames = NULL;
	uint32_t count = 0;
	uint8_t before[PROTO_SCAFFOLD_LEAVES];
	int sel = 99;
	int32_t lx = 0;
	int32_t ly = 0;
	uint32_t i;
	int outside = 0;

	expect(sizeof grid == 32u, "grid is 32 bytes");
	map = belief_leaves_new(200, 4, 42);
	expect(map != NULL, "leaf map");
	paint_window(&win, cells, 500, 300, 42, PROTO_TERRAIN_PLAINS);
	expect(belief_merge(map, &win, cells, PROTO_VIEW6_CELLS, NULL, 0, NULL, 0, 1, 1) == 1,
	       "interior merge");
	paint_window(&win, cells, 500, 300, 0, 0);
	expect(belief_merge(map, &win, cells, PROTO_VIEW6_CELLS, NULL, 0, NULL, 0, 1, 1) == 0,
	       "missed leaf generation stays quiet");
	expect(belief_world_gen(map) == 42, "leaf generation held");
	paint_window(&win, cells, 500, 300, 42, 0);
	expect(belief_merge(map, &win, cells, PROTO_VIEW6_CELLS, NULL, 0, NULL, 0, 1, 1) == 0,
	       "blank copy keeps plains");
	expect(belief_leaf_cell(map, 6, 100, 100, &got) == 0 &&
		       got.terrain_id == PROTO_TERRAIN_PLAINS,
	       "plains remain");
	paint_window(&win, cells, 500, 300, 42, PROTO_TERRAIN_PLAINS);
	expect(belief_fill_grid(map, &grid) == 0, "grid");
	expect(grid.leaves_wide == 4 && grid.side == 200 && grid.leaf_count == 16, "grid shape");
	expect(grid.world_gen == 42 && grid.reserved == 0, "grid world");
	expect(grid.live[6] == 1, "leaf 6 live");
	for (i = 0; i < PROTO_SCAFFOLD_LEAVES; i++) {
		if (i == 6)
			continue;
		expect(grid.live[i] == 0, "only leaf 6");
	}
	memcpy(before, grid.live, sizeof before);

	paint_window(&win, cells, 400, 200, 42, 0);
	expect(belief_merge(map, &win, cells, PROTO_VIEW6_CELLS, NULL, 0, NULL, 0, 2, 2) == 1,
	       "corner merge");
	expect(belief_fill_grid(map, &grid) == 0, "grid after corner");
	expect(grid.live[1] == 1 && grid.live[2] == 1 && grid.live[5] == 1 && grid.live[6] == 1,
	       "four corner leaves");
	expect(memcmp(before, grid.live, sizeof before) != 0, "a new leaf emits again");
	expect(belief_leaf_cell(map, 1, 196, 196, &got) == 0 && got.terrain_id == 0,
	       "terrain 0 corner is stored");

	paint_window(&win, cells, 0, 0, 42, PROTO_TERRAIN_PLAINS);
	memset(&obj, 0, sizeof obj);
	obj.object_id = 9;
	obj.x = -1;
	obj.y = 0;
	obj.designation_id = 30;
	expect(belief_merge(map, &win, cells, PROTO_VIEW6_CELLS, &obj, 1, NULL, 0, 3, 3) == 1,
	       "wrap merge");
	expect(belief_leaf_cell(map, 3, 199, 0, &got) == 0 && got.terrain_id == PROTO_TERRAIN_PLAINS,
	       "wrapped cell");
	expect(belief_leaf_object(map, 3, 9, &lx, &ly) == 0 && lx == 199 && ly == 0,
	       "wrapped object");
	expect(belief_fill_grid(map, &grid) == 0 && grid.live[0] == 1 && grid.live[3] == 1 &&
		       grid.live[12] == 1 && grid.live[15] == 1,
	       "wrapped leaves");

	expect(belief_select_leaf(map, 7, -1, &sel) == 0 && sel == 6, "reserved 7 is leaf 6");
	expect(belief_select_leaf(map, 1, -1, &sel) == 0 && sel == 0, "reserved 1 is leaf 0");
	expect(belief_select_leaf(map, 0, -1, &sel) == 0 && sel == -1, "reserved 0 is every leaf");
	expect(belief_select_leaf(map, PROTO_VIEW_LEAF_BODY, 6, &sel) == 0 && sel == 6, "body leaf");
	expect(belief_select_leaf(map, PROTO_VIEW_LEAF_BODY, -1, &sel) == 1, "body missing");
	expect(belief_select_leaf(map, 17, -1, &sel) == -1, "past leaf_count");

	expect(belief_encode(map, NULL, 6, &frames, &count) == 0, "encode leaf 6");
	expect(count == 200u, "one frame per row");
	for (i = 0; i < count; i++)
		expect(cells_in_box(&frames[i], 400, 600, 200, 400), "leaf 6 only");
	belief_frames_free(frames, count);
	frames = NULL;
	expect(belief_encode(map, NULL, 4, &frames, &count) == 0 && count == 0, "absent leaf 4");
	belief_frames_free(frames, count);
	frames = NULL;
	expect(belief_encode(map, NULL, -1, &frames, &count) == 0 && count > 200u, "every live leaf");
	for (i = 0; i < count; i++) {
		struct proto_view_snapshot snap;
		const struct proto_map6_cell *one;
		uint32_t c;

		if (frames[i].nbytes < sizeof snap + sizeof(struct proto_view6_window))
			continue;
		memcpy(&snap, frames[i].bytes, sizeof snap);
		one = (const struct proto_map6_cell *)(frames[i].bytes + sizeof snap +
						       sizeof(struct proto_view6_window));
		for (c = 0; c < snap.cell_count; c++) {
			if (one[c].x < 400)
				outside = 1;
		}
	}
	expect(outside, "the whole image includes another leaf");
	belief_frames_free(frames, count);
	belief_free(map);
}

static void test_leaf_path(void)
{
	struct belief_map *map;
	struct belief_map *agent;
	struct belief_map *again;
	struct proto_view6_window win;
	struct proto_map6_cell cells[PROTO_VIEW6_CELLS];
	struct proto_map6_cell got;
	char dir[] = "/tmp/belief-leaf-XXXXXX";
	char saved[PATH_MAX];
	char file[PATH_MAX];
	const char *path;
	int n;

	expect(mkdtemp(dir) != NULL, "leaf temp dir");
	expect(getcwd(saved, sizeof saved) != NULL, "leaf getcwd");
	expect(chdir(dir) == 0, "leaf chdir");
	map = belief_leaves_new(200, 4, 42);
	expect(map != NULL, "leaf map");
	expect(belief_set_leaves(map, 0, "Ada", NULL, "world.str", 1) == 0, "player leaves");
	path = belief_path(map);
	expect(path != NULL && strstr(path, "/players/Ada/world") != NULL, "player directory");
	expect(path != NULL && strstr(path, "/leaf") == NULL, "path is the basename");
	paint_window(&win, cells, 400, 200, 42, PROTO_TERRAIN_PLAINS);
	expect(belief_merge(map, &win, cells, PROTO_VIEW6_CELLS, NULL, 0, NULL, 0, 1, 1) == 1,
	       "leaf merge");
	expect(belief_flush(map) == 0, "leaf flush");
	n = snprintf(file, sizeof file, "%s/leaf/6.str", path);
	expect(n > 0 && (size_t)n < sizeof file && access(file, F_OK) == 0, "leaf file");
	n = snprintf(file, sizeof file, "%s/6.str", path);
	expect(n > 0 && (size_t)n < sizeof file && access(file, F_OK) != 0, "old path is absent");
	again = belief_leaves_new(200, 4, 42);
	expect(belief_set_leaves(again, 0, "Ada", NULL, "world.str", 1) == 0, "reload leaves");
	expect(belief_open(again) == 0, "reload leaf");
	expect(belief_leaf_cell(again, 6, 0, 0, &got) == 0 &&
		       got.terrain_id == PROTO_TERRAIN_PLAINS,
	       "reloaded leaf cell");
	agent = belief_leaves_new(200, 4, 42);
	expect(belief_set_leaves(agent, 1, "Scout", "harvest-1", "world.str", 1) == 0,
	       "agent leaves");
	path = belief_path(agent);
	expect(path != NULL && strstr(path, "/agents/Scout/harvest-1/world") != NULL,
	       "agent directory");
	expect(belief_merge(agent, &win, cells, PROTO_VIEW6_CELLS, NULL, 0, NULL, 0, 1, 1) == 1,
	       "agent merge");
	expect(belief_flush(agent) == 0, "agent flush");
	n = snprintf(file, sizeof file, "%s/leaf/6.str", path);
	expect(n > 0 && (size_t)n < sizeof file && access(file, F_OK) == 0, "agent leaf file");
	belief_free(agent);
	belief_free(again);
	belief_free(map);
	expect(chdir(saved) == 0, "restore leaf cwd");
}

struct cargo_seen {
	uint64_t account_id;
	uint64_t object_id;
	uint32_t designation_id;
	int32_t quantity;
};

static int frame_has_cargo(const struct belief_frame *frames, uint32_t count,
			   const struct cargo_seen *want)
{
	uint32_t f;

	for (f = 0; f < count; f++) {
		struct proto_view_map_delta delta;
		const uint8_t *p;
		size_t at;
		uint32_t op;

		if (frames[f].type != (uint16_t)PROTO_VIEW_MAP_DELTA ||
		    frames[f].nbytes < sizeof delta + sizeof(struct proto_view6_window))
			continue;
		memcpy(&delta, frames[f].bytes, sizeof delta);
		p = frames[f].bytes;
		at = sizeof delta + sizeof(struct proto_view6_window);
		for (op = 0; op < delta.op_count; op++) {
			struct proto_delta_op hdr;
			uint64_t account_id;
			uint64_t object_id;
			uint32_t kind;
			int32_t qty;

			if (at + sizeof hdr > frames[f].nbytes)
				return 0;
			memcpy(&hdr, p + at, sizeof hdr);
			at += sizeof hdr;
			if (at + hdr.nbytes > frames[f].nbytes)
				return 0;
			if (hdr.code == (uint16_t)PROTO_DELTA_CARGO_REPLACE && hdr.nbytes == 28u) {
				memcpy(&account_id, p + at, sizeof account_id);
				memcpy(&object_id, p + at + 8, sizeof object_id);
				memcpy(&kind, p + at + 16, sizeof kind);
				memcpy(&qty, p + at + 20, sizeof qty);
				if (account_id == want->account_id && object_id == want->object_id &&
				    kind == want->designation_id && qty == want->quantity)
					return 1;
			}
			at += hdr.nbytes;
		}
	}
	return 0;
}

static void test_packs(void)
{
	struct belief_map *flat;
	struct belief_map *leaves;
	struct proto_view6_window win;
	struct proto_map6_cell cells[PROTO_VIEW6_CELLS];
	struct proto_map_object obj;
	struct proto_msg_pack pack;
	struct belief_frame *frames = NULL;
	uint32_t count = 0;
	struct cargo_seen want;
	int32_t lx = 0;
	int32_t ly = 0;

	flat = belief_new(20, 20, 7);
	expect(flat != NULL, "flat pack map");
	fill_window(&win, cells, 10, 10, 20, 20, 7, 1, 1);
	memset(&obj, 0, sizeof obj);
	obj.object_id = 1049;
	obj.x = 10;
	obj.y = 10;
	obj.designation_id = 20;
	expect(belief_merge(flat, &win, cells, PROTO_VIEW6_CELLS, &obj, 1, NULL, 0, 1, 1) == 1,
	       "flat hall");
	memset(&pack, 0, sizeof pack);
	pack.object_id = 1049;
	pack.count = 0;
	pack.cap = PROTO_MAP6_CARGO_CAP;
	expect(belief_remember_packs(flat, &pack, 1) == 1, "remember empty");
	expect(belief_remember_packs(flat, &pack, 1) == 0, "same empty pack");
	pack.object_id = 0;
	expect(belief_remember_packs(flat, &pack, 1) == 0, "id 0 is skipped");
	pack.object_id = 1049;
	pack.count = 9;
	expect(belief_remember_packs(flat, &pack, 1) == 0, "count past 8 is skipped");
	expect(belief_encode_window(flat, &win, 4, 6, &frames, &count) == 0, "flat encode");
	memset(&want, 0, sizeof want);
	want.account_id = 1049;
	expect(frame_has_cargo(frames, count, &want), "empty pack is a marker");
	belief_frames_free(frames, count);
	frames = NULL;
	memset(&pack, 0, sizeof pack);
	pack.object_id = 1049;
	pack.count = 1;
	pack.cap = PROTO_MAP6_CARGO_CAP;
	pack.item_id[0] = 1052;
	pack.item_kind[0] = 11;
	pack.item_qty[0] = 1;
	expect(belief_remember_packs(flat, &pack, 1) == 1, "remember meat");
	expect(belief_encode_window(flat, &win, 4, 6, &frames, &count) == 0, "flat meat encode");
	want.object_id = 1052;
	want.designation_id = 11;
	want.quantity = 1;
	expect(frame_has_cargo(frames, count, &want), "meat item is a replace");
	want.object_id = 0;
	want.designation_id = 0;
	want.quantity = 0;
	expect(!frame_has_cargo(frames, count, &want), "a filled pack is not a marker");
	belief_frames_free(frames, count);
	belief_free(flat);

	leaves = belief_leaves_new(200, 4, 42);
	expect(leaves != NULL, "leaf pack map");
	paint_window(&win, cells, 10, 0, 42, PROTO_TERRAIN_PLAINS);
	memset(&obj, 0, sizeof obj);
	obj.object_id = 1049;
	obj.x = 9;
	obj.y = -1;
	obj.designation_id = 20;
	expect(belief_merge(leaves, &win, cells, PROTO_VIEW6_CELLS, &obj, 1, NULL, 0, 1, 1) == 1,
	       "edge hall");
	expect(belief_leaf_object(leaves, 12, 1049, &lx, &ly) == 0 && lx == 9 && ly == 199,
	       "hall sits on leaf 12");
	memset(&pack, 0, sizeof pack);
	pack.object_id = 1049;
	pack.count = 0;
	pack.cap = PROTO_MAP6_CARGO_CAP;
	expect(belief_remember_packs(leaves, &pack, 1) == 1, "remember leaf pack");
	expect(belief_encode_window(leaves, &win, 4, 6, &frames, &count) == 0, "leaf encode");
	memset(&want, 0, sizeof want);
	want.account_id = 1049;
	expect(frame_has_cargo(frames, count, &want), "leaf window carries the marker");
	belief_frames_free(frames, count);
	frames = NULL;
	paint_window(&win, cells, 400, 200, 42, PROTO_TERRAIN_PLAINS);
	expect(belief_encode_window(leaves, &win, 4, 6, &frames, &count) == 0, "other window");
	expect(!frame_has_cargo(frames, count, &want), "a far window omits the pack");
	belief_frames_free(frames, count);
	belief_free(leaves);
}

int main(void)
{
	test_merge_and_file();
	test_frames();
	test_agent_path();
	test_leaves();
	test_leaf_path();
	test_packs();
	if (failed) {
		fprintf(stderr, "belief_test failed\n");
		return 1;
	}
	return 0;
}
