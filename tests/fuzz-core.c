/* A small mutation fuzzer for the core, for sanitizer builds (make fuzz):
 * mutates the example themes at random and loads the result. Any crash or
 * sanitizer report is a bug; the themes the greeter reads come from users. */
#include "../lib/core/core.h"

#include <dirent.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static const char *pieces[] = {
    "{", "}", "(", ")", "[", "]", ";", "\"", "\\", "/*", "*/", "//", "#", "#fff", "%", "=", ",",
    "mix(", "lighten(", "rgb(", "extends \"stack-dark\";", "extends \"x\";", "primary {",
    "derived {", "background {", "image \"~/x\";", "1e999", "-0", "9pt", "\xc3\xa9", "\xff",
    "\0", "\n", " ", "text-dim", "accent", "a = a;", "b = mix(b, b, 1);",
};

int main(int argc, char **argv)
{
    long rounds = argc > 1 ? atol(argv[1]) : 100000;
    char *seeds[64];
    size_t lens[64];
    int n = 0;
    DIR *d = opendir("examples");
    struct dirent *e;
    while (d && (e = readdir(d)) && n < 64) {
        if (!strstr(e->d_name, ".stack-theme"))
            continue;
        char path[512];
        snprintf(path, sizeof path, "examples/%s", e->d_name);
        FILE *f = fopen(path, "rb");
        seeds[n] = calloc(1, 65536);
        lens[n] = fread(seeds[n], 1, 65535, f);
        fclose(f);
        n++;
    }
    if (d)
        closedir(d);
    srand(argc > 2 ? atoi(argv[2]) : 1);
    char *buf = malloc(1 << 20);
    for (long r = 0; r < rounds; r++) {
        int s = rand() % n;
        size_t len = lens[s];
        memcpy(buf, seeds[s], len);
        int muts = 1 + rand() % 8;
        for (int m = 0; m < muts; m++) {
            size_t at = len ? (size_t)rand() % len : 0;
            switch (rand() % 4) {
            case 0:     /* flip a byte */
                if (len) buf[at] = (char)rand();
                break;
            case 1:     /* delete a run */
                if (len) {
                    size_t k = (size_t)rand() % 16;
                    if (at + k > len) k = len - at;
                    memmove(buf + at, buf + at + k, len - at - k);
                    len -= k;
                }
                break;
            default: {  /* insert a piece */
                const char *p = pieces[rand() % (sizeof pieces / sizeof *pieces)];
                size_t k = *p ? strlen(p) : 1;
                if (len + k < 60000) {
                    memmove(buf + at + k, buf + at, len - at);
                    memcpy(buf + at, p, k);
                    len += k;
                }
            }
            }
        }
        buf[len] = 0;
        StResult *res = st_load_text(buf, len, NULL, NULL);
        st_result_free(res);
    }
    free(buf);
    for (int i = 0; i < n; i++)
        free(seeds[i]);
    printf("fuzz-core: %ld rounds, no crash\n", rounds);
    return 0;
}
