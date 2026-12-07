#include "belief.h"

#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>
#include <limits.h>

struct belief_leaf {
	int live;
	int dirty;
	uint64_t generation;
	uint64_t sim_tick;
	struct proto_map6_cell *cells;
	struct proto_map_object objects[PROTO_MAP6_OBJECT_CAP];
	uint16_t name_len[PROTO_MAP6_OBJECT_CAP];
	uint8_t name[PROTO_MAP6_OBJECT_CAP][PROTO_VIEW_NAME_MAX];
	uint32_t object_count;
};

#define BELIEF_PACK_KEEP 64u

struct belief_pack {
	uint64_t object_id;
	uint32_t count;
	uint32_t cap;
	uint64_t item_id[PROTO_MAP6_CARGO_CAP];
	uint32_t item_kind[PROTO_MAP6_CARGO_CAP];
	int32_t item_qty[PROTO_MAP6_CARGO_CAP];
};

struct belief_map {
	uint32_t width;
	uint32_t height;
	uint64_t world_gen;
	uint64_t generation;
	uint64_t sim_tick;
	int flush;
	struct proto_map6_cell *cells;
	struct proto_map_object objects[PROTO_MAP6_OBJECT_CAP];
	uint16_t name_len[PROTO_MAP6_OBJECT_CAP];
	uint8_t name[PROTO_MAP6_OBJECT_CAP][PROTO_VIEW_NAME_MAX];
	uint32_t object_count;
	char path[PATH_MAX];
	int leaf_mode;
	uint16_t side;
	uint16_t leaves_wide;
	uint32_t leaf_count;
	struct belief_leaf *leaves;
	struct belief_pack packs[BELIEF_PACK_KEEP];
	uint32_t pack_n;
};

static void (*belief_note)(const char *line);

void belief_set_note(void (*fn)(const char *line))
{
	belief_note = fn;
}

static void blog(const char *line)
{
	if (belief_note != NULL && line != NULL)
		belief_note(line);
}

static int grid_ok(uint32_t width, uint32_t height)
{
	if (width == 0 || height == 0)
		return 0;
	if (width > PROTO_MAP6_SIDE_MAX || height > PROTO_MAP6_SIDE_MAX)
		return 0;
	if ((uint64_t)width * (uint64_t)height > PROTO_MAP6_CELL_CAP)
		return 0;
	return 1;
}

int belief_world_size(const void *image, size_t image_n, uint32_t *width,
		      uint32_t *height, uint64_t *world_gen)
{
	const struct proto_map6_chunk *chunk;
	const struct proto_map6_cell *src;
	uint32_t w = 0;
	uint32_t i;

	if (image == NULL || width == NULL || height == NULL || world_gen == NULL)
		return -1;
	if (image_n < sizeof *chunk)
		return -1;
	chunk = image;
	if (chunk->magic != PROTO_MAP6_MAGIC ||
	    chunk->version != (uint16_t)PROTO_MAP6_VERSION ||
	    chunk->cell_count == 0 || chunk->cell_count > PROTO_MAP6_CELL_CAP)
		return -1;
	if (image_n < sizeof *chunk +
			      (size_t)chunk->cell_count * sizeof(struct proto_map6_cell))
		return -1;
	src = (const struct proto_map6_cell *)(chunk + 1);
	for (i = 0; i < chunk->cell_count; i++) {
		if (src[i].y != 0 || src[i].x != (int32_t)w)
			break;
		w++;
	}
	if (w == 0 || chunk->cell_count % w != 0)
		return -1;
	*width = w;
	*height = chunk->cell_count / w;
	*world_gen = chunk->world_gen;
	if (!grid_ok(*width, *height))
		return -1;
	return 0;
}

struct belief_map *belief_new(uint32_t width, uint32_t height, uint64_t world_gen)
{
	struct belief_map *map;
	uint32_t n;
	uint32_t i;

	if (!grid_ok(width, height))
		return NULL;
	map = calloc(1, sizeof *map);
	if (map == NULL)
		return NULL;
	n = width * height;
	map->cells = calloc(n, sizeof *map->cells);
	if (map->cells == NULL) {
		free(map);
		return NULL;
	}
	map->width = width;
	map->height = height;
	map->world_gen = world_gen;
	for (i = 0; i < n; i++) {
		map->cells[i].x = (int32_t)(i % width);
		map->cells[i].y = (int32_t)(i / width);
	}
	return map;
}

static void leaves_reset(struct belief_map *map)
{
	uint32_t i;

	if (map->leaves == NULL)
		return;
	for (i = 0; i < map->leaf_count; i++) {
		struct belief_leaf *leaf = &map->leaves[i];

		free(leaf->cells);
		memset(leaf, 0, sizeof *leaf);
	}
}

void belief_free(struct belief_map *map)
{
	if (map == NULL)
		return;
	leaves_reset(map);
	free(map->leaves);
	free(map->cells);
	free(map);
}

uint32_t belief_width(const struct belief_map *map)
{
	return map == NULL ? 0u : map->width;
}

uint32_t belief_height(const struct belief_map *map)
{
	return map == NULL ? 0u : map->height;
}

const struct proto_map6_cell *belief_cells(const struct belief_map *map)
{
	return map == NULL ? NULL : map->cells;
}

uint32_t belief_object_count(const struct belief_map *map)
{
	return map == NULL ? 0u : map->object_count;
}

const struct proto_map_object *belief_objects(const struct belief_map *map)
{
	return map == NULL ? NULL : map->objects;
}

uint64_t belief_generation(const struct belief_map *map)
{
	return map == NULL ? 0u : map->generation;
}

uint64_t belief_world_gen(const struct belief_map *map)
{
	return map == NULL ? 0u : map->world_gen;
}

uint64_t belief_sim_tick(const struct belief_map *map)
{
	return map == NULL ? 0u : map->sim_tick;
}

const uint8_t *belief_object_name(const struct belief_map *map, uint32_t index, uint16_t *len)
{
	if (len != NULL)
		*len = 0;
	if (map == NULL || index >= map->object_count)
		return NULL;
	if (len != NULL)
		*len = map->name_len[index];
	return map->name[index];
}

const char *belief_path(const struct belief_map *map)
{
	if (map == NULL || map->path[0] == '\0')
		return NULL;
	return map->path;
}

static int component_ok(const char *text, size_t max_n)
{
	size_t n;
	size_t i;

	if (text == NULL)
		return 0;
	n = strlen(text);
	if (n == 0 || n > max_n)
		return 0;
	if (strcmp(text, ".") == 0 || strcmp(text, "..") == 0)
		return 0;
	for (i = 0; i < n; i++) {
		unsigned char c = (unsigned char)text[i];

		if (c == '/' || c == '\0')
			return 0;
	}
	return 1;
}

static int name_ok(const char *text)
{
	size_t n;
	size_t i;
	unsigned char c;

	if (!component_ok(text, PROTO_USERNAME_MAX))
		return 0;
	c = (unsigned char)text[0];
	if (!((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z')))
		return 0;
	n = strlen(text);
	for (i = 1; i < n; i++) {
		c = (unsigned char)text[i];
		if ((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') ||
		    (c >= '0' && c <= '9') || c == '_')
			continue;
		return 0;
	}
	return 1;
}

/* caste.display_name is CONCAT(caste_type, '-', ordinal).
 * caste_type is 1..32 of letter, digit, underscore, and hyphen.
 * The ordinal is an unsigned integer of at least 1, with no leading zero.
 * CONCAT of that integer is at most 10 digits.
 */
static int caste_ok(const char *text)
{
	size_t n;
	size_t i;
	size_t hyphen = 0;
	size_t suffix;
	unsigned char c;

	if (!component_ok(text, 64))
		return 0;
	n = strlen(text);
	c = (unsigned char)text[0];
	if (!((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z')))
		return 0;
	for (i = 0; i < n; i++) {
		c = (unsigned char)text[i];
		if ((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') ||
		    (c >= '0' && c <= '9') || c == '_' || c == '-') {
			if (c == '-')
				hyphen = i;
			continue;
		}
		return 0;
	}
	if (hyphen == 0 || hyphen > 32 || hyphen + 1 >= n)
		return 0;
	suffix = n - (hyphen + 1);
	if (suffix == 0 || suffix > 10 || text[hyphen + 1] == '0')
		return 0;
	for (i = hyphen + 1; i < n; i++) {
		if (text[i] < '0' || text[i] > '9')
			return 0;
	}
	return 1;
}

int belief_set_file(struct belief_map *map, int agent, const char *name,
		    const char *caste, const char *basename, int flush)
{
	char cwd[PATH_MAX];
	char dir[PATH_MAX];
	int n;

	if (map == NULL || !name_ok(name) || !component_ok(basename, 200))
		return -1;
	if (agent && !caste_ok(caste))
		return -1;
	if (getcwd(cwd, sizeof cwd) == NULL)
		return -1;
	if (agent)
		n = snprintf(map->path, sizeof map->path, "%s/agents/%s/%s/%s",
			     cwd, name, caste, basename);
	else
		n = snprintf(map->path, sizeof map->path, "%s/players/%s/%s",
			     cwd, name, basename);
	if (n < 0 || (size_t)n >= sizeof map->path) {
		map->path[0] = '\0';
		return -1;
	}
	map->flush = 0;
	if (!flush)
		return 0;
	if (mkdir(cwd, 0755) != 0 && errno != EEXIST)
		goto fail;
	n = snprintf(dir, sizeof dir, "%s/%s", cwd, agent ? "agents" : "players");
	if (n < 0 || (size_t)n >= sizeof dir)
		goto fail;
	if (mkdir(dir, 0755) != 0 && errno != EEXIST)
		goto fail;
	n = snprintf(dir, sizeof dir, "%s/%s/%s", cwd, agent ? "agents" : "players", name);
	if (n < 0 || (size_t)n >= sizeof dir)
		goto fail;
	if (mkdir(dir, 0755) != 0 && errno != EEXIST)
		goto fail;
	if (agent) {
		n = snprintf(dir, sizeof dir, "%s/agents/%s/%s", cwd, name, caste);
		if (n < 0 || (size_t)n >= sizeof dir)
			goto fail;
		if (mkdir(dir, 0755) != 0 && errno != EEXIST)
			goto fail;
	}
	map->flush = 1;
	return 0;
fail:
	map->path[0] = '\0';
	return -1;
}

static int write_full(int fd, const void *buf, size_t n)
{
	const unsigned char *p = buf;

	while (n > 0) {
		ssize_t wrote = write(fd, p, n);

		if (wrote < 0) {
			if (errno == EINTR)
				continue;
			return -1;
		}
		if (wrote == 0) {
			errno = EIO;
			return -1;
		}
		p += (size_t)wrote;
		n -= (size_t)wrote;
	}
	return 0;
}

static int fsync_parent(const char *path)
{
	char dir[PATH_MAX];
	const char *slash;
	int fd;

	slash = strrchr(path, '/');
	if (slash == NULL || slash == path)
		fd = open(slash == path ? "/" : ".", O_RDONLY | O_DIRECTORY | O_CLOEXEC);
	else {
		size_t n = (size_t)(slash - path);

		if (n >= sizeof dir)
			return -1;
		memcpy(dir, path, n);
		dir[n] = '\0';
		fd = open(dir, O_RDONLY | O_DIRECTORY | O_CLOEXEC);
	}
	if (fd < 0)
		return -1;
	if (fsync(fd) != 0) {
		close(fd);
		return -1;
	}
	close(fd);
	return 0;
}

static int write_store(const char *path, const unsigned char *bytes, size_t n)
{
	char tmp[PATH_MAX];
	int fd;
	int nn;

	if (path == NULL || path[0] == '\0' || bytes == NULL || n == 0)
		return -1;
	nn = snprintf(tmp, sizeof tmp, "%s.tmp", path);
	if (nn < 0 || (size_t)nn >= sizeof tmp)
		return -1;
	fd = open(tmp, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0644);
	if (fd < 0)
		return -1;
	if (write_full(fd, bytes, n) != 0 || fsync(fd) != 0) {
		close(fd);
		unlink(tmp);
		return -1;
	}
	if (close(fd) != 0) {
		unlink(tmp);
		return -1;
	}
	if (rename(tmp, path) != 0) {
		unlink(tmp);
		return -1;
	}
	return fsync_parent(path);
}

static void clear_memory(struct belief_map *map)
{
	uint32_t n = map->width * map->height;
	uint32_t i;

	memset(map->cells, 0, (size_t)n * sizeof *map->cells);
	for (i = 0; i < n; i++) {
		map->cells[i].x = (int32_t)(i % map->width);
		map->cells[i].y = (int32_t)(i / map->width);
	}
	memset(map->objects, 0, sizeof map->objects);
	memset(map->name_len, 0, sizeof map->name_len);
	memset(map->name, 0, sizeof map->name);
	map->object_count = 0;
	map->generation = 0;
	map->sim_tick = 0;
}

static size_t image_bytes(const struct belief_map *map)
{
	uint32_t i;
	size_t n;

	n = sizeof(struct proto_map6_chunk);
	n += (size_t)map->width * (size_t)map->height * sizeof(struct proto_map6_cell);
	n += (size_t)map->object_count * sizeof(struct proto_map_object);
	n += sizeof(struct proto_view_names);
	for (i = 0; i < map->object_count; i++) {
		uint16_t len = map->name_len[i];
		size_t pad;

		if (len == 0 || len > PROTO_VIEW_NAME_MAX)
			continue;
		pad = (4u - ((size_t)len % 4u)) % 4u;
		n += sizeof(struct proto_view_name) + (size_t)len + pad;
	}
	return n;
}

static int pack_image(const struct belief_map *map, unsigned char **out, size_t *out_n)
{
	size_t need = image_bytes(map);
	unsigned char *buf;
	struct proto_map6_chunk hdr;
	struct proto_view_names names;
	uint32_t named = 0;
	uint32_t i;
	size_t at = 0;

	buf = malloc(need);
	if (buf == NULL)
		return -1;
	memset(&hdr, 0, sizeof hdr);
	hdr.magic = PROTO_MAP6_MAGIC;
	hdr.version = (uint16_t)PROTO_MAP6_VERSION;
	hdr.generation = map->generation;
	hdr.world_gen = map->world_gen;
	hdr.cell_count = map->width * map->height;
	hdr.object_count = map->object_count;
	memcpy(buf + at, &hdr, sizeof hdr);
	at += sizeof hdr;
	memcpy(buf + at, map->cells,
	       (size_t)hdr.cell_count * sizeof(struct proto_map6_cell));
	at += (size_t)hdr.cell_count * sizeof(struct proto_map6_cell);
	if (map->object_count != 0) {
		memcpy(buf + at, map->objects,
		       (size_t)map->object_count * sizeof(struct proto_map_object));
		at += (size_t)map->object_count * sizeof(struct proto_map_object);
	}
	for (i = 0; i < map->object_count; i++) {
		if (map->name_len[i] > 0 && map->name_len[i] <= PROTO_VIEW_NAME_MAX)
			named++;
	}
	memset(&names, 0, sizeof names);
	names.count = named;
	memcpy(buf + at, &names, sizeof names);
	at += sizeof names;
	for (i = 0; i < map->object_count; i++) {
		struct proto_view_name one;
		unsigned char pad[4];
		uint16_t len = map->name_len[i];
		size_t pad_n;

		if (len == 0 || len > PROTO_VIEW_NAME_MAX)
			continue;
		memset(&one, 0, sizeof one);
		memset(pad, 0, sizeof pad);
		one.object_id = map->objects[i].object_id;
		one.len = len;
		pad_n = (4u - ((size_t)len % 4u)) % 4u;
		memcpy(buf + at, &one, sizeof one);
		at += sizeof one;
		memcpy(buf + at, map->name[i], len);
		at += len;
		if (pad_n != 0) {
			memcpy(buf + at, pad, pad_n);
			at += pad_n;
		}
	}
	if (at != need) {
		free(buf);
		return -1;
	}
	*out = buf;
	*out_n = need;
	return 0;
}

static int apply_name(struct belief_map *map, uint32_t index, uint64_t object_id,
		      uint16_t len, const uint8_t *text)
{
	if (index >= map->object_count || map->objects[index].object_id != object_id)
		return -1;
	if (len == 0 || len > PROTO_VIEW_NAME_MAX)
		return -1;
	map->name_len[index] = len;
	memset(map->name[index], 0, PROTO_VIEW_NAME_MAX);
	memcpy(map->name[index], text, len);
	return 0;
}

static int load_file(struct belief_map *map)
{
	struct proto_map6_chunk hdr;
	struct proto_view_names names;
	FILE *fp;
	uint32_t i;
	uint32_t expect;

	fp = fopen(map->path, "rb");
	if (fp == NULL)
		return -1;
	if (fread(&hdr, sizeof hdr, 1, fp) != 1) {
		fclose(fp);
		return -1;
	}
	expect = map->width * map->height;
	if (hdr.magic != PROTO_MAP6_MAGIC ||
	    hdr.version != (uint16_t)PROTO_MAP6_VERSION || hdr.reserved0 != 0 ||
	    hdr.reserved1 != 0 || hdr.cell_count != expect ||
	    hdr.object_count > PROTO_MAP6_OBJECT_CAP || hdr.world_gen != map->world_gen) {
		fclose(fp);
		return -1;
	}
	if (fread(map->cells, sizeof *map->cells, expect, fp) != expect) {
		fclose(fp);
		return -1;
	}
	for (i = 0; i < expect; i++) {
		if (map->cells[i].x != (int32_t)(i % map->width) ||
		    map->cells[i].y != (int32_t)(i / map->width)) {
			fclose(fp);
			return -1;
		}
	}
	memset(map->objects, 0, sizeof map->objects);
	memset(map->name_len, 0, sizeof map->name_len);
	memset(map->name, 0, sizeof map->name);
	if (hdr.object_count != 0 &&
	    fread(map->objects, sizeof map->objects[0], hdr.object_count, fp) !=
		    hdr.object_count) {
		fclose(fp);
		return -1;
	}
	if (fread(&names, sizeof names, 1, fp) != 1 || names.reserved != 0 ||
	    names.count > hdr.object_count) {
		fclose(fp);
		return -1;
	}
	map->object_count = hdr.object_count;
	map->generation = hdr.generation;
	for (i = 0; i < names.count; i++) {
		struct proto_view_name one;
		uint8_t text[PROTO_VIEW_NAME_MAX];
		unsigned char pad[4];
		size_t pad_n;
		uint32_t slot;
		int found = 0;

		if (fread(&one, sizeof one, 1, fp) != 1 || one.reserved != 0 ||
		    one.len == 0 || one.len > PROTO_VIEW_NAME_MAX) {
			fclose(fp);
			return -1;
		}
		if (fread(text, 1, one.len, fp) != one.len) {
			fclose(fp);
			return -1;
		}
		pad_n = (4u - ((size_t)one.len % 4u)) % 4u;
		if (pad_n != 0 && fread(pad, 1, pad_n, fp) != pad_n) {
			fclose(fp);
			return -1;
		}
		for (slot = 0; slot < map->object_count; slot++) {
			if (map->objects[slot].object_id != one.object_id)
				continue;
			if (apply_name(map, slot, one.object_id, one.len, text) != 0) {
				fclose(fp);
				return -1;
			}
			found = 1;
			break;
		}
		if (!found) {
			fclose(fp);
			return -1;
		}
	}
	if (fgetc(fp) != EOF) {
		fclose(fp);
		return -1;
	}
	fclose(fp);
	return 0;
}

static int in_window(int32_t x, int32_t y, const struct proto_view6_window *win);

struct grow {
	uint8_t *p;
	size_t n;
	size_t cap;
};

static int grow_add(struct grow *g, const void *src, size_t n);
static int push_frame(struct belief_frame **frames, uint32_t *count, uint32_t *cap, uint16_t type,
		      uint8_t *bytes, uint32_t nbytes);
static int append_cell_op(uint8_t *ops, uint32_t *at, uint32_t *op_count,
			  const struct proto_map6_cell *cell);
static int pack_delta(const struct belief_map *map, const struct proto_view6_window *win,
		      uint64_t generation, uint64_t sim_tick, const uint8_t *ops, uint32_t at,
		      uint32_t op_count, struct belief_frame **frames, uint32_t *count,
		      uint32_t *cap);

static int strip_store_name(const char *in, char *out, size_t cap)
{
	size_t n;

	if (!component_ok(in, 200))
		return -1;
	n = strlen(in);
	if (n >= 4 && memcmp(in + n - 4, ".str", 4) == 0)
		n -= 4;
	if (n == 0 || n >= cap)
		return -1;
	memcpy(out, in, n);
	out[n] = '\0';
	if (!component_ok(out, 200))
		return -1;
	return 0;
}

struct belief_map *belief_leaves_new(uint16_t side, uint16_t leaves_wide, uint64_t world_gen)
{
	struct belief_map *map;
	uint32_t count;

	if (side == 0 || side > PROTO_MAP6_SIDE_MAX || leaves_wide == 0)
		return NULL;
	count = (uint32_t)leaves_wide * (uint32_t)leaves_wide;
	if (count == 0 || count > PROTO_SCAFFOLD_LEAVES)
		return NULL;
	map = calloc(1, sizeof *map);
	if (map == NULL)
		return NULL;
	map->leaves = calloc(count, sizeof *map->leaves);
	if (map->leaves == NULL) {
		free(map);
		return NULL;
	}
	map->leaf_mode = 1;
	map->side = side;
	map->leaves_wide = leaves_wide;
	map->leaf_count = count;
	map->world_gen = world_gen;
	map->width = side;
	map->height = side;
	return map;
}

int belief_set_leaves(struct belief_map *map, int agent, const char *name,
		      const char *caste, const char *store_name, int flush)
{
	char store[200];
	char cwd[PATH_MAX];
	char dir[PATH_MAX];
	int n;

	if (map == NULL || !map->leaf_mode || !name_ok(name))
		return -1;
	if (agent && !caste_ok(caste))
		return -1;
	if (strip_store_name(store_name, store, sizeof store) != 0)
		return -1;
	if (getcwd(cwd, sizeof cwd) == NULL)
		return -1;
	if (agent)
		n = snprintf(map->path, sizeof map->path, "%s/agents/%s/%s/%s", cwd, name, caste,
			     store);
	else
		n = snprintf(map->path, sizeof map->path, "%s/players/%s/%s", cwd, name, store);
	if (n < 0 || (size_t)n >= sizeof map->path) {
		map->path[0] = '\0';
		return -1;
	}
	map->flush = 0;
	if (!flush)
		return 0;
	if (mkdir(cwd, 0755) != 0 && errno != EEXIST)
		goto fail;
	n = snprintf(dir, sizeof dir, "%s/%s", cwd, agent ? "agents" : "players");
	if (n < 0 || (size_t)n >= sizeof dir)
		goto fail;
	if (mkdir(dir, 0755) != 0 && errno != EEXIST)
		goto fail;
	n = snprintf(dir, sizeof dir, "%s/%s/%s", cwd, agent ? "agents" : "players", name);
	if (n < 0 || (size_t)n >= sizeof dir)
		goto fail;
	if (mkdir(dir, 0755) != 0 && errno != EEXIST)
		goto fail;
	if (agent) {
		n = snprintf(dir, sizeof dir, "%s/agents/%s/%s", cwd, name, caste);
		if (n < 0 || (size_t)n >= sizeof dir)
			goto fail;
		if (mkdir(dir, 0755) != 0 && errno != EEXIST)
			goto fail;
	}
	if (mkdir(map->path, 0755) != 0 && errno != EEXIST)
		goto fail;
	n = snprintf(dir, sizeof dir, "%s/leaf", map->path);
	if (n < 0 || (size_t)n >= sizeof dir)
		goto fail;
	if (mkdir(dir, 0755) != 0 && errno != EEXIST)
		goto fail;
	map->flush = 1;
	return 0;
fail:
	map->path[0] = '\0';
	return -1;
}

static int leaf_file(const struct belief_map *map, uint32_t index, char *out, size_t cap)
{
	int n;

	if (map->path[0] == '\0')
		return -1;
	n = snprintf(out, cap, "%s/leaf/%u.str", map->path, index);
	if (n < 0 || (size_t)n >= cap)
		return -1;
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

static int on_scaffold(const struct belief_map *map, int32_t x, int32_t y)
{
	int32_t world = (int32_t)map->side * (int32_t)map->leaves_wide;

	return x >= 0 && y >= 0 && x < world && y < world;
}

/* 1 when some alias of v sits in [origin, origin+9). *slot is that alias. */
static int axis_in_window(int32_t v, int32_t origin, int32_t world, int32_t *slot)
{
	int32_t cand[3];
	int i;

	cand[0] = v;
	cand[1] = v - world;
	cand[2] = v + world;
	for (i = 0; i < 3; i++) {
		if (cand[i] < origin || cand[i] >= origin + (int32_t)PROTO_VIEW6_SIDE)
			continue;
		if (slot != NULL)
			*slot = cand[i];
		return 1;
	}
	return 0;
}

/* A wrapped window still owns the cells whose unwrapped slot is inside it. */
static int in_window_torus(const struct belief_map *map, int32_t x, int32_t y,
			   const struct proto_view6_window *win)
{
	int32_t world = (int32_t)map->side * (int32_t)map->leaves_wide;

	return axis_in_window(x, win->origin_x, world, NULL) &&
	       axis_in_window(y, win->origin_y, world, NULL);
}

static int leaf_of_world(const struct belief_map *map, int32_t x, int32_t y, int32_t *local_x,
			 int32_t *local_y)
{
	int32_t gx;
	int32_t gy;

	if (!on_scaffold(map, x, y))
		return -1;
	gx = x / (int32_t)map->side;
	gy = y / (int32_t)map->side;
	if (local_x != NULL)
		*local_x = x - gx * (int32_t)map->side;
	if (local_y != NULL)
		*local_y = y - gy * (int32_t)map->side;
	return (int)(gy * (int32_t)map->leaves_wide + gx);
}

static void leaf_origin(const struct belief_map *map, uint32_t index, int32_t *ox, int32_t *oy)
{
	uint32_t gx = index % map->leaves_wide;
	uint32_t gy = index / map->leaves_wide;

	*ox = (int32_t)gx * (int32_t)map->side;
	*oy = (int32_t)gy * (int32_t)map->side;
}

/* 1 when the leaf image was created, 0 when it already existed. */
static int ensure_leaf(struct belief_map *map, uint32_t index)
{
	struct belief_leaf *leaf;
	uint32_t n;
	uint32_t i;

	if (index >= map->leaf_count)
		return -1;
	leaf = &map->leaves[index];
	if (leaf->live && leaf->cells != NULL)
		return 0;
	n = (uint32_t)map->side * (uint32_t)map->side;
	leaf->cells = calloc(n, sizeof *leaf->cells);
	if (leaf->cells == NULL)
		return -1;
	for (i = 0; i < n; i++) {
		leaf->cells[i].x = (int32_t)(i % map->side);
		leaf->cells[i].y = (int32_t)(i / map->side);
	}
	leaf->live = 1;
	leaf->dirty = 1;
	leaf->object_count = 0;
	return 1;
}

static void drop_leaf_object(struct belief_leaf *leaf, uint32_t index)
{
	uint32_t last;

	if (index >= leaf->object_count)
		return;
	last = leaf->object_count - 1u;
	leaf->objects[index] = leaf->objects[last];
	leaf->name_len[index] = leaf->name_len[last];
	memcpy(leaf->name[index], leaf->name[last], PROTO_VIEW_NAME_MAX);
	memset(&leaf->objects[last], 0, sizeof leaf->objects[last]);
	leaf->name_len[last] = 0;
	memset(leaf->name[last], 0, PROTO_VIEW_NAME_MAX);
	leaf->object_count = last;
}

static int find_in_leaf(const struct belief_leaf *leaf, uint64_t object_id)
{
	uint32_t i;

	for (i = 0; i < leaf->object_count; i++) {
		if (leaf->objects[i].object_id == object_id)
			return (int)i;
	}
	return -1;
}

static int find_across(const struct belief_map *map, uint64_t object_id, uint32_t *leaf_i,
		       uint32_t *slot)
{
	uint32_t i;

	for (i = 0; i < map->leaf_count; i++) {
		int found;

		if (!map->leaves[i].live)
			continue;
		found = find_in_leaf(&map->leaves[i], object_id);
		if (found < 0)
			continue;
		*leaf_i = i;
		*slot = (uint32_t)found;
		return 0;
	}
	return -1;
}

static int id_in_list(const struct proto_map_object *objs, uint32_t nobjs, uint64_t object_id)
{
	uint32_t i;

	for (i = 0; i < nobjs; i++) {
		if (objs[i].object_id == object_id)
			return 1;
	}
	return 0;
}

static int copy_leaf_name(struct belief_leaf *leaf, uint32_t index,
			  const struct proto_map6_pub *pubs, uint32_t npubs)
{
	uint32_t i;
	uint16_t len = 0;
	const char *text = NULL;

	if (pubs != NULL) {
		for (i = 0; i < npubs; i++) {
			if (pubs[i].object_id != leaf->objects[index].object_id)
				continue;
			if (pubs[i].name_len == 0 || pubs[i].name_len > PROTO_VIEW_NAME_MAX)
				break;
			len = pubs[i].name_len;
			text = pubs[i].name;
			break;
		}
	}
	if (leaf->name_len[index] == len &&
	    (len == 0 || memcmp(leaf->name[index], text, len) == 0))
		return 0;
	memset(leaf->name[index], 0, PROTO_VIEW_NAME_MAX);
	leaf->name_len[index] = len;
	if (len != 0)
		memcpy(leaf->name[index], text, len);
	return 1;
}

static int merge_leaves(struct belief_map *map, const struct proto_view6_window *win,
			const struct proto_map6_cell *cells, uint32_t ncells,
			const struct proto_map_object *objs, uint32_t nobjs,
			const struct proto_map6_pub *pubs, uint32_t npubs, uint64_t generation,
			uint64_t sim_tick)
{
	uint32_t i;
	int changed = 0;

	if (map == NULL || !map->leaf_mode || win == NULL || cells == NULL ||
	    ncells != PROTO_VIEW6_CELLS)
		return -1;
	if (nobjs > 0 && objs == NULL)
		return -1;
	/* scaffold_world_gen returns 0 when no present leaf copied.
	 * That is not a new world.
	 */
	if (win->world_gen == 0 && map->world_gen != 0)
		return 0;
	if (win->world_gen != map->world_gen) {
		leaves_reset(map);
		map->world_gen = win->world_gen;
		map->generation = 0;
		map->sim_tick = 0;
		changed = 1;
	}
	for (i = 0; i < ncells; i++) {
		struct belief_leaf *leaf;
		struct proto_map6_cell *dst;
		int32_t lx = 0;
		int32_t ly = 0;
		int idx = -1;
		int created;

		{
			int32_t world = (int32_t)map->side * (int32_t)map->leaves_wide;
			int32_t wx = wrap_axis(cells[i].x, world);
			int32_t wy = wrap_axis(cells[i].y, world);

			if (!on_scaffold(map, wx, wy))
				continue;
			idx = leaf_of_world(map, wx, wy, &lx, &ly);
		}
		if (idx < 0)
			continue;
		created = ensure_leaf(map, (uint32_t)idx);
		if (created < 0)
			return -1;
		if (created > 0)
			changed = 1;
		leaf = &map->leaves[idx];
		dst = &leaf->cells[(uint32_t)ly * map->side + (uint32_t)lx];
		if (cells[i].terrain_id == 0 && dst->terrain_id != 0)
			continue;
		if (dst->terrain_id != cells[i].terrain_id || dst->flags != cells[i].flags ||
		    dst->watermark != cells[i].watermark) {
			dst->terrain_id = cells[i].terrain_id;
			dst->flags = cells[i].flags;
			dst->watermark = cells[i].watermark;
			leaf->dirty = 1;
			changed = 1;
		}
		leaf->generation = generation;
		leaf->sim_tick = sim_tick;
	}
	for (i = 0; i < map->leaf_count; i++) {
		struct belief_leaf *leaf = &map->leaves[i];
		int32_t ox = 0;
		int32_t oy = 0;
		uint32_t o;

		if (!leaf->live)
			continue;
		leaf_origin(map, i, &ox, &oy);
		for (o = 0; o < leaf->object_count;) {
			int32_t wx = leaf->objects[o].x + ox;
			int32_t wy = leaf->objects[o].y + oy;

			if (!in_window_torus(map, wx, wy, win) ||
			    id_in_list(objs, nobjs, leaf->objects[o].object_id)) {
				o++;
				continue;
			}
			drop_leaf_object(leaf, o);
			leaf->dirty = 1;
			changed = 1;
		}
	}
	for (i = 0; i < nobjs; i++) {
		struct proto_map_object local;
		struct belief_leaf *leaf;
		int32_t lx = 0;
		int32_t ly = 0;
		int idx = -1;
		int slot;
		uint32_t old_leaf = 0;
		uint32_t old_slot = 0;
		int created;

		{
			int32_t world = (int32_t)map->side * (int32_t)map->leaves_wide;
			int32_t wx = wrap_axis(objs[i].x, world);
			int32_t wy = wrap_axis(objs[i].y, world);

			if (!in_window_torus(map, objs[i].x, objs[i].y, win) ||
			    !on_scaffold(map, wx, wy))
				continue;
			idx = leaf_of_world(map, wx, wy, &lx, &ly);
		}
		if (idx < 0)
			continue;
		created = ensure_leaf(map, (uint32_t)idx);
		if (created < 0)
			return -1;
		if (created > 0)
			changed = 1;
		leaf = &map->leaves[idx];
		local = objs[i];
		local.x = lx;
		local.y = ly;
		if (find_across(map, objs[i].object_id, &old_leaf, &old_slot) == 0 &&
		    old_leaf != (uint32_t)idx) {
			drop_leaf_object(&map->leaves[old_leaf], old_slot);
			map->leaves[old_leaf].dirty = 1;
			changed = 1;
		}
		slot = find_in_leaf(leaf, objs[i].object_id);
		if (slot < 0) {
			if (leaf->object_count >= PROTO_MAP6_OBJECT_CAP)
				continue;
			slot = (int)leaf->object_count;
			leaf->object_count++;
			changed = 1;
		} else if (memcmp(&leaf->objects[slot], &local, sizeof local) != 0) {
			changed = 1;
		}
		leaf->objects[slot] = local;
		if (copy_leaf_name(leaf, (uint32_t)slot, pubs, npubs) != 0)
			changed = 1;
		leaf->dirty = changed ? 1 : leaf->dirty;
		leaf->generation = generation;
		leaf->sim_tick = sim_tick;
	}
	map->generation = generation;
	map->sim_tick = sim_tick;
	return changed;
}

static size_t leaf_image_bytes(const struct belief_leaf *leaf, uint32_t cells_n)
{
	uint32_t i;
	size_t n;

	n = sizeof(struct proto_map6_chunk);
	n += (size_t)cells_n * sizeof(struct proto_map6_cell);
	n += (size_t)leaf->object_count * sizeof(struct proto_map_object);
	n += sizeof(struct proto_view_names);
	for (i = 0; i < leaf->object_count; i++) {
		uint16_t len = leaf->name_len[i];
		size_t pad;

		if (len == 0 || len > PROTO_VIEW_NAME_MAX)
			continue;
		pad = (4u - ((size_t)len % 4u)) % 4u;
		n += sizeof(struct proto_view_name) + (size_t)len + pad;
	}
	return n;
}

static int pack_leaf(const struct belief_map *map, const struct belief_leaf *leaf,
		     unsigned char **out, size_t *out_n)
{
	uint32_t cells_n = (uint32_t)map->side * (uint32_t)map->side;
	size_t need = leaf_image_bytes(leaf, cells_n);
	unsigned char *buf;
	struct proto_map6_chunk hdr;
	struct proto_view_names names;
	uint32_t named = 0;
	uint32_t i;
	size_t at = 0;

	buf = malloc(need);
	if (buf == NULL)
		return -1;
	memset(&hdr, 0, sizeof hdr);
	hdr.magic = PROTO_MAP6_MAGIC;
	hdr.version = (uint16_t)PROTO_MAP6_VERSION;
	hdr.generation = leaf->generation;
	hdr.world_gen = map->world_gen;
	hdr.cell_count = cells_n;
	hdr.object_count = leaf->object_count;
	memcpy(buf + at, &hdr, sizeof hdr);
	at += sizeof hdr;
	memcpy(buf + at, leaf->cells, (size_t)cells_n * sizeof(struct proto_map6_cell));
	at += (size_t)cells_n * sizeof(struct proto_map6_cell);
	if (leaf->object_count != 0) {
		memcpy(buf + at, leaf->objects,
		       (size_t)leaf->object_count * sizeof(struct proto_map_object));
		at += (size_t)leaf->object_count * sizeof(struct proto_map_object);
	}
	for (i = 0; i < leaf->object_count; i++) {
		if (leaf->name_len[i] > 0 && leaf->name_len[i] <= PROTO_VIEW_NAME_MAX)
			named++;
	}
	memset(&names, 0, sizeof names);
	names.count = named;
	memcpy(buf + at, &names, sizeof names);
	at += sizeof names;
	for (i = 0; i < leaf->object_count; i++) {
		struct proto_view_name one;
		unsigned char pad[4];
		uint16_t len = leaf->name_len[i];
		size_t pad_n;

		if (len == 0 || len > PROTO_VIEW_NAME_MAX)
			continue;
		memset(&one, 0, sizeof one);
		memset(pad, 0, sizeof pad);
		one.object_id = leaf->objects[i].object_id;
		one.len = len;
		pad_n = (4u - ((size_t)len % 4u)) % 4u;
		memcpy(buf + at, &one, sizeof one);
		at += sizeof one;
		memcpy(buf + at, leaf->name[i], len);
		at += len;
		if (pad_n != 0) {
			memcpy(buf + at, pad, pad_n);
			at += pad_n;
		}
	}
	if (at != need) {
		free(buf);
		return -1;
	}
	*out = buf;
	*out_n = need;
	return 0;
}

static int apply_leaf_name(struct belief_leaf *leaf, uint32_t index, uint64_t object_id,
			   uint16_t len, const uint8_t *text)
{
	if (index >= leaf->object_count || leaf->objects[index].object_id != object_id)
		return -1;
	if (len == 0 || len > PROTO_VIEW_NAME_MAX)
		return -1;
	leaf->name_len[index] = len;
	memset(leaf->name[index], 0, PROTO_VIEW_NAME_MAX);
	memcpy(leaf->name[index], text, len);
	return 0;
}

static int load_leaf(struct belief_map *map, uint32_t index, const char *path)
{
	struct belief_leaf *leaf = &map->leaves[index];
	struct proto_map6_chunk hdr;
	struct proto_view_names names;
	FILE *fp;
	uint32_t expect;
	uint32_t i;

	fp = fopen(path, "rb");
	if (fp == NULL)
		return -1;
	if (ensure_leaf(map, index) < 0) {
		fclose(fp);
		return -1;
	}
	expect = (uint32_t)map->side * (uint32_t)map->side;
	if (fread(&hdr, sizeof hdr, 1, fp) != 1) {
		fclose(fp);
		return -1;
	}
	if (hdr.magic != PROTO_MAP6_MAGIC || hdr.version != (uint16_t)PROTO_MAP6_VERSION ||
	    hdr.reserved0 != 0 || hdr.reserved1 != 0 || hdr.cell_count != expect ||
	    hdr.object_count > PROTO_MAP6_OBJECT_CAP || hdr.world_gen != map->world_gen) {
		fclose(fp);
		return -1;
	}
	if (fread(leaf->cells, sizeof *leaf->cells, expect, fp) != expect) {
		fclose(fp);
		return -1;
	}
	for (i = 0; i < expect; i++) {
		if (leaf->cells[i].x != (int32_t)(i % map->side) ||
		    leaf->cells[i].y != (int32_t)(i / map->side)) {
			fclose(fp);
			return -1;
		}
	}
	memset(leaf->objects, 0, sizeof leaf->objects);
	memset(leaf->name_len, 0, sizeof leaf->name_len);
	memset(leaf->name, 0, sizeof leaf->name);
	if (hdr.object_count != 0 &&
	    fread(leaf->objects, sizeof leaf->objects[0], hdr.object_count, fp) !=
		    hdr.object_count) {
		fclose(fp);
		return -1;
	}
	if (fread(&names, sizeof names, 1, fp) != 1 || names.reserved != 0 ||
	    names.count > hdr.object_count) {
		fclose(fp);
		return -1;
	}
	leaf->object_count = hdr.object_count;
	leaf->generation = hdr.generation;
	for (i = 0; i < names.count; i++) {
		struct proto_view_name one;
		uint8_t text[PROTO_VIEW_NAME_MAX];
		unsigned char pad[4];
		size_t pad_n;
		uint32_t slot;
		int found = 0;

		if (fread(&one, sizeof one, 1, fp) != 1 || one.reserved != 0 || one.len == 0 ||
		    one.len > PROTO_VIEW_NAME_MAX) {
			fclose(fp);
			return -1;
		}
		if (fread(text, 1, one.len, fp) != one.len) {
			fclose(fp);
			return -1;
		}
		pad_n = (4u - ((size_t)one.len % 4u)) % 4u;
		if (pad_n != 0 && fread(pad, 1, pad_n, fp) != pad_n) {
			fclose(fp);
			return -1;
		}
		for (slot = 0; slot < leaf->object_count; slot++) {
			if (leaf->objects[slot].object_id != one.object_id)
				continue;
			if (apply_leaf_name(leaf, slot, one.object_id, one.len, text) != 0) {
				fclose(fp);
				return -1;
			}
			found = 1;
			break;
		}
		if (!found) {
			fclose(fp);
			return -1;
		}
	}
	if (fgetc(fp) != EOF) {
		fclose(fp);
		return -1;
	}
	fclose(fp);
	leaf->dirty = 0;
	leaf->live = 1;
	return 0;
}

static int flush_one_leaf(struct belief_map *map, uint32_t index)
{
	struct belief_leaf *leaf = &map->leaves[index];
	char path[PATH_MAX];
	unsigned char *buf = NULL;
	size_t n = 0;
	int rc;

	if (!leaf->live || !leaf->dirty)
		return 0;
	if (leaf_file(map, index, path, sizeof path) != 0)
		return -1;
	if (pack_leaf(map, leaf, &buf, &n) != 0)
		return -1;
	rc = write_store(path, buf, n);
	free(buf);
	if (rc != 0) {
		blog("belief map write failed");
		return -1;
	}
	leaf->dirty = 0;
	return 0;
}

static int flush_leaves(struct belief_map *map)
{
	uint32_t i;

	if (!map->flush || map->path[0] == '\0')
		return 0;
	for (i = 0; i < map->leaf_count; i++) {
		if (flush_one_leaf(map, i) != 0)
			return -1;
	}
	return 0;
}

static int open_leaves(struct belief_map *map)
{
	uint32_t i;

	if (!map->flush || map->path[0] == '\0')
		return 0;
	for (i = 0; i < map->leaf_count; i++) {
		char path[PATH_MAX];

		if (leaf_file(map, i, path, sizeof path) != 0)
			return -1;
		if (access(path, F_OK) != 0) {
			if (errno != ENOENT) {
				blog("belief map open failed");
				return -1;
			}
			continue;
		}
		if (load_leaf(map, i, path) == 0)
			continue;
		blog("belief map file replaced");
		free(map->leaves[i].cells);
		memset(&map->leaves[i], 0, sizeof map->leaves[i]);
		if (ensure_leaf(map, i) < 0)
			return -1;
		if (flush_one_leaf(map, i) != 0)
			return -1;
	}
	return 0;
}

static int append_leaf_names(struct grow *g, const struct belief_leaf *leaf, int32_t x0,
			     int32_t y, int32_t n)
{
	struct proto_view_names hdr;
	uint32_t i;
	uint32_t count = 0;

	for (i = 0; i < leaf->object_count; i++) {
		const struct proto_map_object *obj = &leaf->objects[i];

		if (obj->y != y || obj->x < x0 || obj->x >= x0 + n)
			continue;
		if (leaf->name_len[i] == 0 || leaf->name_len[i] > PROTO_VIEW_NAME_MAX)
			continue;
		count++;
	}
	memset(&hdr, 0, sizeof hdr);
	hdr.count = count;
	if (grow_add(g, &hdr, sizeof hdr) != 0)
		return -1;
	for (i = 0; i < leaf->object_count; i++) {
		struct proto_view_name one;
		unsigned char pad[4];
		const struct proto_map_object *obj = &leaf->objects[i];
		uint16_t len;
		size_t pad_n;

		if (obj->y != y || obj->x < x0 || obj->x >= x0 + n)
			continue;
		len = leaf->name_len[i];
		if (len == 0 || len > PROTO_VIEW_NAME_MAX)
			continue;
		memset(&one, 0, sizeof one);
		memset(pad, 0, sizeof pad);
		one.object_id = obj->object_id;
		one.len = len;
		pad_n = (4u - ((size_t)len % 4u)) % 4u;
		if (grow_add(g, &one, sizeof one) != 0 || grow_add(g, leaf->name[i], len) != 0)
			return -1;
		if (pad_n != 0 && grow_add(g, pad, pad_n) != 0)
			return -1;
	}
	return 0;
}

static int encode_leaf_row(const struct belief_map *map, uint32_t index, uint32_t y, uint32_t x0,
			   uint32_t n, int more, struct belief_frame **frames, uint32_t *count,
			   uint32_t *cap)
{
	const struct belief_leaf *leaf = &map->leaves[index];
	struct proto_view_snapshot snap;
	struct proto_view6_window win;
	struct proto_map6_cell shown_cells[PROTO_VIEW_MAX_CELLS];
	struct proto_map_object shown[PROTO_MAP6_OBJECT_CAP];
	struct grow g;
	int32_t ox = 0;
	int32_t oy = 0;
	uint32_t i;
	uint32_t nshown = 0;
	uint8_t *bytes;

	leaf_origin(map, index, &ox, &oy);
	memset(&g, 0, sizeof g);
	memset(&snap, 0, sizeof snap);
	memset(&win, 0, sizeof win);
	if (n > PROTO_VIEW_MAX_CELLS)
		return -1;
	for (i = 0; i < n; i++) {
		shown_cells[i] = leaf->cells[(size_t)y * map->side + x0 + i];
		shown_cells[i].x += ox;
		shown_cells[i].y += oy;
	}
	for (i = 0; i < leaf->object_count && nshown < PROTO_MAP6_OBJECT_CAP; i++) {
		const struct proto_map_object *obj = &leaf->objects[i];

		if (obj->y != (int32_t)y || obj->x < (int32_t)x0 ||
		    obj->x >= (int32_t)x0 + (int32_t)n)
			continue;
		shown[nshown] = *obj;
		shown[nshown].x += ox;
		shown[nshown].y += oy;
		nshown++;
	}
	snap.generation = leaf->generation;
	snap.flags = more ? (uint32_t)PROTO_VIEW_MORE : 0u;
	snap.cell_count = n;
	snap.object_count = nshown;
	snap.ruleset_id = 6u;
	snap.sim_tick = leaf->sim_tick;
	win.origin_x = ox + (int32_t)x0;
	win.origin_y = oy + (int32_t)y;
	win.world_gen = map->world_gen;
	if (grow_add(&g, &snap, sizeof snap) != 0 || grow_add(&g, &win, sizeof win) != 0 ||
	    grow_add(&g, shown_cells, (size_t)n * sizeof shown_cells[0]) != 0 ||
	    (nshown != 0 && grow_add(&g, shown, (size_t)nshown * sizeof shown[0]) != 0) ||
	    append_leaf_names(&g, leaf, (int32_t)x0, (int32_t)y, (int32_t)n) != 0) {
		free(g.p);
		return -1;
	}
	if (g.n > UINT32_MAX) {
		free(g.p);
		return -1;
	}
	bytes = g.p;
	if (push_frame(frames, count, cap, (uint16_t)PROTO_VIEW_MAP_IMAGE, bytes,
		       (uint32_t)g.n) != 0) {
		free(bytes);
		return -1;
	}
	return 0;
}

static int leaf_wanted(int leaf_sel, uint32_t index)
{
	return leaf_sel < 0 || (uint32_t)leaf_sel == index;
}

static int encode_leaves_full(const struct belief_map *map, int leaf_sel,
			      struct belief_frame **frames, uint32_t *count)
{
	uint32_t cap = 0;
	uint32_t total = 0;
	uint32_t produced = 0;
	uint32_t index;
	uint32_t slices;

	slices = ((uint32_t)map->side + PROTO_VIEW_MAX_CELLS - 1u) / PROTO_VIEW_MAX_CELLS;
	for (index = 0; index < map->leaf_count; index++) {
		if (leaf_wanted(leaf_sel, index) && map->leaves[index].live)
			total += (uint32_t)map->side * slices;
	}
	*frames = NULL;
	*count = 0;
	for (index = 0; index < map->leaf_count; index++) {
		uint32_t y;

		if (!leaf_wanted(leaf_sel, index) || !map->leaves[index].live)
			continue;
		for (y = 0; y < map->side; y++) {
			uint32_t x0;

			for (x0 = 0; x0 < map->side;) {
				uint32_t n = (uint32_t)map->side - x0;
				int more;

				if (n > PROTO_VIEW_MAX_CELLS)
					n = PROTO_VIEW_MAX_CELLS;
				produced++;
				more = produced < total;
				if (encode_leaf_row(map, index, y, x0, n, more, frames, count,
						    &cap) != 0) {
					belief_frames_free(*frames, *count);
					*frames = NULL;
					*count = 0;
					return -1;
				}
				x0 += n;
			}
		}
	}
	return 0;
}

static int append_leaf_object_op(uint8_t *ops, uint32_t *at, uint32_t *op_count,
				 const struct belief_leaf *leaf, uint32_t index, int32_t ox,
				 int32_t oy)
{
	struct proto_delta_op op;
	struct proto_map_object obj;
	uint16_t name_len = leaf->name_len[index];
	uint16_t name_reserved = 0;
	uint32_t pad_n;
	uint32_t body;

	if (name_len > PROTO_VIEW_NAME_MAX)
		name_len = 0;
	pad_n = (4u - (name_len % 4u)) % 4u;
	body = (uint32_t)sizeof obj + 4u + name_len + pad_n;
	if ((size_t)*at + sizeof op + body > PROTO_DELTA_MAX)
		return -1;
	obj = leaf->objects[index];
	obj.x += ox;
	obj.y += oy;
	memset(&op, 0, sizeof op);
	op.code = (uint16_t)PROTO_DELTA_OBJECT_REPLACE;
	op.nbytes = body;
	memcpy(ops + *at, &op, sizeof op);
	*at += (uint32_t)sizeof op;
	memcpy(ops + *at, &obj, sizeof obj);
	*at += (uint32_t)sizeof obj;
	memcpy(ops + *at, &name_len, sizeof name_len);
	*at += (uint32_t)sizeof name_len;
	memcpy(ops + *at, &name_reserved, sizeof name_reserved);
	*at += (uint32_t)sizeof name_reserved;
	if (name_len != 0) {
		memcpy(ops + *at, leaf->name[index], name_len);
		*at += name_len;
	}
	if (pad_n != 0) {
		memset(ops + *at, 0, pad_n);
		*at += pad_n;
	}
	(*op_count)++;
	return 0;
}

/* 1 when a leaf's ops do not fit and the caller should send slices. */
static int encode_leaves_delta(const struct belief_map *map, uint64_t base, int leaf_sel,
			       struct belief_frame **frames, uint32_t *count)
{
	uint32_t cap = 0;
	uint32_t index;
	uint32_t live = 0;
	uint32_t produced = 0;

	*frames = NULL;
	*count = 0;
	for (index = 0; index < map->leaf_count; index++) {
		const struct belief_leaf *leaf = &map->leaves[index];
		uint8_t ops[PROTO_DELTA_MAX];
		uint32_t at = 0;
		uint32_t op_count = 0;
		uint32_t i;
		uint32_t cells_n;
		int32_t ox = 0;
		int32_t oy = 0;
		struct proto_view6_window win;
		int newer = 0;

		if (!leaf_wanted(leaf_sel, index) || !leaf->live || leaf->cells == NULL)
			continue;
		cells_n = (uint32_t)map->side * (uint32_t)map->side;
		leaf_origin(map, index, &ox, &oy);
		for (i = 0; i < cells_n; i++) {
			struct proto_map6_cell cell;

			if (leaf->cells[i].watermark <= base)
				continue;
			cell = leaf->cells[i];
			cell.x += ox;
			cell.y += oy;
			if (append_cell_op(ops, &at, &op_count, &cell) != 0)
				return 1;
			newer = 1;
		}
		for (i = 0; i < leaf->object_count; i++) {
			uint64_t mark = 0;
			int32_t lx = leaf->objects[i].x;
			int32_t ly = leaf->objects[i].y;

			if (lx < 0 || ly < 0 || (uint32_t)lx >= map->side ||
			    (uint32_t)ly >= map->side)
				continue;
			mark = leaf->cells[(uint32_t)ly * map->side + (uint32_t)lx].watermark;
			if (mark <= base)
				continue;
			if (append_leaf_object_op(ops, &at, &op_count, leaf, i, ox, oy) != 0)
				return 1;
			newer = 1;
		}
		if (!newer)
			continue;
		live++;
		(void)live;
		(void)ops;
		(void)at;
		(void)op_count;
		(void)ox;
		(void)oy;
		(void)win;
	}
	/* Second pass writes the frames. A leaf that does not fit
	 * already returned. Count the newer leaves, then emit.
	 */
	for (index = 0; index < map->leaf_count; index++) {
		const struct belief_leaf *leaf = &map->leaves[index];
		uint8_t ops[PROTO_DELTA_MAX];
		uint32_t at = 0;
		uint32_t op_count = 0;
		uint32_t i;
		uint32_t cells_n;
		int32_t ox = 0;
		int32_t oy = 0;
		struct proto_view6_window win;
		int newer = 0;
		uint32_t newer_leaves = 0;
		uint32_t seen = 0;

		if (!leaf_wanted(leaf_sel, index) || !leaf->live || leaf->cells == NULL)
			continue;
		cells_n = (uint32_t)map->side * (uint32_t)map->side;
		leaf_origin(map, index, &ox, &oy);
		for (i = 0; i < cells_n; i++) {
			if (leaf->cells[i].watermark > base)
				newer = 1;
		}
		for (i = 0; !newer && i < leaf->object_count; i++) {
			int32_t lx = leaf->objects[i].x;
			int32_t ly = leaf->objects[i].y;
			uint64_t mark;

			if (lx < 0 || ly < 0 || (uint32_t)lx >= map->side ||
			    (uint32_t)ly >= map->side)
				continue;
			mark = leaf->cells[(uint32_t)ly * map->side + (uint32_t)lx].watermark;
			if (mark > base)
				newer = 1;
		}
		if (newer)
			newer_leaves++;
		(void)seen;
		(void)newer_leaves;
		(void)ops;
		(void)at;
		(void)op_count;
		(void)ox;
		(void)oy;
		(void)win;
	}
	{
		uint32_t newer_n = 0;

		for (index = 0; index < map->leaf_count; index++) {
			const struct belief_leaf *leaf = &map->leaves[index];
			uint32_t i;
			uint32_t cells_n;
			int newer = 0;

			if (!leaf_wanted(leaf_sel, index) || !leaf->live || leaf->cells == NULL)
				continue;
			cells_n = (uint32_t)map->side * (uint32_t)map->side;
			for (i = 0; i < cells_n; i++) {
				if (leaf->cells[i].watermark > base)
					newer = 1;
			}
			for (i = 0; !newer && i < leaf->object_count; i++) {
				int32_t lx = leaf->objects[i].x;
				int32_t ly = leaf->objects[i].y;

				if (lx < 0 || ly < 0 || (uint32_t)lx >= map->side ||
				    (uint32_t)ly >= map->side)
					continue;
				if (leaf->cells[(uint32_t)ly * map->side + (uint32_t)lx].watermark >
				    base)
					newer = 1;
			}
			if (newer)
				newer_n++;
		}
		if (newer_n == 0) {
			struct proto_view6_window win;

			memset(&win, 0, sizeof win);
			win.world_gen = map->world_gen;
			return pack_delta(map, &win, map->generation, map->sim_tick, NULL, 0, 0,
					  frames, count, &cap);
		}
		for (index = 0; index < map->leaf_count; index++) {
			const struct belief_leaf *leaf = &map->leaves[index];
			uint8_t ops[PROTO_DELTA_MAX];
			uint32_t at = 0;
			uint32_t op_count = 0;
			uint32_t i;
			uint32_t cells_n;
			int32_t ox = 0;
			int32_t oy = 0;
			struct proto_view6_window win;
			int newer = 0;

			if (!leaf_wanted(leaf_sel, index) || !leaf->live || leaf->cells == NULL)
				continue;
			cells_n = (uint32_t)map->side * (uint32_t)map->side;
			leaf_origin(map, index, &ox, &oy);
			for (i = 0; i < cells_n; i++) {
				struct proto_map6_cell cell;

				if (leaf->cells[i].watermark <= base)
					continue;
				cell = leaf->cells[i];
				cell.x += ox;
				cell.y += oy;
				if (append_cell_op(ops, &at, &op_count, &cell) != 0)
					return 1;
				newer = 1;
			}
			for (i = 0; i < leaf->object_count; i++) {
				int32_t lx = leaf->objects[i].x;
				int32_t ly = leaf->objects[i].y;
				uint64_t mark;

				if (lx < 0 || ly < 0 || (uint32_t)lx >= map->side ||
				    (uint32_t)ly >= map->side)
					continue;
				mark = leaf->cells[(uint32_t)ly * map->side + (uint32_t)lx]
					       .watermark;
				if (mark <= base)
					continue;
				if (append_leaf_object_op(ops, &at, &op_count, leaf, i, ox, oy) !=
				    0)
					return 1;
				newer = 1;
			}
			if (!newer)
				continue;
			produced++;
			memset(&win, 0, sizeof win);
			win.origin_x = ox;
			win.origin_y = oy;
			win.world_gen = map->world_gen;
			if (pack_delta(map, &win, leaf->generation, leaf->sim_tick, ops, at,
				       op_count, frames, count, &cap) != 0) {
				belief_frames_free(*frames, *count);
				*frames = NULL;
				*count = 0;
				return -1;
			}
			if (produced < newer_n && *count > 0) {
				struct proto_view_map_delta *hdr =
					(struct proto_view_map_delta *)(*frames)[*count - 1u].bytes;

				hdr->flags |= (uint32_t)PROTO_VIEW_MORE;
			}
		}
	}
	return 0;
}

static int encode_leaves(const struct belief_map *map, const struct proto_view_map_request *req,
			 int leaf_sel, struct belief_frame **out, uint32_t *count)
{
	int delta;

	*out = NULL;
	*count = 0;
	if (leaf_sel >= (int)map->leaf_count)
		return -1;
	if (req != NULL && req->have_base == 1u && req->world_gen == map->world_gen) {
		delta = encode_leaves_delta(map, req->watermark, leaf_sel, out, count);
		if (delta == 0)
			return 0;
		if (delta < 0)
			return -1;
		belief_frames_free(*out, *count);
		*out = NULL;
		*count = 0;
	}
	return encode_leaves_full(map, leaf_sel, out, count);
}

static const struct belief_pack *belief_pack_of(const struct belief_map *map, uint64_t id)
{
	uint32_t i;

	for (i = 0; i < map->pack_n; i++) {
		if (map->packs[i].object_id == id)
			return &map->packs[i];
	}
	return NULL;
}

static int pack_equal(const struct belief_pack *a, const struct proto_msg_pack *b)
{
	uint32_t n;
	uint32_t i;

	if (a->count != b->count || a->cap != b->cap)
		return 0;
	n = a->count;
	if (n > PROTO_MAP6_CARGO_CAP)
		return 0;
	for (i = 0; i < n; i++) {
		if (a->item_id[i] != b->item_id[i] || a->item_kind[i] != b->item_kind[i] ||
		    a->item_qty[i] != b->item_qty[i])
			return 0;
	}
	return 1;
}

static void pack_copy(struct belief_pack *a, const struct proto_msg_pack *b)
{
	uint32_t n = b->count;
	uint32_t i;

	if (n > PROTO_MAP6_CARGO_CAP)
		n = PROTO_MAP6_CARGO_CAP;
	memset(a, 0, sizeof *a);
	a->object_id = b->object_id;
	a->count = n;
	a->cap = b->cap == 0 ? (uint32_t)PROTO_MAP6_CARGO_CAP : b->cap;
	for (i = 0; i < n; i++) {
		a->item_id[i] = b->item_id[i];
		a->item_kind[i] = b->item_kind[i];
		a->item_qty[i] = b->item_qty[i];
	}
}

int belief_remember_packs(struct belief_map *map, const struct proto_msg_pack *packs, uint32_t n)
{
	uint32_t i;
	int changed = 0;

	if (map == NULL || (packs == NULL && n != 0))
		return -1;
	for (i = 0; i < n; i++) {
		struct belief_pack *slot = NULL;
		uint32_t k;

		if (packs[i].object_id == 0 || packs[i].count > PROTO_MAP6_CARGO_CAP)
			continue;
		for (k = 0; k < map->pack_n; k++) {
			if (map->packs[k].object_id == packs[i].object_id) {
				slot = &map->packs[k];
				break;
			}
		}
		if (slot != NULL) {
			if (pack_equal(slot, &packs[i]))
				continue;
			pack_copy(slot, &packs[i]);
			changed = 1;
			continue;
		}
		if (map->pack_n >= BELIEF_PACK_KEEP) {
			memmove(&map->packs[0], &map->packs[1],
				(BELIEF_PACK_KEEP - 1u) * sizeof map->packs[0]);
			map->pack_n = BELIEF_PACK_KEEP - 1u;
		}
		pack_copy(&map->packs[map->pack_n], &packs[i]);
		map->pack_n++;
		changed = 1;
	}
	return changed;
}

/* Wire body is 28 bytes: two ids, kind, quantity, name_len 0, reserved 0.
 * A struct of those fields is padded to 32, and the agent rejects any
 * other length when name_len is 0.
 */
static int append_cargo_op(uint8_t *ops, uint32_t *at, uint32_t *op_count, uint64_t account,
			   uint64_t object, uint32_t kind, int32_t qty)
{
	struct proto_delta_op op;
	unsigned char raw[28];

	if (*at > PROTO_DELTA_MAX - (uint32_t)sizeof op - 28u)
		return -1;
	memset(&op, 0, sizeof op);
	memset(raw, 0, sizeof raw);
	op.code = (uint16_t)PROTO_DELTA_CARGO_REPLACE;
	op.nbytes = 28u;
	memcpy(raw + 0, &account, sizeof account);
	memcpy(raw + 8, &object, sizeof object);
	memcpy(raw + 16, &kind, sizeof kind);
	memcpy(raw + 20, &qty, sizeof qty);
	memcpy(ops + *at, &op, sizeof op);
	*at += (uint32_t)sizeof op;
	memcpy(ops + *at, raw, sizeof raw);
	*at += 28u;
	(*op_count)++;
	return 0;
}

static int append_one_pack(uint8_t *ops, uint32_t *at, uint32_t *op_count,
			   const struct belief_pack *pack)
{
	uint32_t i;

	if (pack->count == 0)
		return append_cargo_op(ops, at, op_count, pack->object_id, 0, 0, 0);
	for (i = 0; i < pack->count && i < PROTO_MAP6_CARGO_CAP; i++) {
		if (append_cargo_op(ops, at, op_count, pack->object_id, pack->item_id[i],
				    pack->item_kind[i], pack->item_qty[i]) != 0)
			return -1;
	}
	return 0;
}

static void fill_cargo_ops(const struct belief_map *map, const uint64_t *ids, uint32_t n,
			   uint8_t *ops, uint32_t *at, uint32_t *op_count)
{
	uint32_t i;

	*at = 0;
	*op_count = 0;
	if (ids == NULL)
		return;
	for (i = 0; i < n; i++) {
		const struct belief_pack *pack = belief_pack_of(map, ids[i]);
		uint8_t one[512];
		uint32_t one_at = 0;
		uint32_t one_ops = 0;

		if (pack == NULL)
			continue;
		if (append_one_pack(one, &one_at, &one_ops, pack) != 0)
			continue;
		if (*at + one_at > PROTO_DELTA_MAX)
			break;
		memcpy(ops + *at, one, one_at);
		*at += one_at;
		*op_count += one_ops;
	}
}

static int emit_window_frames(const struct belief_map *map, const struct proto_view6_window *win,
			      uint64_t generation, uint64_t sim_tick, const uint8_t *cells,
			      uint32_t cell_at, uint32_t cell_ops, const uint8_t *objs,
			      uint32_t obj_at, uint32_t obj_ops, const uint64_t *boxes,
			      uint32_t nboxes, struct belief_frame **frames, uint32_t *count)
{
	uint8_t cargo[PROTO_DELTA_MAX];
	uint32_t cargo_at = 0;
	uint32_t cargo_ops = 0;
	uint32_t cap = 0;

	*frames = NULL;
	*count = 0;
	fill_cargo_ops(map, boxes, nboxes, cargo, &cargo_at, &cargo_ops);
	if (cell_ops == 0 && obj_ops == 0 && cargo_ops == 0)
		return 0;
	if (cell_ops > 0 && obj_ops > 0 &&
	    (size_t)cell_at + (size_t)obj_at + (size_t)cargo_at <= PROTO_DELTA_MAX) {
		uint8_t both[PROTO_DELTA_MAX];

		memcpy(both, cells, cell_at);
		memcpy(both + cell_at, objs, obj_at);
		if (cargo_at != 0)
			memcpy(both + cell_at + obj_at, cargo, cargo_at);
		if (pack_delta(map, win, generation, sim_tick, both,
			       cell_at + obj_at + cargo_at, cell_ops + obj_ops + cargo_ops, frames,
			       count, &cap) != 0)
			goto fail;
		return 0;
	}
	if (cell_ops > 0 && obj_ops > 0 && (size_t)cell_at + (size_t)obj_at <= PROTO_DELTA_MAX) {
		uint8_t both[PROTO_DELTA_MAX];

		memcpy(both, cells, cell_at);
		memcpy(both + cell_at, objs, obj_at);
		if (pack_delta(map, win, generation, sim_tick, both, cell_at + obj_at,
			       cell_ops + obj_ops, frames, count, &cap) != 0)
			goto fail;
		if (cargo_ops > 0 &&
		    pack_delta(map, win, generation, sim_tick, cargo, cargo_at, cargo_ops, frames,
			       count, &cap) != 0)
			goto fail;
		return 0;
	}
	if (cell_ops > 0 &&
	    pack_delta(map, win, generation, sim_tick, cells, cell_at, cell_ops, frames, count,
		       &cap) != 0)
		goto fail;
	if (obj_ops > 0 &&
	    pack_delta(map, win, generation, sim_tick, objs, obj_at, obj_ops, frames, count,
		       &cap) != 0)
		goto fail;
	if (cargo_ops > 0 &&
	    pack_delta(map, win, generation, sim_tick, cargo, cargo_at, cargo_ops, frames, count,
		       &cap) != 0)
		goto fail;
	return 0;
fail:
	belief_frames_free(*frames, *count);
	*frames = NULL;
	*count = 0;
	return -1;
}

static int encode_leaves_window(const struct belief_map *map, const struct proto_view6_window *win,
				uint64_t generation, uint64_t sim_tick,
				struct belief_frame **frames, uint32_t *count)
{
	uint8_t cells[PROTO_DELTA_MAX];
	uint8_t objs[PROTO_DELTA_MAX];
	uint64_t boxes[PROTO_VIEW_MAX_OBJECTS];
	uint32_t cell_at = 0;
	uint32_t cell_ops = 0;
	uint32_t obj_at = 0;
	uint32_t obj_ops = 0;
	uint32_t nboxes = 0;
	uint32_t i;
	int32_t y;
	int32_t x;

	*frames = NULL;
	*count = 0;
	for (y = win->origin_y; y < win->origin_y + (int32_t)PROTO_VIEW6_SIDE; y++) {
		for (x = win->origin_x; x < win->origin_x + (int32_t)PROTO_VIEW6_SIDE; x++) {
			int idx;
			int32_t lx = 0;
			int32_t ly = 0;
			int32_t world = (int32_t)map->side * (int32_t)map->leaves_wide;
			int32_t wx = wrap_axis(x, world);
			int32_t wy = wrap_axis(y, world);
			struct proto_map6_cell cell;
			const struct belief_leaf *leaf;

			idx = leaf_of_world(map, wx, wy, &lx, &ly);
			if (idx < 0 || !map->leaves[idx].live || map->leaves[idx].cells == NULL)
				continue;
			leaf = &map->leaves[idx];
			cell = leaf->cells[(uint32_t)ly * map->side + (uint32_t)lx];
			cell.x = x;
			cell.y = y;
			if (append_cell_op(cells, &cell_at, &cell_ops, &cell) != 0)
				return -1;
		}
	}
	for (i = 0; i < map->leaf_count; i++) {
		const struct belief_leaf *leaf = &map->leaves[i];
		int32_t ox = 0;
		int32_t oy = 0;
		uint32_t o;

		if (!leaf->live)
			continue;
		leaf_origin(map, i, &ox, &oy);
		for (o = 0; o < leaf->object_count; o++) {
			int32_t wx = leaf->objects[o].x + ox;
			int32_t wy = leaf->objects[o].y + oy;
			int32_t world = (int32_t)map->side * (int32_t)map->leaves_wide;
			int32_t sx = 0;
			int32_t sy = 0;
			int32_t emit_ox;
			int32_t emit_oy;

			if (!in_window_torus(map, wx, wy, win))
				continue;
			if (!axis_in_window(wx, win->origin_x, world, &sx) ||
			    !axis_in_window(wy, win->origin_y, world, &sy))
				continue;
			emit_ox = ox + (sx - wx);
			emit_oy = oy + (sy - wy);
			if (append_leaf_object_op(objs, &obj_at, &obj_ops, leaf, o, emit_ox,
						  emit_oy) != 0) {
				belief_frames_free(*frames, *count);
				*frames = NULL;
				*count = 0;
				return -1;
			}
			if (nboxes < PROTO_VIEW_MAX_OBJECTS &&
			    belief_pack_of(map, leaf->objects[o].object_id) != NULL)
				boxes[nboxes++] = leaf->objects[o].object_id;
		}
	}
	return emit_window_frames(map, win, generation, sim_tick, cells, cell_at, cell_ops, objs,
				  obj_at, obj_ops, boxes, nboxes, frames, count);
}

int belief_flush(struct belief_map *map)
{
	unsigned char *buf = NULL;
	size_t n = 0;
	int rc;

	if (map == NULL)
		return -1;
	if (map->leaf_mode)
		return flush_leaves(map);
	if (!map->flush || map->path[0] == '\0')
		return 0;
	if (pack_image(map, &buf, &n) != 0)
		return -1;
	rc = write_store(map->path, buf, n);
	free(buf);
	if (rc != 0) {
		blog("belief map write failed");
		return -1;
	}
	return 0;
}

int belief_open(struct belief_map *map)
{
	if (map == NULL)
		return -1;
	if (map->leaf_mode)
		return open_leaves(map);
	if (!map->flush || map->path[0] == '\0')
		return 0;
	if (access(map->path, F_OK) != 0) {
		if (errno != ENOENT) {
			blog("belief map open failed");
			return -1;
		}
		return belief_flush(map);
	}
	if (load_file(map) == 0)
		return 0;
	blog("belief map file replaced");
	clear_memory(map);
	return belief_flush(map);
}

static int in_window(int32_t x, int32_t y, const struct proto_view6_window *win)
{
	return x >= win->origin_x && y >= win->origin_y &&
	       x < win->origin_x + (int32_t)PROTO_VIEW6_SIDE &&
	       y < win->origin_y + (int32_t)PROTO_VIEW6_SIDE;
}

static int on_world(const struct belief_map *map, int32_t x, int32_t y)
{
	return x >= 0 && y >= 0 && (uint32_t)x < map->width && (uint32_t)y < map->height;
}

static int find_object(const struct belief_map *map, uint64_t object_id)
{
	uint32_t i;

	for (i = 0; i < map->object_count; i++) {
		if (map->objects[i].object_id == object_id)
			return (int)i;
	}
	return -1;
}

static void drop_object(struct belief_map *map, uint32_t index)
{
	uint32_t last;

	if (index >= map->object_count)
		return;
	last = map->object_count - 1u;
	map->objects[index] = map->objects[last];
	map->name_len[index] = map->name_len[last];
	memcpy(map->name[index], map->name[last], PROTO_VIEW_NAME_MAX);
	memset(&map->objects[last], 0, sizeof map->objects[last]);
	map->name_len[last] = 0;
	memset(map->name[last], 0, PROTO_VIEW_NAME_MAX);
	map->object_count = last;
}

/* 1 when the stored name differs. The same bytes are not a change.
 * A missing publication clears a name that was present.
 */
static int copy_pub_name(struct belief_map *map, uint32_t index,
			  const struct proto_map6_pub *pubs, uint32_t npubs)
{
	uint32_t i;
	uint16_t len = 0;
	const char *text = NULL;

	if (pubs != NULL) {
		for (i = 0; i < npubs; i++) {
			if (pubs[i].object_id != map->objects[index].object_id)
				continue;
			if (pubs[i].name_len == 0 || pubs[i].name_len > PROTO_VIEW_NAME_MAX)
				break;
			len = pubs[i].name_len;
			text = pubs[i].name;
			break;
		}
	}
	if (map->name_len[index] == len &&
	    (len == 0 || memcmp(map->name[index], text, len) == 0))
		return 0;
	memset(map->name[index], 0, PROTO_VIEW_NAME_MAX);
	map->name_len[index] = len;
	if (len != 0)
		memcpy(map->name[index], text, len);
	return 1;
}

static const struct proto_map6_cell *known_terrain(const struct belief_map *map, int32_t x,
						    int32_t y)
{
	if (map->leaf_mode) {
		int32_t world = (int32_t)map->side * (int32_t)map->leaves_wide;
		int32_t wx = wrap_axis(x, world);
		int32_t wy = wrap_axis(y, world);
		int32_t lx = 0;
		int32_t ly = 0;
		int idx;
		const struct belief_leaf *leaf;

		idx = leaf_of_world(map, wx, wy, &lx, &ly);
		if (idx < 0)
			return NULL;
		leaf = &map->leaves[idx];
		if (!leaf->live || leaf->cells == NULL)
			return NULL;
		return &leaf->cells[(uint32_t)ly * map->side + (uint32_t)lx];
	}
	if (!on_world(map, x, y))
		return NULL;
	return &map->cells[(uint32_t)y * map->width + (uint32_t)x];
}

void belief_hold_terrain(struct belief_map *map, struct proto_map6_cell *cells, uint32_t ncells)
{
	uint32_t i;

	if (map == NULL || cells == NULL)
		return;
	for (i = 0; i < ncells; i++) {
		const struct proto_map6_cell *known;

		if (cells[i].terrain_id != 0)
			continue;
		known = known_terrain(map, cells[i].x, cells[i].y);
		if (known == NULL || known->terrain_id == 0)
			continue;
		cells[i].terrain_id = known->terrain_id;
		cells[i].flags = known->flags;
		cells[i].watermark = known->watermark;
	}
}

int belief_merge(struct belief_map *map, const struct proto_view6_window *win,
		 const struct proto_map6_cell *cells, uint32_t ncells,
		 const struct proto_map_object *objs, uint32_t nobjs,
		 const struct proto_map6_pub *pubs, uint32_t npubs,
		 uint64_t generation, uint64_t sim_tick)
{
	uint32_t i;
	int changed = 0;

	if (map != NULL && map->leaf_mode)
		return merge_leaves(map, win, cells, ncells, objs, nobjs, pubs, npubs, generation,
				    sim_tick);
	if (map == NULL || win == NULL || cells == NULL || ncells != PROTO_VIEW6_CELLS)
		return -1;
	if (nobjs > 0 && objs == NULL)
		return -1;
	if (win->world_gen == 0 && map->world_gen != 0)
		return 0;
	if (win->world_gen != map->world_gen) {
		clear_memory(map);
		map->world_gen = win->world_gen;
		changed = 1;
	}
	for (i = 0; i < ncells; i++) {
		struct proto_map6_cell *dst;
		uint32_t slot;

		if (!on_world(map, cells[i].x, cells[i].y))
			continue;
		slot = (uint32_t)cells[i].y * map->width + (uint32_t)cells[i].x;
		dst = &map->cells[slot];
		if (cells[i].terrain_id == 0 && dst->terrain_id != 0)
			continue;
		if (dst->terrain_id != cells[i].terrain_id || dst->flags != cells[i].flags ||
		    dst->watermark != cells[i].watermark) {
			dst->terrain_id = cells[i].terrain_id;
			dst->flags = cells[i].flags;
			dst->watermark = cells[i].watermark;
			changed = 1;
		}
	}
	for (i = 0; i < map->object_count;) {
		if (!in_window(map->objects[i].x, map->objects[i].y, win)) {
			i++;
			continue;
		}
		{
			uint32_t k;
			int still = 0;

			for (k = 0; k < nobjs; k++) {
				if (objs[k].object_id == map->objects[i].object_id) {
					still = 1;
					break;
				}
			}
			if (still) {
				i++;
				continue;
			}
		}
		drop_object(map, i);
		changed = 1;
	}
	for (i = 0; i < nobjs; i++) {
		int slot;

		if (!in_window(objs[i].x, objs[i].y, win))
			continue;
		if (!on_world(map, objs[i].x, objs[i].y))
			continue;
		slot = find_object(map, objs[i].object_id);
		if (slot < 0) {
			if (map->object_count >= PROTO_MAP6_OBJECT_CAP)
				continue;
			slot = (int)map->object_count;
			map->object_count++;
			changed = 1;
		} else if (memcmp(&map->objects[slot], &objs[i], sizeof objs[i]) != 0) {
			changed = 1;
		}
		map->objects[slot] = objs[i];
		if (copy_pub_name(map, (uint32_t)slot, pubs, npubs) != 0)
			changed = 1;
	}
	if (generation != map->generation || sim_tick != map->sim_tick) {
		map->generation = generation;
		map->sim_tick = sim_tick;
	}
	return changed;
}

static int grow_add(struct grow *g, const void *src, size_t n)
{
	if (n == 0)
		return 0;
	if (g->n > SIZE_MAX - n)
		return -1;
	if (g->n + n > g->cap) {
		size_t cap = g->cap == 0 ? 256u : g->cap;
		uint8_t *next;

		while (cap < g->n + n) {
			if (cap > SIZE_MAX / 2u)
				return -1;
			cap *= 2u;
		}
		next = realloc(g->p, cap);
		if (next == NULL)
			return -1;
		g->p = next;
		g->cap = cap;
	}
	memcpy(g->p + g->n, src, n);
	g->n += n;
	return 0;
}

static int push_frame(struct belief_frame **frames, uint32_t *count, uint32_t *cap,
		      uint16_t type, uint8_t *bytes, uint32_t nbytes)
{
	if (*count == *cap) {
		uint32_t next_cap = *cap == 0 ? 8u : *cap * 2u;
		struct belief_frame *next = realloc(*frames, (size_t)next_cap * sizeof *next);

		if (next == NULL)
			return -1;
		*frames = next;
		*cap = next_cap;
	}
	(*frames)[*count].type = type;
	(*frames)[*count].bytes = bytes;
	(*frames)[*count].nbytes = nbytes;
	(*count)++;
	return 0;
}

static int append_names(struct grow *g, const struct belief_map *map, int32_t x0, int32_t y,
			int32_t n)
{
	struct proto_view_names hdr;
	uint32_t i;
	uint32_t count = 0;

	for (i = 0; i < map->object_count; i++) {
		const struct proto_map_object *obj = &map->objects[i];

		if (obj->y != y || obj->x < x0 || obj->x >= x0 + n)
			continue;
		if (map->name_len[i] == 0 || map->name_len[i] > PROTO_VIEW_NAME_MAX)
			continue;
		count++;
	}
	memset(&hdr, 0, sizeof hdr);
	hdr.count = count;
	if (grow_add(g, &hdr, sizeof hdr) != 0)
		return -1;
	for (i = 0; i < map->object_count; i++) {
		struct proto_view_name one;
		unsigned char pad[4];
		const struct proto_map_object *obj = &map->objects[i];
		uint16_t len;
		size_t pad_n;

		if (obj->y != y || obj->x < x0 || obj->x >= x0 + n)
			continue;
		len = map->name_len[i];
		if (len == 0 || len > PROTO_VIEW_NAME_MAX)
			continue;
		memset(&one, 0, sizeof one);
		memset(pad, 0, sizeof pad);
		one.object_id = obj->object_id;
		one.len = len;
		pad_n = (4u - ((size_t)len % 4u)) % 4u;
		if (grow_add(g, &one, sizeof one) != 0 || grow_add(g, map->name[i], len) != 0)
			return -1;
		if (pad_n != 0 && grow_add(g, pad, pad_n) != 0)
			return -1;
	}
	return 0;
}

static int encode_row(const struct belief_map *map, uint32_t y, uint32_t x0, uint32_t n,
		      int more, struct belief_frame **frames, uint32_t *count, uint32_t *cap)
{
	struct proto_view_snapshot snap;
	struct proto_view6_window win;
	struct proto_map_object shown[PROTO_MAP6_OBJECT_CAP];
	struct grow g;
	uint32_t i;
	uint32_t nshown = 0;
	uint8_t *bytes;

	memset(&g, 0, sizeof g);
	memset(&snap, 0, sizeof snap);
	memset(&win, 0, sizeof win);
	for (i = 0; i < map->object_count && nshown < PROTO_MAP6_OBJECT_CAP; i++) {
		const struct proto_map_object *obj = &map->objects[i];

		if (obj->y != (int32_t)y || obj->x < (int32_t)x0 ||
		    obj->x >= (int32_t)x0 + (int32_t)n)
			continue;
		shown[nshown++] = *obj;
	}
	snap.generation = map->generation;
	snap.flags = more ? (uint32_t)PROTO_VIEW_MORE : 0u;
	snap.cell_count = n;
	snap.object_count = nshown;
	snap.ruleset_id = 6u;
	snap.sim_tick = map->sim_tick;
	win.origin_x = (int32_t)x0;
	win.origin_y = (int32_t)y;
	win.world_gen = map->world_gen;
	if (grow_add(&g, &snap, sizeof snap) != 0 || grow_add(&g, &win, sizeof win) != 0 ||
	    grow_add(&g, map->cells + (size_t)y * map->width + x0,
		     (size_t)n * sizeof(struct proto_map6_cell)) != 0 ||
	    (nshown != 0 &&
	     grow_add(&g, shown, (size_t)nshown * sizeof shown[0]) != 0) ||
	    append_names(&g, map, (int32_t)x0, (int32_t)y, (int32_t)n) != 0) {
		free(g.p);
		return -1;
	}
	if (g.n > UINT32_MAX) {
		free(g.p);
		return -1;
	}
	bytes = g.p;
	if (push_frame(frames, count, cap, (uint16_t)PROTO_VIEW_MAP_IMAGE, bytes,
		       (uint32_t)g.n) != 0) {
		free(bytes);
		return -1;
	}
	return 0;
}

static int encode_full(const struct belief_map *map, struct belief_frame **frames,
		       uint32_t *count)
{
	uint32_t cap = 0;
	uint32_t y;
	uint32_t slices;
	uint32_t produced = 0;
	uint32_t total;

	slices = (map->width + PROTO_VIEW_MAX_CELLS - 1u) / PROTO_VIEW_MAX_CELLS;
	total = map->height * slices;
	*frames = NULL;
	*count = 0;
	for (y = 0; y < map->height; y++) {
		uint32_t x0;

		for (x0 = 0; x0 < map->width;) {
			uint32_t n = map->width - x0;
			int more;

			if (n > PROTO_VIEW_MAX_CELLS)
				n = PROTO_VIEW_MAX_CELLS;
			produced++;
			more = produced < total;
			if (encode_row(map, y, x0, n, more, frames, count, &cap) != 0) {
				belief_frames_free(*frames, *count);
				*frames = NULL;
				*count = 0;
				return -1;
			}
			x0 += n;
		}
	}
	return 0;
}

static int cell_watermark(const struct belief_map *map, int32_t x, int32_t y, uint64_t *out)
{
	if (!on_world(map, x, y))
		return -1;
	*out = map->cells[(uint32_t)y * map->width + (uint32_t)x].watermark;
	return 0;
}

static int encode_delta(const struct belief_map *map, uint64_t base,
			struct belief_frame **frames, uint32_t *count)
{
	uint8_t ops[PROTO_DELTA_MAX];
	uint32_t at = 0;
	uint32_t op_count = 0;
	uint32_t i;
	struct proto_view_map_delta hdr;
	struct proto_view6_window win;
	struct grow g;
	uint8_t *bytes;

	for (i = 0; i < map->width * map->height; i++) {
		struct proto_delta_op op;
		const struct proto_map6_cell *cell = &map->cells[i];

		if (cell->watermark <= base)
			continue;
		memset(&op, 0, sizeof op);
		op.code = (uint16_t)PROTO_DELTA_CELL_REPLACE;
		op.nbytes = (uint32_t)sizeof *cell;
		if (at > PROTO_DELTA_MAX - sizeof op - sizeof *cell)
			return 1;
		memcpy(ops + at, &op, sizeof op);
		at += (uint32_t)sizeof op;
		memcpy(ops + at, cell, sizeof *cell);
		at += (uint32_t)sizeof *cell;
		op_count++;
	}
	for (i = 0; i < map->object_count; i++) {
		struct proto_delta_op op;
		uint64_t mark = 0;
		uint16_t name_len = map->name_len[i];
		uint16_t name_reserved = 0;
		size_t pad_n;
		uint32_t body;

		if (name_len > PROTO_VIEW_NAME_MAX)
			name_len = 0;
		if (cell_watermark(map, map->objects[i].x, map->objects[i].y, &mark) != 0 ||
		    mark <= base)
			continue;
		pad_n = (4u - ((size_t)name_len % 4u)) % 4u;
		body = (uint32_t)(sizeof(struct proto_map_object) + 4u + name_len + pad_n);
		memset(&op, 0, sizeof op);
		op.code = (uint16_t)PROTO_DELTA_OBJECT_REPLACE;
		op.nbytes = body;
		if ((size_t)at + sizeof op + body > PROTO_DELTA_MAX)
			return 1;
		memcpy(ops + at, &op, sizeof op);
		at += (uint32_t)sizeof op;
		memcpy(ops + at, &map->objects[i], sizeof map->objects[i]);
		at += (uint32_t)sizeof map->objects[i];
		memcpy(ops + at, &name_len, sizeof name_len);
		at += (uint32_t)sizeof name_len;
		memcpy(ops + at, &name_reserved, sizeof name_reserved);
		at += (uint32_t)sizeof name_reserved;
		if (name_len != 0) {
			memcpy(ops + at, map->name[i], name_len);
			at += name_len;
		}
		if (pad_n != 0) {
			memset(ops + at, 0, pad_n);
			at += (uint32_t)pad_n;
		}
		op_count++;
	}
	memset(&g, 0, sizeof g);
	memset(&hdr, 0, sizeof hdr);
	memset(&win, 0, sizeof win);
	hdr.world_gen = map->world_gen;
	hdr.base_watermark = base;
	hdr.generation = map->generation;
	hdr.op_count = op_count;
	hdr.ruleset_id = 6u;
	hdr.sim_tick = map->sim_tick;
	win.world_gen = map->world_gen;
	if (grow_add(&g, &hdr, sizeof hdr) != 0 || grow_add(&g, &win, sizeof win) != 0 ||
	    (at != 0 && grow_add(&g, ops, at) != 0)) {
		free(g.p);
		return -1;
	}
	if (g.n > UINT32_MAX) {
		free(g.p);
		return -1;
	}
	bytes = g.p;
	*frames = NULL;
	*count = 0;
	{
		uint32_t cap = 0;

		if (push_frame(frames, count, &cap, (uint16_t)PROTO_VIEW_MAP_DELTA, bytes,
			       (uint32_t)g.n) != 0) {
			free(bytes);
			return -1;
		}
	}
	return 0;
}

static int pack_delta(const struct belief_map *map, const struct proto_view6_window *win,
		      uint64_t generation, uint64_t sim_tick, const uint8_t *ops, uint32_t at,
		      uint32_t op_count, struct belief_frame **frames, uint32_t *count,
		      uint32_t *cap)
{
	struct proto_view_map_delta hdr;
	struct proto_view6_window head;
	struct grow g;
	uint8_t *bytes;

	memset(&g, 0, sizeof g);
	memset(&hdr, 0, sizeof hdr);
	head = *win;
	head.world_gen = map->world_gen;
	head.reserved0 = 0;
	head.reserved1 = 0;
	hdr.world_gen = map->world_gen;
	hdr.generation = generation;
	hdr.op_count = op_count;
	hdr.ruleset_id = 6u;
	hdr.sim_tick = sim_tick;
	if (grow_add(&g, &hdr, sizeof hdr) != 0 || grow_add(&g, &head, sizeof head) != 0 ||
	    (at != 0 && grow_add(&g, ops, at) != 0)) {
		free(g.p);
		return -1;
	}
	if (g.n > UINT32_MAX) {
		free(g.p);
		return -1;
	}
	bytes = g.p;
	if (push_frame(frames, count, cap, (uint16_t)PROTO_VIEW_MAP_DELTA, bytes,
		       (uint32_t)g.n) != 0) {
		free(bytes);
		return -1;
	}
	return 0;
}

static int append_cell_op(uint8_t *ops, uint32_t *at, uint32_t *op_count,
			  const struct proto_map6_cell *cell)
{
	struct proto_delta_op op;

	if (*at > PROTO_DELTA_MAX - (uint32_t)sizeof op - (uint32_t)sizeof *cell)
		return -1;
	memset(&op, 0, sizeof op);
	op.code = (uint16_t)PROTO_DELTA_CELL_REPLACE;
	op.nbytes = (uint32_t)sizeof *cell;
	memcpy(ops + *at, &op, sizeof op);
	*at += (uint32_t)sizeof op;
	memcpy(ops + *at, cell, sizeof *cell);
	*at += (uint32_t)sizeof *cell;
	(*op_count)++;
	return 0;
}

static int append_object_op(uint8_t *ops, uint32_t *at, uint32_t *op_count,
			    const struct belief_map *map, uint32_t index)
{
	struct proto_delta_op op;
	uint16_t name_len = map->name_len[index];
	uint16_t name_reserved = 0;
	uint32_t pad_n;
	uint32_t body;

	if (name_len > PROTO_VIEW_NAME_MAX)
		name_len = 0;
	pad_n = (4u - (name_len % 4u)) % 4u;
	body = (uint32_t)sizeof(struct proto_map_object) + 4u + name_len + pad_n;
	if ((size_t)*at + sizeof op + body > PROTO_DELTA_MAX)
		return -1;
	memset(&op, 0, sizeof op);
	op.code = (uint16_t)PROTO_DELTA_OBJECT_REPLACE;
	op.nbytes = body;
	memcpy(ops + *at, &op, sizeof op);
	*at += (uint32_t)sizeof op;
	memcpy(ops + *at, &map->objects[index], sizeof map->objects[index]);
	*at += (uint32_t)sizeof map->objects[index];
	memcpy(ops + *at, &name_len, sizeof name_len);
	*at += (uint32_t)sizeof name_len;
	memcpy(ops + *at, &name_reserved, sizeof name_reserved);
	*at += (uint32_t)sizeof name_reserved;
	if (name_len != 0) {
		memcpy(ops + *at, map->name[index], name_len);
		*at += name_len;
	}
	if (pad_n != 0) {
		memset(ops + *at, 0, pad_n);
		*at += pad_n;
	}
	(*op_count)++;
	return 0;
}

int belief_encode_window(const struct belief_map *map, const struct proto_view6_window *win,
			 uint64_t generation, uint64_t sim_tick, struct belief_frame **out,
			 uint32_t *count)
{
	uint8_t cells[PROTO_DELTA_MAX];
	uint8_t objs[PROTO_DELTA_MAX];
	uint64_t boxes[PROTO_VIEW_MAX_OBJECTS];
	uint32_t cell_at = 0;
	uint32_t cell_ops = 0;
	uint32_t obj_at = 0;
	uint32_t obj_ops = 0;
	uint32_t nboxes = 0;
	uint32_t i;
	int32_t y;
	int32_t x;

	if (map == NULL || win == NULL || out == NULL || count == NULL)
		return -1;
	if (map->leaf_mode)
		return encode_leaves_window(map, win, generation, sim_tick, out, count);
	*out = NULL;
	*count = 0;
	for (y = win->origin_y; y < win->origin_y + (int32_t)PROTO_VIEW6_SIDE; y++) {
		for (x = win->origin_x; x < win->origin_x + (int32_t)PROTO_VIEW6_SIDE; x++) {
			const struct proto_map6_cell *cell;

			if (!on_world(map, x, y))
				continue;
			cell = &map->cells[(uint32_t)y * map->width + (uint32_t)x];
			if (append_cell_op(cells, &cell_at, &cell_ops, cell) != 0)
				return -1;
		}
	}
	for (i = 0; i < map->object_count; i++) {
		if (!in_window(map->objects[i].x, map->objects[i].y, win) ||
		    !on_world(map, map->objects[i].x, map->objects[i].y))
			continue;
		if (append_object_op(objs, &obj_at, &obj_ops, map, i) != 0) {
			belief_frames_free(*out, *count);
			*out = NULL;
			*count = 0;
			return -1;
		}
		if (nboxes < PROTO_VIEW_MAX_OBJECTS &&
		    belief_pack_of(map, map->objects[i].object_id) != NULL)
			boxes[nboxes++] = map->objects[i].object_id;
	}
	return emit_window_frames(map, win, generation, sim_tick, cells, cell_at, cell_ops, objs,
				  obj_at, obj_ops, boxes, nboxes, out, count);
}

int belief_select_leaf(const struct belief_map *map, uint32_t reserved, int body_leaf,
		       int *leaf_sel)
{
	if (leaf_sel == NULL)
		return -1;
	if (reserved == 0u) {
		*leaf_sel = -1;
		return 0;
	}
	if (map == NULL || !map->leaf_mode || map->leaf_count == 0)
		return -1;
	if (reserved == PROTO_VIEW_LEAF_BODY) {
		if (body_leaf < 0 || (uint32_t)body_leaf >= map->leaf_count)
			return 1;
		*leaf_sel = body_leaf;
		return 0;
	}
	if (reserved >= 1u && reserved <= map->leaf_count) {
		*leaf_sel = (int)reserved - 1;
		return 0;
	}
	return -1;
}

int belief_fill_grid(const struct belief_map *map, struct proto_view_leaf_grid *out)
{
	uint32_t i;

	if (map == NULL || out == NULL || !map->leaf_mode)
		return -1;
	memset(out, 0, sizeof *out);
	out->leaves_wide = map->leaves_wide;
	out->side = map->side;
	if (map->leaf_count > PROTO_SCAFFOLD_LEAVES)
		return -1;
	out->leaf_count = (uint16_t)map->leaf_count;
	out->world_gen = map->world_gen;
	for (i = 0; i < map->leaf_count; i++)
		out->live[i] = map->leaves[i].live ? 1u : 0u;
	return 0;
}

int belief_leaf_cell(const struct belief_map *map, uint32_t index, int32_t local_x,
		     int32_t local_y, struct proto_map6_cell *out)
{
	const struct belief_leaf *leaf;

	if (map == NULL || !map->leaf_mode || out == NULL || index >= map->leaf_count)
		return -1;
	leaf = &map->leaves[index];
	if (!leaf->live || leaf->cells == NULL)
		return -1;
	if (local_x < 0 || local_y < 0 || (uint32_t)local_x >= map->side ||
	    (uint32_t)local_y >= map->side)
		return -1;
	*out = leaf->cells[(uint32_t)local_y * map->side + (uint32_t)local_x];
	return 0;
}

int belief_leaf_object(const struct belief_map *map, uint32_t index, uint64_t object_id,
		       int32_t *local_x, int32_t *local_y)
{
	const struct belief_leaf *leaf;
	int slot;

	if (map == NULL || !map->leaf_mode || index >= map->leaf_count)
		return -1;
	leaf = &map->leaves[index];
	if (!leaf->live)
		return -1;
	slot = find_in_leaf(leaf, object_id);
	if (slot < 0)
		return -1;
	if (local_x != NULL)
		*local_x = leaf->objects[slot].x;
	if (local_y != NULL)
		*local_y = leaf->objects[slot].y;
	return 0;
}

int belief_encode(const struct belief_map *map, const struct proto_view_map_request *req,
		  int leaf_sel, struct belief_frame **out, uint32_t *count)
{
	int delta;

	if (map == NULL || out == NULL || count == NULL)
		return -1;
	if (map->leaf_mode)
		return encode_leaves(map, req, leaf_sel, out, count);
	if (leaf_sel >= 0)
		return -1;
	*out = NULL;
	*count = 0;
	if (req != NULL && req->have_base == 1u && req->world_gen == map->world_gen) {
		delta = encode_delta(map, req->watermark, out, count);
		if (delta == 0)
			return 0;
		if (delta < 0)
			return -1;
		belief_frames_free(*out, *count);
		*out = NULL;
		*count = 0;
	}
	return encode_full(map, out, count);
}

void belief_frames_free(struct belief_frame *frames, uint32_t count)
{
	uint32_t i;

	if (frames == NULL)
		return;
	for (i = 0; i < count; i++)
		free(frames[i].bytes);
	free(frames);
}
