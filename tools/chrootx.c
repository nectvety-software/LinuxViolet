/* chrootx - run a program inside a chroot without /usr/sbin/chroot.
 *
 * The NovaLinux initramfs has neither chroot(1) nor mkdir(1), but the Firefox
 * UI build has to run the clang inside /opt/geckoroot.  This helper does the
 * minimal chroot(2) + optional mkdir -p + execv(2) so the build script keeps
 * working on the device:
 *
 *   chrootx -m <root> <dir>[:<dir>...] <program> [args...]
 *   chrootx    <root> <program> [args...]
 */
#include <errno.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

static int mkdir_p(const char *path)
{
	char buf[512];
	size_t n = strlen(path);
	size_t i;

	if (n == 0 || n >= sizeof(buf))
		return -1;
	memcpy(buf, path, n + 1);
	for (i = 1; i <= n; i++) {
		if (buf[i] != '/' && buf[i] != 0)
			continue;
		buf[i] = 0;
		if (mkdir(buf, 0755) != 0 && errno != EEXIST)
			return -1;
		if (path[i] == 0)
			break;
		buf[i] = '/';
	}
	return 0;
}

int main(int argc, char **argv)
{
	int mkd = 0, i = 1;

	if (argc > 1 && strcmp(argv[1], "-m") == 0) {
		mkd = 1;
		i = 2;
	}
	if (argc < i + 2) {
		fprintf(stderr,
			"usage: chrootx [-m] <root> [dirs] <program> [args...]\n");
		return 2;
	}
	if (chroot(argv[i]) != 0 || chdir("/") != 0) {
		fprintf(stderr, "chrootx: chroot %s: %s\n", argv[i],
			strerror(errno));
		return 1;
	}
	i++;
	if (mkd) {
		char dirs[512];
		char *p, *save = NULL;

		snprintf(dirs, sizeof(dirs), "%s", argv[i]);
		for (p = strtok_r(dirs, ":", &save); p;
		     p = strtok_r(NULL, ":", &save)) {
			if (mkdir_p(p) != 0) {
				fprintf(stderr, "chrootx: mkdir %s: %s\n", p,
					strerror(errno));
				return 1;
			}
		}
		i++;
	}
	execv(argv[i], &argv[i]);
	fprintf(stderr, "chrootx: exec %s: %s\n", argv[i], strerror(errno));
	return 1;
}
