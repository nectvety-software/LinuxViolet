/* nvkill - stop processes by name on the native userspace (no killall/pkill). */
#include <dirent.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

int main(int argc, char **argv)
{
	DIR *d;
	struct dirent *e;
	int killed = 0;

	if (argc < 2) {
		fprintf(stderr, "usage: nvkill <name>...\n");
		return 2;
	}
	d = opendir("/proc");
	if (!d) {
		perror("open /proc");
		return 1;
	}
	while ((e = readdir(d)) != NULL) {
		char path[64], comm[64];
		FILE *f;
		int pid;
		int i;

		if (e->d_name[0] < '0' || e->d_name[0] > '9')
			continue;
		pid = atoi(e->d_name);
		if (pid <= 1)
			continue;
		snprintf(path, sizeof(path), "/proc/%d/comm", pid);
		f = fopen(path, "r");
		if (!f)
			continue;
		if (!fgets(comm, sizeof(comm), f)) {
			fclose(f);
			continue;
		}
		fclose(f);
		comm[strcspn(comm, "\n")] = 0;
		for (i = 1; i < argc; i++) {
			if (strcmp(comm, argv[i]) != 0)
				continue;
			if (kill(pid, SIGTERM) == 0) {
				printf("nvkill: %s (%d) terminated\n", comm, pid);
				killed++;
			}
		}
	}
	closedir(d);
	return killed ? 0 : 1;
}
