/* partread - read files out of an ext4 partition without mounting it.
 *
 * The Nova Native userspace has no mount(8), no ls and no dd, but the sensor
 * registry that the ADSP needs lives inside the persist partition.  This tool
 * speaks just enough ext4 to walk directories and copy a file out:
 *
 *   partread probe                       identify ext4 partitions
 *   partread ls <dev> <path>             list a directory
 *   partread get <dev> <path> <outfile>  copy one file out
 *
 * Only extent-mapped files are supported, which is what Android's mke2fs
 * produces for /persist.
 */
#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <unistd.h>

#define EXT4_MAGIC 0xEF53
#define EXT4_EXTENTS_FL 0x00080000
#define EXT4_EXTENT_MAGIC 0xF30A
#define EXT4_ROOT_INO 2

static int dev_fd = -1;
static uint32_t block_size;
static uint32_t inodes_per_group;
static uint32_t inode_size;
static uint32_t first_data_block;
static uint64_t desc_size;
static uint64_t gd_block;

static const char *dev_name;

struct superblock_info {
	uint32_t inodes_count;
	uint64_t blocks_count;
	uint32_t log_block_size;
	uint32_t blocks_per_group;
	uint32_t inodes_per_group;
	uint16_t magic;
	uint32_t inode_size;
	uint16_t desc_size;
	char label[17];
};

static int pread_full(int fd, void *buf, size_t len, off_t off)
{
	size_t done = 0;

	while (done < len) {
		ssize_t n = pread(fd, (char *)buf + done, len - done, off + done);

		if (n <= 0)
			return -1;
		done += (size_t)n;
	}
	return 0;
}

static int read_block(uint64_t block, void *buf, size_t len)
{
	if (len > block_size)
		return -1;
	return pread_full(dev_fd, buf, len, (off_t)(block * block_size));
}

static int read_super(int fd, struct superblock_info *sb)
{
	unsigned char raw[1024];

	if (pread_full(fd, raw, sizeof(raw), 1024) < 0)
		return -1;
	sb->inodes_count = *(uint32_t *)(raw + 0);
	sb->blocks_count = *(uint32_t *)(raw + 4);
	sb->log_block_size = *(uint32_t *)(raw + 24);
	sb->blocks_per_group = *(uint32_t *)(raw + 32);
	sb->inodes_per_group = *(uint32_t *)(raw + 40);
	sb->magic = *(uint16_t *)(raw + 56);
	sb->inode_size = *(uint16_t *)(raw + 88);
	sb->desc_size = *(uint16_t *)(raw + 254);
	memcpy(sb->label, raw + 120, 16);
	sb->label[16] = 0;
	return 0;
}

static int mount_fs(const char *dev)
{
	struct superblock_info sb;

	dev_fd = open(dev, O_RDONLY);
	if (dev_fd < 0)
		return -1;
	if (read_super(dev_fd, &sb) < 0 || sb.magic != EXT4_MAGIC) {
		close(dev_fd);
		dev_fd = -1;
		return -1;
	}
	block_size = 1024u << sb.log_block_size;
	inodes_per_group = sb.inodes_per_group;
	inode_size = sb.inode_size ? sb.inode_size : 128;
	first_data_block = (block_size == 1024) ? 1 : 0;
	desc_size = sb.desc_size >= 32 ? sb.desc_size : 32;
	gd_block = first_data_block + 1;
	dev_name = dev;
	return 0;
}

struct inode {
	uint32_t mode;
	uint64_t size;
	uint32_t flags;
	uint32_t block[15];
};

static int read_inode(uint32_t ino, struct inode *out)
{
	unsigned char group_buf[64];
	uint32_t group = (ino - 1) / inodes_per_group;
	uint32_t index = (ino - 1) % inodes_per_group;
	uint64_t gd_off = gd_block * block_size + (uint64_t)group * desc_size;
	unsigned char raw[256];
	uint64_t inode_table;

	if (pread_full(dev_fd, group_buf, sizeof(group_buf), (off_t)gd_off) < 0)
		return -1;
	inode_table = *(uint32_t *)(group_buf + 8);
	if (pread_full(dev_fd, raw, inode_size > sizeof(raw) ? sizeof(raw) : inode_size,
		       (off_t)(inode_table * block_size + (uint64_t)index * inode_size)) < 0)
		return -1;

	memset(out, 0, sizeof(*out));
	out->mode = *(uint16_t *)(raw + 0);
	out->size = *(uint32_t *)(raw + 4) | ((uint64_t)*(uint32_t *)(raw + 108) << 32);
	out->flags = *(uint32_t *)(raw + 32);
	memcpy(out->block, raw + 40, sizeof(out->block));
	return 0;
}

static int file_read_range(uint64_t block, uint64_t len, unsigned char *dst)
{
	if (len > block_size)
		len = block_size;
	return read_block(block, dst, len);
}

/* Walk one extent tree node: either the inode's inline header (depth 0) or a
 * full index block read from disk. */
static int walk_extents(const unsigned char *node, uint32_t depth, uint64_t fpos,
			uint64_t want, uint64_t *copied, unsigned char *out,
			uint64_t out_len)
{
	uint16_t entries;
	unsigned i;

	if (*(const uint16_t *)node != EXT4_EXTENT_MAGIC)
		return -1;
	entries = *(const uint16_t *)(node + 2);

	for (i = 0; i < entries && *copied < out_len; i++) {
		const unsigned char *entry = node + 12 + (size_t)i * 12;
		uint32_t ee_block = *(const uint32_t *)entry;
		uint16_t ee_len = *(const uint16_t *)(entry + 4);
		uint32_t ee_start = *(const uint32_t *)(entry + 8) |
				    ((uint64_t)*(const uint16_t *)(entry + 6) << 32);
		uint64_t start_byte = (uint64_t)ee_block * block_size;
		uint64_t len_bytes;

		if (ee_len > 32768)
			ee_len -= 32768; /* uninitialised extent, still mapped */
		len_bytes = (uint64_t)ee_len * block_size;
		if (start_byte + len_bytes <= fpos)
			continue;
		if (start_byte > fpos + want)
			break;

		if (depth > 0) {
			unsigned char *child = malloc(block_size);
			int rc;

			if (!child)
				return -1;
			if (read_block(ee_start, child, block_size) < 0) {
				free(child);
				return -1;
			}
			rc = walk_extents(child, depth - 1, fpos, want, copied, out,
					  out_len);
			free(child);
			if (rc < 0)
				return -1;
		} else {
			uint64_t from = start_byte > fpos ? start_byte : fpos;
			uint64_t to = start_byte + len_bytes;
			uint64_t off = from;
			unsigned char *tmp = malloc(block_size);

			if (!tmp)
				return -1;
			if (to > fpos + want)
				to = fpos + want;
			while (off < to && *copied < out_len) {
				uint64_t blk = ee_start + (off - start_byte) / block_size;
				uint64_t in_blk = off % block_size;
				uint64_t chunk = block_size - in_blk;

				if (read_block(blk, tmp, block_size) < 0) {
					free(tmp);
					return -1;
				}
				if (chunk > to - off)
					chunk = to - off;
				if (chunk > out_len - *copied)
					chunk = out_len - *copied;
				memcpy(out + *copied, tmp + in_blk, chunk);
				*copied += chunk;
				off += chunk;
			}
			free(tmp);
		}
	}
	return 0;
}

static int read_file_data(const struct inode *ino, unsigned char *out,
			  uint64_t want)
{
	unsigned char *node;
	uint64_t copied = 0;
	uint16_t depth;

	if (!(ino->flags & EXT4_EXTENTS_FL))
		return -1;
	node = malloc(block_size);
	if (!node)
		return -1;
	memset(node, 0, 60);
	memcpy(node, ino->block, sizeof(ino->block) < 60 ? sizeof(ino->block) : 60);
	depth = *(uint16_t *)(node + 6);
	if (walk_extents(node, depth, 0, want, &copied, out, want) < 0) {
		free(node);
		return -1;
	}
	free(node);
	return (int)copied;
}

static int lookup(const char *path, struct inode *out)
{
	uint32_t ino = EXT4_ROOT_INO;
	char *copy = strdup(path);
	char *save = NULL;
	char *part;

	if (!copy)
		return -1;
	part = strtok_r(copy, "/", &save);
	while (part) {
		struct inode dir;
		unsigned char *data;
		uint64_t pos = 0;
		int found = 0;
		int n;

		if (read_inode(ino, &dir) < 0 || !(dir.mode & 0040000)) {
			free(copy);
			return -1;
		}
		data = malloc(dir.size ? dir.size : block_size);
		if (!data) {
			free(copy);
			return -1;
		}
		n = read_file_data(&dir, data, dir.size);
		if (n < 0) {
			free(data);
			free(copy);
			return -1;
		}
		while (pos + 8 <= (uint64_t)n && !found) {
			uint32_t child = *(uint32_t *)(data + pos);
			uint16_t rec = *(uint16_t *)(data + pos + 4);
			uint8_t name_len = data[pos + 6];

			if (rec < 8)
				break;
			if (name_len && pos + 8 + name_len <= (uint64_t)n &&
			    strlen(part) == name_len &&
			    memcmp(data + pos + 8, part, name_len) == 0) {
				ino = child;
				found = 1;
			}
			pos += rec;
		}
		free(data);
		part = strtok_r(NULL, "/", &save);
		if (!found && part != NULL) {
			free(copy);
			return -1;
		}
	}
	free(copy);
	return read_inode(ino, out);
}

static int cmd_ls(const char *path)
{
	struct inode dir;
	unsigned char *data;
	uint64_t pos = 0;
	int n;

	if (lookup(path, &dir) < 0) {
		fprintf(stderr, "partread: %s: not found\n", path);
		return 1;
	}
	if (!(dir.mode & 0040000)) {
		fprintf(stderr, "partread: %s: not a directory\n", path);
		return 1;
	}
	data = malloc(dir.size ? dir.size : block_size);
	if (!data || (n = read_file_data(&dir, data, dir.size)) < 0) {
		fprintf(stderr, "partread: %s: read failed\n", path);
		return 1;
	}
	while (pos + 8 <= (uint64_t)n) {
		uint32_t child = *(uint32_t *)(data + pos);
		uint16_t rec = *(uint16_t *)(data + pos + 4);
		uint8_t name_len = data[pos + 6];

		if (rec < 8)
			break;
		if (name_len && pos + 8 + name_len <= (uint64_t)n) {
			printf("%8u %.*s\n", child, name_len, data + pos + 8);
		}
		pos += rec;
	}
	free(data);
	return 0;
}

static int cmd_get(const char *path, const char *out_path)
{
	struct inode ino;
	unsigned char *data;
	int n;
	FILE *out;

	if (lookup(path, &ino) < 0) {
		fprintf(stderr, "partread: %s: not found\n", path);
		return 1;
	}
	if (ino.mode & 0040000) {
		fprintf(stderr, "partread: %s: is a directory\n", path);
		return 1;
	}
	data = malloc(ino.size ? ino.size : 1);
	if (!data) {
		fprintf(stderr, "partread: out of memory\n");
		return 1;
	}
	n = read_file_data(&ino, data, ino.size);
	if (n < 0) {
		fprintf(stderr, "partread: %s: read failed\n", path);
		free(data);
		return 1;
	}
	out = fopen(out_path, "wb");
	if (!out) {
		fprintf(stderr, "partread: %s: %s\n", out_path, strerror(errno));
		free(data);
		return 1;
	}
	fwrite(data, 1, (size_t)n, out);
	fclose(out);
	printf("partread: %s -> %s (%d bytes)\n", path, out_path, n);
	free(data);
	return 0;
}

static int cmd_hex(const char *path, int limit)
{
	struct inode ino;
	unsigned char *data;
	int n, i;

	if (lookup(path, &ino) < 0) {
		fprintf(stderr, "partread: %s: not found\n", path);
		return 1;
	}
	printf("%s size=%llu mode=0%o\n", path, (unsigned long long)ino.size, ino.mode);
	data = malloc(ino.size ? ino.size : 1);
	if (!data || (n = read_file_data(&ino, data, ino.size)) < 0) {
		fprintf(stderr, "partread: %s: read failed\n", path);
		return 1;
	}
	for (i = 0; i < n && i < limit; i++) {
		printf("%02x ", data[i]);
		if ((i + 1) % 16 == 0)
			printf("\n");
	}
	printf("\n");
	free(data);
	return 0;
}

static int cmd_probe(void)
{
	int i;

	for (i = 1; i < 200; i++) {
		char dev[64];
		struct superblock_info sb;

		snprintf(dev, sizeof(dev), "/dev/mmcblk0p%d", i);
		int fd = open(dev, O_RDONLY);

		if (fd < 0)
			continue;
		if (read_super(fd, &sb) == 0 && sb.magic == EXT4_MAGIC) {
			off_t end = lseek(fd, 0, SEEK_END);

			printf("%s ext4 label='%s' blocks=%llu size=%lldMB inodes=%u\n",
			       dev, sb.label,
			       (unsigned long long)sb.blocks_count,
			       (long long)(end >> 20),
			       sb.inodes_count);
		}
		close(fd);
	}
	return 0;
}

int main(int argc, char **argv)
{
	if (argc >= 2 && !strcmp(argv[1], "probe"))
		return cmd_probe();
	if (argc >= 3) {
		if (mount_fs(argv[2]) < 0) {
			fprintf(stderr, "partread: %s: not ext4\n", argv[2]);
			return 1;
		}
		if (!strcmp(argv[1], "ls") && argc >= 4)
			return cmd_ls(argv[3]);
		if (!strcmp(argv[1], "get") && argc >= 5)
			return cmd_get(argv[3], argv[4]);
		if (!strcmp(argv[1], "hex") && argc >= 4)
			return cmd_hex(argv[3], argc >= 5 ? atoi(argv[4]) : 64);
	}
	fprintf(stderr,
		"usage: partread probe\n"
		"       partread ls <dev> <path>\n"
		"       partread get <dev> <path> <outfile>\n");
	return 2;
}
