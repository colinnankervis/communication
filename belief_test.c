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
	expect(belief_encode(map, NULL, &frames, &count) == 0, "full encode");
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
	expect(belief_encode(map, &req, &frames, &count) == 0, "delta encode");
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
	expect(belief_encode(map, &req, &frames, &count) == 0, "mismatch encode");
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

int main(void)
{
	test_merge_and_file();
	test_frames();
	test_agent_path();
	if (failed) {
		fprintf(stderr, "belief_test failed\n");
		return 1;
	}
	return 0;
}
