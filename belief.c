#include "belief.h"

#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>
#include <limits.h>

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

void belief_free(struct belief_map *map)
{
	if (map == NULL)
		return;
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

int belief_flush(struct belief_map *map)
{
	unsigned char *buf = NULL;
	size_t n = 0;
	int rc;

	if (map == NULL)
		return -1;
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

int belief_merge(struct belief_map *map, const struct proto_view6_window *win,
		 const struct proto_map6_cell *cells, uint32_t ncells,
		 const struct proto_map_object *objs, uint32_t nobjs,
		 const struct proto_map6_pub *pubs, uint32_t npubs,
		 uint64_t generation, uint64_t sim_tick)
{
	uint32_t i;
	int changed = 0;

	if (map == NULL || win == NULL || cells == NULL || ncells != PROTO_VIEW6_CELLS)
		return -1;
	if (nobjs > 0 && objs == NULL)
		return -1;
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

struct grow {
	uint8_t *p;
	size_t n;
	size_t cap;
};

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
	uint32_t cell_at = 0;
	uint32_t cell_ops = 0;
	uint32_t obj_at = 0;
	uint32_t obj_ops = 0;
	uint32_t cap = 0;
	uint32_t i;
	int32_t y;
	int32_t x;

	if (map == NULL || win == NULL || out == NULL || count == NULL)
		return -1;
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
	}
	if (cell_ops == 0 && obj_ops == 0)
		return 0;
	if (cell_ops > 0 && obj_ops > 0 &&
	    (size_t)cell_at + obj_at <= PROTO_DELTA_MAX) {
		uint8_t both[PROTO_DELTA_MAX];

		memcpy(both, cells, cell_at);
		memcpy(both + cell_at, objs, obj_at);
		if (pack_delta(map, win, generation, sim_tick, both, cell_at + obj_at,
			       cell_ops + obj_ops, out, count, &cap) != 0) {
			belief_frames_free(*out, *count);
			*out = NULL;
			*count = 0;
			return -1;
		}
		return 0;
	}
	if (cell_ops > 0 &&
	    pack_delta(map, win, generation, sim_tick, cells, cell_at, cell_ops, out, count,
		       &cap) != 0) {
		belief_frames_free(*out, *count);
		*out = NULL;
		*count = 0;
		return -1;
	}
	if (obj_ops > 0 &&
	    pack_delta(map, win, generation, sim_tick, objs, obj_at, obj_ops, out, count,
		       &cap) != 0) {
		belief_frames_free(*out, *count);
		*out = NULL;
		*count = 0;
		return -1;
	}
	return 0;
}

int belief_encode(const struct belief_map *map, const struct proto_view_map_request *req,
		  struct belief_frame **out, uint32_t *count)
{
	int delta;

	if (map == NULL || out == NULL || count == NULL)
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
