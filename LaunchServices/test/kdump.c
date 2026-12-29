/* SPDX-License-Identifier: BSD-2-Clause */
/* the value of every exported constant named in the file argv[1], from CoreServices or from the library argv[2] */
#include <CoreFoundation/CoreFoundation.h>
#include <dlfcn.h>
#include <stdio.h>
int main(int argc, char **argv)
{
	void *h = dlopen("/System/Library/Frameworks/CoreServices.framework/CoreServices", RTLD_NOW);
	if (argc > 2) h = dlopen(argv[2], RTLD_NOW | RTLD_LOCAL);
	if (!h) { fprintf(stderr, "%s\n", dlerror()); return 1; }
	FILE *f = fopen(argv[1], "r");
	char n[300];
	while (fscanf(f, "%299s", n) == 1) {
		void **p = dlsym(h, n);
		if (!p) { printf("%s -\n", n); continue; }
		void *v = *p;
		Dl_info i;
		if (v && (uintptr_t)v > 0x100000000ull && dladdr(v, &i)) {
			CFTypeID t = CFGetTypeID(v);
			if (t == CFStringGetTypeID()) {
				char b[600];
				CFStringGetCString(v, b, sizeof b, kCFStringEncodingUTF8);
				printf("%s s %s\n", n, b);
			} else {
				CFStringRef d = CFCopyDescription(v);
				char b[600] = "";
				CFStringGetCString(d, b, sizeof b, kCFStringEncodingUTF8);
				printf("%s o %lu %s\n", n, t, b);
			}
		} else
			printf("%s n %llx\n", n, (unsigned long long)(uintptr_t)v);
	}
	return 0;
}
