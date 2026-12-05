// PPE3 stores complete fixed-function state and shader keys. The installed
// profile's seed is immutable. Only the app's own learned file is appended to.
#include <fcntl.h>
#include <sys/stat.h>

static const uint32_t recipe_header[2] = {PIPE_MAGIC, PIPE_RECORD_SIZE};
enum { RECIPE_FILE_OK, RECIPE_FILE_BAD, RECIPE_FILE_IO };

static int read_recipe_file(FILE *file, size_t limit, pkey **keys, size_t *count, int *partial) {
    uint32_t header[2];
    if (fread(header, 1, sizeof header, file) != sizeof header)
        return ferror(file) ? RECIPE_FILE_IO : RECIPE_FILE_BAD;
    if (memcmp(header, recipe_header, sizeof header)) return RECIPE_FILE_BAD;
    if (fseek(file, 0, SEEK_END)) return RECIPE_FILE_IO;
    long end = ftell(file);
    if (end < (long)sizeof header || fseek(file, sizeof header, SEEK_SET)) return RECIPE_FILE_IO;
    size_t bytes = (size_t)end - sizeof header, n = bytes / PIPE_RECORD_SIZE;
    if (n > limit || n > SIZE_MAX / sizeof(pkey)) return RECIPE_FILE_BAD;
    pkey *records = n ? calloc(n, sizeof *records) : NULL;
    if (n && !records) return RECIPE_FILE_IO;
    for (size_t i = 0; i < n; i++)
        if (fread(&records[i], 1, PIPE_RECORD_SIZE, file) != PIPE_RECORD_SIZE) {
            free(records);
            return RECIPE_FILE_IO;
        }
    *keys = records;
    *count = n;
    *partial = bytes % PIPE_RECORD_SIZE != 0;
    return RECIPE_FILE_OK;
}

static size_t unique_recipes(nvn_hmap *seen, pkey *out, const pkey *keys, size_t count) {
    size_t used = 0;
    for (size_t i = 0; i < count; i++) {
        if (nvn_hm_get(seen, keys + i)) continue;
        nvn_hm_put(seen, keys + i, (void *)1);
        out[used++] = keys[i];
    }
    return used;
}

static int write_recipe_file(FILE *file, const pkey *keys, size_t count) {
    if (fwrite(recipe_header, sizeof recipe_header, 1, file) != 1) return 0;
    for (size_t i = 0; i < count; i++)
        if (fwrite(&keys[i], PIPE_RECORD_SIZE, 1, file) != 1) return 0;
    return 1;
}

static FILE *open_learned_recipes(const char *path, pkey **keys, size_t *count) {
    mode_t mode = 0666;   // regular app data file, filtered by the process umask at creation
    FILE *file = fopen(path, "rb");
    if (file) {
        struct stat existing;
        if (fstat(fileno(file), &existing) != 0) { fclose(file); return NULL; }
        mode = existing.st_mode & 0777;
        int partial = 0;
        int status = read_recipe_file(file, SIZE_MAX / sizeof(pkey), keys, count, &partial);
        fclose(file);
        if (status == RECIPE_FILE_IO) return NULL;  // keep the original file on a short read or allocation failure
        if (status == RECIPE_FILE_OK) {
            nvn_hmap seen = {.klen = sizeof(pkey)};
            size_t n = *count;
            *count = unique_recipes(&seen, *keys, *keys, n);
            free(seen.keys);
            free(seen.vals);
            if (!partial && n == *count) return fopen(path, "ab");
        }
    } else if (errno != ENOENT) {
        return NULL;
    }

    // Recover duplicates, torn trailing writes or an old ABI atomically before
    // further appends. On a full disk the existing valid records survive.
    // O_EXCL owns the temporary name while allowing external Android app data
    // to inherit its usual group permissions. mkstemp forces mode 0600.
    char tmp[1100];
    int fd = -1;
    for (unsigned i = 0; i < 128; i++) {
        if (snprintf(tmp, sizeof tmp, "%s.tmp.%ld.%u", path, (long)getpid(), i) >= (int)sizeof tmp) return NULL;
        fd = open(tmp, O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, mode);
        if (fd >= 0 || errno != EEXIST) break;
    }
    if (fd < 0) return NULL;
    file = fdopen(fd, "wb");
    if (file) {
        if (write_recipe_file(file, *keys, *count) && !fflush(file) && !rename(tmp, path)) return file;
        fclose(file);
    } else {
        close(fd);
    }
    unlink(tmp);
    return NULL;
}

static int seed_digest_matches(const pkey *keys, size_t n, const char *expected) {
    CC_SHA256_CTX ctx;
    unsigned char digest[CC_SHA256_DIGEST_LENGTH];
    CC_SHA256_Init(&ctx);
    CC_SHA256_Update(&ctx, recipe_header, sizeof recipe_header);
    for (size_t i = 0; i < n; i++) CC_SHA256_Update(&ctx, &keys[i], PIPE_RECORD_SIZE);
    CC_SHA256_Final(digest, &ctx);
    static const char hex[] = "0123456789abcdef";
    if (!expected || strlen(expected) != 2 * sizeof digest) return 0;
    for (size_t i = 0; i < sizeof digest; i++)
        if (expected[2 * i] != hex[digest[i] >> 4] || expected[2 * i + 1] != hex[digest[i] & 15]) return 0;
    return 1;
}

static size_t prepend_profile_recipes(pkey **learned, size_t *count) {
    const char *path = getenv("DM_VK_PIPE_SEED");
    if (!path || !*path) return 0;
    const char *build = getenv("DM_VK_PIPE_SEED_BUILD");
    if (!build || strlen(build) != 32 || strcmp(build, dm_main_build())) {
        VKLOG("prewarm: ignoring profile recipes for a different main build");
        return 0;
    }
    FILE *file = fopen(path, "rb");
    if (!file) { VKLOG("prewarm: cannot open profile recipes at %s", path); return 0; }
    pkey *seed = NULL;
    size_t n = 0;
    int partial = 0;
    int status = read_recipe_file(file, 256, &seed, &n, &partial);
    fclose(file);
    if (status != RECIPE_FILE_OK || !n || partial ||
        !seed_digest_matches(seed, n, getenv("DM_VK_PIPE_SEED_SHA256"))) {
        VKLOG("prewarm: ignoring incomplete or incompatible profile recipes at %s", path);
        free(seed);
        return 0;
    }
    pkey *merged = n <= SIZE_MAX / sizeof(pkey) - *count ? malloc((n + *count) * sizeof(pkey)) : NULL;
    if (!merged) { free(seed); return 0; }
    nvn_hmap seen = {.klen = sizeof(pkey)};
    size_t priority = unique_recipes(&seen, merged, seed, n);
    size_t used = priority;
    // The learned set was already compacted when it was opened.
    for (size_t i = 0; i < *count; i++)
        if (!nvn_hm_get(&seen, *learned + i)) merged[used++] = (*learned)[i];
    free(seen.keys);
    free(seen.vals);
    free(seed);
    free(*learned);
    *learned = merged;
    *count = used;
    return priority;
}
