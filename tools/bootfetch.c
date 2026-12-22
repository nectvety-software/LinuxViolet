/* bootfetch - pull a boot image over HTTP and write it to a partition.
 *
 * The native NovaLinux userspace has no wget, curl or http client, and the
 * initramfs only exposes one executable path for uploaded helpers, so
 * deploying a new boot image over SSH means shipping a single binary that
 * fetches the image itself:
 *
 *   bootfetch <url> <img-file> <device> [--reboot]
 *
 * The URL must use a dotted IPv4 address (no resolver is available).  The body
 * is written to <img-file>, then the same write/verify path as flashimg.c
 * copies it into <device> and, with --reboot, restarts into it.
 */
#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/reboot.h>
#include <sys/socket.h>
#include <sys/types.h>
#include <unistd.h>

#define CHUNK (1 << 20)

static unsigned char buf[CHUNK];
static unsigned char back[CHUNK];

static int fail(const char *what, const char *path)
{
	fprintf(stderr, "bootfetch: %s %s: %s\n", what, path, strerror(errno));
	return 1;
}

static int parse_ipv4(const char *host, struct in_addr *out)
{
	unsigned a, b, c, d;
	char tail;

	if (sscanf(host, "%u.%u.%u.%u%c", &a, &b, &c, &d, &tail) != 4)
		return -1;
	if (a > 255 || b > 255 || c > 255 || d > 255)
		return -1;
	out->s_addr = htonl((a << 24) | (b << 16) | (c << 8) | d);
	return 0;
}

/* Split http://host:port/path into its parts. */
static int parse_url(const char *url, struct in_addr *ip, unsigned short *port,
		     char *path, size_t path_len)
{
	const char *p;
	char host[64];
	const char *colon, *slash;

	if (strncmp(url, "http://", 7) != 0)
		return -1;
	p = url + 7;
	slash = strchr(p, '/');
	colon = strchr(p, ':');
	if (!slash)
		return -1;
	if (colon && colon < slash) {
		size_t n = (size_t)(colon - p);

		if (n >= sizeof(host))
			return -1;
		memcpy(host, p, n);
		host[n] = 0;
		*port = (unsigned short)atoi(colon + 1);
	} else {
		size_t n = (size_t)(slash - p);

		if (n >= sizeof(host))
			return -1;
		memcpy(host, p, n);
		host[n] = 0;
		*port = 80;
	}
	if (parse_ipv4(host, ip) < 0)
		return -1;
	snprintf(path, path_len, "%s", slash);
	return 0;
}

static int http_get(const char *url, const char *out_path, long long *written)
{
	struct in_addr ip;
	unsigned short port;
	char path[512];
	char req[768];
	char header[4096];
	long content_length = -1;
	int s;
	size_t hlen = 0;
	ssize_t n;
	FILE *out;

	if (parse_url(url, &ip, &port, path, sizeof(path)) < 0) {
		fprintf(stderr, "bootfetch: bad url %s\n", url);
		return 1;
	}

	s = socket(AF_INET, SOCK_STREAM, 0);
	if (s < 0)
		return fail("socket", url);
	{
		struct sockaddr_in sa;

		memset(&sa, 0, sizeof(sa));
		sa.sin_family = AF_INET;
		sa.sin_port = htons(port);
		sa.sin_addr = ip;
		if (connect(s, (struct sockaddr *)&sa, sizeof(sa)) < 0) {
			close(s);
			return fail("connect", url);
		}
	}

	n = snprintf(req, sizeof(req),
		     "GET %s HTTP/1.0\r\nHost: %s\r\nConnection: close\r\n\r\n",
		     path, url);
	if (write(s, req, (size_t)n) != n) {
		close(s);
		return fail("send", url);
	}

	/* Headers first: wait for the blank line, keep anything after it. */
	while (hlen < sizeof(header) - 1) {
		n = read(s, header + hlen, sizeof(header) - 1 - hlen);
		if (n <= 0) {
			close(s);
			fprintf(stderr, "bootfetch: short header from %s\n", url);
			return 1;
		}
		hlen += (size_t)n;
		header[hlen] = 0;
		if (strstr(header, "\r\n\r\n"))
			break;
	}
	if (strncmp(header, "HTTP/1.", 7) != 0 || !strstr(header, " 200")) {
		close(s);
		fprintf(stderr, "bootfetch: %s did not answer 200\n", url);
		return 1;
	}
	{
		char *cl = strcasestr(header, "content-length:");

		if (cl)
			content_length = atol(cl + 15);
	}
	if (content_length <= 0) {
		close(s);
		fprintf(stderr, "bootfetch: %s sent no content length\n", url);
		return 1;
	}

	out = fopen(out_path, "wb");
	if (!out) {
		close(s);
		return fail("open", out_path);
	}
	{
		char *body = strstr(header, "\r\n\r\n");
		size_t off = (size_t)(body + 4 - header);
		size_t have = hlen - off;
		long long total = 0;

		if (have) {
			size_t want = have;

			if (want > (size_t)content_length)
				want = (size_t)content_length;
			if (fwrite(header + off, 1, want, out) != want) {
				fclose(out);
				close(s);
				return fail("write", out_path);
			}
			total += (long long)want;
		}
		while (total < content_length) {
			size_t want = sizeof(buf);

			if ((long long)want > content_length - total)
				want = (size_t)(content_length - total);
			n = read(s, buf, want);
			if (n <= 0)
				break;
			if (fwrite(buf, 1, (size_t)n, out) != (size_t)n) {
				fclose(out);
				close(s);
				return fail("write", out_path);
			}
			total += n;
		}
		close(s);
		if (fflush(out) != 0) {
			fclose(out);
			return fail("flush", out_path);
		}
		if (fsync(fileno(out)) != 0) {
			fclose(out);
			return fail("fsync", out_path);
		}
		fclose(out);
		if (total != (long long)content_length) {
			fprintf(stderr, "bootfetch: %s: got %lld of %ld bytes\n",
				url, total, content_length);
			return 1;
		}
		*written = total;
	}
	return 0;
}

static int flash(const char *img, const char *dev, int reboot_after)
{
	int fi, fd;
	ssize_t n;
	long long total = 0;

	fi = open(img, O_RDONLY);
	if (fi < 0)
		return fail("open", img);
	{
		off_t end = lseek(fi, 0, SEEK_END);

		if (end < (16 << 20) || end > (64 << 20)) {
			fprintf(stderr,
				"bootfetch: %s is %lld bytes, refusing to flash\n",
				img, (long long)end);
			close(fi);
			return 1;
		}
		if (lseek(fi, 0, SEEK_SET) < 0)
			return fail("seek", img);
	}
	fd = open(dev, O_RDWR);
	if (fd < 0) {
		close(fi);
		return fail("open", dev);
	}
	while ((n = read(fi, buf, sizeof(buf))) > 0) {
		ssize_t off = 0;

		while (off < n) {
			ssize_t w = write(fd, buf + off, (size_t)(n - off));

			if (w <= 0)
				return fail("write", dev);
			off += w;
		}
		total += n;
	}
	if (n < 0)
		return fail("read", img);
	if (fsync(fd) != 0)
		return fail("fsync", dev);
	if (lseek(fi, 0, SEEK_SET) < 0 || lseek(fd, 0, SEEK_SET) < 0)
		return fail("seek", dev);
	while ((n = read(fi, buf, sizeof(buf))) > 0) {
		ssize_t off = 0;

		while (off < n) {
			ssize_t r = read(fd, back + off, (size_t)(n - off));

			if (r <= 0)
				return fail("verify read", dev);
			off += r;
		}
		if (memcmp(buf, back, (size_t)n) != 0) {
			fprintf(stderr, "bootfetch: verify mismatch at %lld\n",
				total);
			return 1;
		}
	}
	printf("VERIFIED: %s (%s) written and read back byte for byte, "
	       "%lld bytes\n", dev, img, total);
	close(fi);
	close(fd);
	if (reboot_after) {
		sync();
		printf("bootfetch: rebooting\n");
		fflush(stdout);
		reboot(RB_AUTOBOOT);
	}
	return 0;
}

int main(int argc, char **argv)
{
	int reboot_after = 0;
	long long written = 0;
	int flash_only = 0;
	int base = 1;

	if (argc >= 5 && !strcmp(argv[4], "--reboot"))
		reboot_after = 1;
	if (argc >= 2 && !strcmp(argv[1], "--flash")) {
		flash_only = 1;
		base = 2;
	}
	if (argc < base + 2) {
		fprintf(stderr,
			"usage: bootfetch <url> <img-file> <device> [--reboot]\n"
		       "       bootfetch --flash <img-file> <device> [--reboot]\n");
		return 2;
	}
	if (flash_only)
		return flash(argv[base], argv[base + 1], reboot_after);
	if (http_get(argv[1], argv[2], &written))
		return 1;
	printf("bootfetch: fetched %lld bytes from %s into %s\n", written,
	       argv[1], argv[2]);
	fflush(stdout);
	return 0;
}
