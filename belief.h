/* Local belief map for one communication thread.
 * The thread is the only writer. Clients receive image bytes
 * and never a path. docs/architecture/map6.md.
 */
#ifndef COMMUNICATION_BELIEF_H
#define COMMUNICATION_BELIEF_H

#include "message/bus.h"
#include "view/view.h"

#include <stddef.h>
#include <stdint.h>

struct belief_map;

struct belief_frame {
	uint16_t type;
	uint8_t *bytes;
	uint32_t nbytes;
};

/* Optional one-line logger. A NULL function drops the line. */
void belief_set_note(void (*fn)(const char *line));

/* 0 when the published MAP6 image has a rectangular cell grid.
 * image_n may be the full cache or just the header and cells.
 */
int belief_world_size(const void *image, size_t image_n, uint32_t *width,
		      uint32_t *height, uint64_t *world_gen);

/* Every cell is terrain_id 0 and watermark 0. */
struct belief_map *belief_new(uint32_t width, uint32_t height, uint64_t world_gen);
void belief_free(struct belief_map *map);

uint32_t belief_width(const struct belief_map *map);
uint32_t belief_height(const struct belief_map *map);
const struct proto_map6_cell *belief_cells(const struct belief_map *map);
uint32_t belief_object_count(const struct belief_map *map);
const struct proto_map_object *belief_objects(const struct belief_map *map);
uint64_t belief_generation(const struct belief_map *map);
uint64_t belief_world_gen(const struct belief_map *map);
uint64_t belief_sim_tick(const struct belief_map *map);
/* Name bytes for that object. Not a C string. *len is 0 when absent. */
const uint8_t *belief_object_name(const struct belief_map *map, uint32_t index, uint16_t *len);
const char *belief_path(const struct belief_map *map);

/* Remember the belief file. A player path is
 * cwd/players/<name>/<basename>. An agent path is
 * cwd/agents/<name>/<caste>/<basename>. caste is NULL for a player.
 * The caste name is caste.display_name, for example harvest-1.
 * flush 0 does not create the directory. The basename is one path
 * component. 0 stored the path. -1 the name, the caste, or the
 * basename is unusable.
 */
int belief_set_file(struct belief_map *map, int agent, const char *name,
		    const char *caste, const char *basename, int flush);

/* Seen leaves only. Each leaf is one side×side image. A leaf that
 * has not been merged has no RAM image and no file. store_name is
 * the basename of root_store_location; a trailing .str is removed.
 * Player: cwd/players/<username>/<name>/leaf/<leaf>.str
 * Agent:  cwd/agents/<agent>/<caste>/<name>/leaf/<leaf>.str
 * flush 0 creates nothing. flush 1 creates those directories.
 * 0 stored the directory. -1 the arguments are unusable.
 */
struct belief_map *belief_leaves_new(uint16_t side, uint16_t leaves_wide,
				     uint64_t world_gen);
int belief_set_leaves(struct belief_map *map, int agent, const char *name,
		      const char *caste, const char *store_name, int flush);

/* flush 0 returns 0 and does not touch the disk. flush 1 loads an
 * existing file. A missing file is written empty. A short or bad
 * file is replaced with the empty image and written back.
 */
int belief_open(struct belief_map *map);

/* flush 0 or an empty path returns 0. Otherwise path.tmp, fsync,
 * rename, and fsync the parent directory.
 */
int belief_flush(struct belief_map *map);

/* Copy the viewport into this map by world coordinate. Cells outside
 * the world are skipped. An object inside the window is inserted or
 * updated. A remembered object inside the window that is absent from
 * objs is dropped. generation and sim_tick are stored and do not by
 * themselves return 1. A name change returns 1. Returns 1 when the
 * image changed, 0 when it did not, -1 when the arguments are unusable.
 * world_gen 0 against a map that already has a generation is a missed
 * leaf copy and is not merged. terrain_id 0 does not replace a terrain
 * this map has already stored.
 */
/* A missed copy leaves terrain_id 0 in the window. Copy the stored
 * terrain back into those cells. The published coordinates stay.
 */
void belief_hold_terrain(struct belief_map *map, struct proto_map6_cell *cells, uint32_t ncells);
int belief_merge(struct belief_map *map, const struct proto_view6_window *win,
		 const struct proto_map6_cell *cells, uint32_t ncells,
		 const struct proto_map_object *objs, uint32_t nobjs,
		 const struct proto_map6_pub *pubs, uint32_t npubs,
		 uint64_t generation, uint64_t sim_tick);

/* req NULL, or have_base 0, is a chunked full image. A matching
 * world_gen and have_base 1 is one MAP_DELTA of cells and objects
 * above watermark, or a full image when the ops would pass
 * PROTO_DELTA_MAX. A world_gen mismatch is a full image.
 * leaf_sel -1 is every live leaf. leaf_sel >= 0 is that leaf only.
 * *out is one malloc. Each frame's bytes is its own malloc.
 */
int belief_encode(const struct belief_map *map, const struct proto_view_map_request *req,
		  int leaf_sel, struct belief_frame **out, uint32_t *count);

/* 0 and *leaf_sel is the leaf to encode. -1 is every live leaf.
 * 1 means the body leaf is not published yet: send the flag grid
 * and no image. -1 means reserved is not a leaf selector.
 * body_leaf is the scaffold index, or -1 when the body is absent.
 * reserved 0 is every leaf. PROTO_VIEW_LEAF_BODY uses body_leaf.
 * reserved in 1..leaf_count is leaf reserved-1.
 */
int belief_select_leaf(const struct belief_map *map, uint32_t reserved, int body_leaf,
		       int *leaf_sel);

/* 0 filled the 32-byte flag grid from the in-memory leaves.
 * -1 when this map is not a leaf set.
 */
int belief_fill_grid(const struct belief_map *map, struct proto_view_leaf_grid *out);

/* 0 copied the local cell. -1 when that leaf is absent or the
 * coordinate is outside the leaf.
 */
int belief_leaf_cell(const struct belief_map *map, uint32_t index, int32_t local_x,
		     int32_t local_y, struct proto_map6_cell *out);

/* 0 when that object is stored on the leaf. *local_x and *local_y
 * are the leaf coordinates. -1 when it is absent.
 */
int belief_leaf_object(const struct belief_map *map, uint32_t index, uint64_t object_id,
		       int32_t *local_x, int32_t *local_y);

/* One MAP_DELTA of the cells and objects stored in win. A further
 * frame carries objects when they do not fit beside the cells.
 * *count is 0 when the window is outside the world. Returns -1 when
 * the arguments are unusable or the bytes cannot be packed.
 */
int belief_encode_window(const struct belief_map *map, const struct proto_view6_window *win,
			 uint64_t generation, uint64_t sim_tick,
			 struct belief_frame **out, uint32_t *count);

/* Remember container packs in RAM. They are not written to the belief
 * file. A pack already stored with the same items returns 0. A new
 * or changed pack returns 1. An id of 0 is skipped. The table keeps
 * 64 packs and drops the oldest when it is full.
 */
int belief_remember_packs(struct belief_map *map, const struct proto_msg_pack *packs,
			  uint32_t n);
void belief_frames_free(struct belief_frame *frames, uint32_t count);

#endif
