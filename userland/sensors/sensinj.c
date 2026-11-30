/* sensinj KIND A B C D: one kern.sweet_sensor record (kernel 0330), for tests without sensord */
#include <stdio.h>
#include <stdlib.h>
#include <stdint.h>
#include <sys/sysctl.h>
int main(int argc, char **argv) {
	if (argc == 1) {        /* read only: the services' counters */
		char b[1024]; size_t n = sizeof b - 1;
		if (sysctlbyname("kern.sweet_sensor", b, &n, NULL, 0) != 0) { perror("kern.sweet_sensor"); return 1; }
		b[n] = 0; printf("%s\n", b); return 0;
	}
	if (argc != 6) { fprintf(stderr, "usage: sensinj [KIND A B C D]\n"); return 2; }
	int32_t rec[5];
	for (int i = 0; i < 5; i++) rec[i] = (int32_t)strtol(argv[i + 1], NULL, 0);
	if (sysctlbyname("kern.sweet_sensor", NULL, NULL, rec, sizeof rec) != 0) { perror("kern.sweet_sensor"); return 1; }
	char buf[1024]; size_t l = sizeof buf - 1;
	if (sysctlbyname("kern.sweet_sensor", buf, &l, NULL, 0) == 0) { buf[l] = 0; printf("%s\n", buf); }
	return 0;
}
