#define _XOPEN_SOURCE 700
#include <ftw.h>
#include <openssl/evp.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

struct entry {
    char *path;
    char hash[41];          
};

static struct entry *files = NULL;
static size_t count = 0, cap = 0;


static int sha1_file(const char *path, char out[41])
{
    FILE *f = fopen(path, "rb");
    if (!f) return -1;

    EVP_MD_CTX *ctx = EVP_MD_CTX_new();
    EVP_DigestInit_ex(ctx, EVP_sha1(), NULL);

    unsigned char buf[65536];
    size_t n;
    while ((n = fread(buf, 1, sizeof buf, f)) > 0)
        EVP_DigestUpdate(ctx, buf, n);
    int err = ferror(f);
    fclose(f);

    unsigned char md[EVP_MAX_MD_SIZE];
    unsigned int len = 0;
    EVP_DigestFinal_ex(ctx, md, &len);
    EVP_MD_CTX_free(ctx);
    if (err) return -1;

    for (unsigned int i = 0; i < len; i++)
        sprintf(out + 2 * i, "%02x", md[i]);
    return 0;
}


static int visit(const char *path, const struct stat *st, int type, struct FTW *ftw)
{
    (void)st; (void)ftw;
    if (type != FTW_F) return 0;                    

    struct stat ls;
    if (lstat(path, &ls) != 0 || !S_ISREG(ls.st_mode)) return 0;

    if (count == cap) {
        cap = cap ? cap * 2 : 64;
        struct entry *p = (struct entry *)realloc(files, cap * sizeof *files);
        if (!p) { perror("realloc"); exit(3); }
        files = p;
    }
    if (sha1_file(path, files[count].hash) != 0) {
        fprintf(stderr, "Не прочитать: %s\n", path);
        return 0;
    }
    files[count].path = strdup(path);
    count++;
    return 0;
}


static int cmp(const void *a, const void *b)
{
    const struct entry *x = (const struct entry *)a, *y = (const struct entry *)b;
    int r = strcmp(x->hash, y->hash);
    return r ? r : strcmp(x->path, y->path);
}


static int replace_with_link(const char *keep, const char *dup)
{
    char tmp[4096];
    if (snprintf(tmp, sizeof tmp, "%s.dedup_tmp", dup) >= (int)sizeof tmp) return -1;

    if (link(keep, tmp) != 0) {
        perror(dup);
        return -1;
    }
    if (rename(tmp, dup) != 0) {        
        perror(dup);
        unlink(tmp);
        return -1;
    }
    return 0;
}

int main(int argc, char *argv[])
{
    if (argc != 2) {
        fprintf(stderr, "Использование: %s <каталог>\n", argv[0]);
        return 1;
    }
    struct stat st;
    if (stat(argv[1], &st) != 0 || !S_ISDIR(st.st_mode)) {
        fprintf(stderr, "Не каталог: %s\n", argv[1]);
        return 2;
    }

    
    if (nftw(argv[1], visit, 32, FTW_PHYS) != 0) {
        perror("nftw");
        return 3;
    }
    printf("Файлов найдено: %zu\n", count);

    
    qsort(files, count, sizeof *files, cmp);

    int linked = 0;
    for (size_t i = 0; i < count; ) {
        size_t j = i + 1;
        while (j < count && strcmp(files[j].hash, files[i].hash) == 0) j++;

        if (j - i > 1) {
            const char *keep = files[i].path;
            struct stat ks;
            stat(keep, &ks);
            printf("%s  оставлен: %s\n", files[i].hash, keep);

            for (size_t k = i + 1; k < j; k++) {
                struct stat ds;
                if (stat(files[k].path, &ds) == 0 &&
                    ds.st_dev == ks.st_dev && ds.st_ino == ks.st_ino)
                    continue;                      
                if (replace_with_link(keep, files[k].path) == 0) {
                    printf("  ссылка:   %s\n", files[k].path);
                    linked++;
                }
            }
        }
        i = j;
    }
    printf("Заменено жёсткими ссылками: %d\n", linked);

    for (size_t i = 0; i < count; i++) free(files[i].path);
    free(files);
    return 0;
}