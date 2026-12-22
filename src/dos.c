/* SPDX-FileCopyrightText: Ingo Ruhnke <grumbel@gmail.com> */
#define _GNU_SOURCE
#include "dos.h"
#include "clock.h"
#include <ctype.h>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <fnmatch.h>
#include <linux/openat2.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <time.h>
#include <unistd.h>

bool dos_init(Dos *d, const char *path, const char *saves)
{
    d->root = open(path, O_DIRECTORY | O_RDONLY);
    if (d->root < 0)
        return false;
    int fd = openat(d->root, "game.gld", O_RDONLY | O_NOFOLLOW);
    if (fd < 0)
        return false;
    struct stat s;
    if (fstat(fd, &s) < 0 || s.st_size < 17 * 2048) {
        close(fd);
        return false;
    }
    d->cd_size = s.st_size;
    d->cd = mmap(NULL, d->cd_size, PROT_READ, MAP_PRIVATE, fd, 0);
    close(fd);
    if (d->cd == MAP_FAILED || memcmp(d->cd + 32768, "\1CD001", 6))
        return false;
    const uint8_t *volume = d->cd + 32768;
    uint32_t sectors = word(volume + 80) | (uint32_t)word(volume + 82) << 16;
    if (word(volume + 128) != 2048 || memcmp(volume + 40, "FALCONGOLD", 10) ||
        (uint64_t)sectors * 2048 > d->cd_size)
        return false;
    int parent = saves ? AT_FDCWD : d->root;
    if (!saves)
        saves = "falcon-saves";
    if (mkdirat(parent, saves, 0700) < 0 && errno != EEXIST)
        return false;
    d->save = openat(parent, saves, O_DIRECTORY | O_RDONLY | O_NOFOLLOW);
    if (d->save < 0)
        return false;
    d->blocks[PSP] = END_SEG - PSP;
    d->dta = addr(PSP, 0x80);
    return true;
}

static void end_search(Dos *d)
{
    free(d->found);
    d->found = NULL;
    d->found_count = d->found_next = 0;
}

void dos_close(Dos *d)
{
    end_search(d);
    for (int i = 5; i < HANDLES; i++)
        if (d->file[i])
            fclose(d->file[i]);
    if (d->cd && d->cd != MAP_FAILED)
        munmap(d->cd, d->cd_size);
    if (d->root >= 0)
        close(d->root);
    if (d->save >= 0)
        close(d->save);
}

static uint32_t dword(const uint8_t *p)
{
    return word(p) | ((uint32_t)word(p + 2) << 16);
}

/* Follow ISO 9660 directory records without mounting the disc on Linux. */
static FILE *cd_open(Dos *d, char *path)
{
    const uint8_t *rec = d->cd + 32768 + 156;
    for (;;) {
        uint64_t start = (uint64_t)dword(rec + 2) * 2048;
        uint32_t len = dword(rec + 10);
        if (start + len > d->cd_size)
            return NULL;
        uint8_t *p = d->cd + start;
        if (!path)
            return (rec[25] & 2) ? NULL : fmemopen(p, len, "rb");
        if (!(rec[25] & 2))
            return NULL;
        char *name = strsep(&path, "/");
        rec = NULL;
        for (size_t off = 0; off < len;) {
            const uint8_t *e = p + off;
            if (!*e) {
                off = (off / 2048 + 1) * 2048;
                continue;
            }
            if (*e < 34 || off + *e > len || 33 + e[32] > *e)
                return NULL;
            size_t n = e[32];
            if (n >= 2 && e[33 + n - 2] == ';')
                n -= 2;
            if (n && e[33 + n - 1] == '.')
                n--;
            if (strlen(name) == n && !strncasecmp((const char *)e + 33, name, n)) {
                rec = e;
                break;
            }
            off += *e;
        }
        if (!rec)
            return NULL;
    }
}

static bool parse_path(const uint8_t *p, size_t remaining, char *name, bool *cd)
{
    if (remaining < 2 || !memchr(p, 0, remaining < 128 ? remaining : 128))
        return false;
    *cd = false;
    if (p[1] == ':') {
        if (toupper(*p) == 'D')
            *cd = true;
        else if (toupper(*p) != 'C')
            return false;
        p += 2;
    }
    while (*p == '\\' || *p == '/')
        p++;
    for (int i = 0; i < 128; i++, p++) {
        int c = toupper(*p);
        if (c == '\\')
            c = '/';
        if (c == '.' && (!i || name[i - 1] == '/'))
            return false;
        if (c && !isalnum(c) && !strchr("_-.$/?!*~", c))
            return false;
        name[i] = c;
        if (!c)
            return i > 0;
    }
    return false;
}

/* DOS requests cannot follow symbolic links or escape either root. */
static int open_file(int root, const char *name, int flags)
{
    struct open_how how = {.flags = flags | O_CLOEXEC,
                           .mode = (flags & O_CREAT) ? 0600 : 0,
                           .resolve = RESOLVE_BENEATH | RESOLVE_NO_SYMLINKS};
    return syscall(SYS_openat2, root, name, &how, sizeof how);
}

bool dos_exists(const Dos *d, const char *name)
{
    int fd = open_file(d->save, name, O_RDONLY);
    if (fd < 0)
        fd = open_file(d->root, name, O_RDONLY);
    if (fd < 0)
        return false;
    close(fd);
    return true;
}

static FILE *game_open(Dos *d, char *name, bool cd, bool create, bool writable, int handle)
{
    d->copy_on_write[handle][0] = 0;
    d->writable[handle] = create || writable;
    if (cd)
        return (create || writable) ? NULL : cd_open(d, name);
    int flags = create ? O_CREAT | O_TRUNC | O_RDWR : writable ? O_RDWR : O_RDONLY;
    int fd = open_file(d->save, name, flags);
    if (fd < 0 && errno == ENOENT && !create) {
        fd = open_file(d->root, name, O_RDONLY);
        if (fd >= 0 && writable)
            strcpy(d->copy_on_write[handle], name);
        writable = false;
    }
    if (fd < 0)
        return NULL;
    FILE *f = fdopen(fd, (create || writable) ? "r+b" : "rb");
    if (!f)
        close(fd);
    return f;
}

/* Falcon opens even terrain and cockpit assets for read/write. Only
   promote a base file to the save directory on its first actual write.
   Falcon's writable files live at the drive root. */
static bool promote(Dos *d, unsigned handle)
{
    char *name = d->copy_on_write[handle];
    if (!*name)
        return true;
    if (strchr(name, '/'))
        return false;
    FILE *source = d->file[handle];
    long pos = ftell(source);
    if (pos < 0)
        return false;
    int fd = open_file(d->save, name, O_CREAT | O_EXCL | O_RDWR);
    if (fd < 0)
        return false;
    FILE *target = fdopen(fd, "w+b");
    if (!target) {
        close(fd);
        unlinkat(d->save, name, 0);
        return false;
    }
    rewind(source);
    uint8_t bytes[16384];
    size_t n;
    while ((n = fread(bytes, 1, sizeof bytes, source)) != 0)
        if (fwrite(bytes, 1, n, target) != n)
            break;
    if (n || ferror(source) || fseek(target, pos, SEEK_SET)) {
        fclose(target);
        unlinkat(d->save, name, 0);
        fseek(source, pos, SEEK_SET);
        return false;
    }
    fclose(source);
    d->file[handle] = target;
    *name = 0;
    return true;
}

static void fail(Regs *r, int error)
{
    r->flags |= 1;
    r->ax = error;
}

static int compare_names(const void *a, const void *b)
{
    int order = strcasecmp(a, b);
    return order ? order : strcmp(a, b);
}

/* The game lists files in the order DOS returns them. Linux directories
   have no useful order, so sort the names of both roots like DOSBox. */
static bool find_first(Dos *d, const char *pattern)
{
    end_search(d);
    if (!strcmp(pattern, "*.*"))
        pattern = "*";
    const int roots[] = {d->save, d->root};
    for (int i = 0; i < 2; i++) {
        int fd = openat(roots[i], ".", O_RDONLY | O_DIRECTORY | O_CLOEXEC);
        DIR *dir = fd < 0 ? NULL : fdopendir(fd);
        if (!dir) {
            if (fd >= 0)
                close(fd);
            continue;
        }
        struct dirent *e;
        while ((e = readdir(dir))) {
            char *n = e->d_name;
            struct stat st;
            if (n[0] == '.' || strlen(n) > 12 || fnmatch(pattern, n, FNM_CASEFOLD))
                continue;
            // Saved files replace those of the game.
            if (i && !fstatat(d->save, n, &st, AT_SYMLINK_NOFOLLOW))
                continue;
            void *found = realloc(d->found, (d->found_count + 1) * sizeof *d->found);
            if (!found) {
                closedir(dir);
                end_search(d);
                return false;
            }
            d->found = found;
            strcpy(d->found[d->found_count++], n);
        }
        closedir(dir);
    }
    if (d->found_count)
        qsort(d->found, d->found_count, sizeof *d->found, compare_names);
    return true;
}

static void find_next(Dos *d, uint8_t *mem, Regs *r)
{
    while (d->found_next < d->found_count) {
        const char *n = d->found[d->found_next++];
        struct stat st;
        if (fstatat(d->save, n, &st, AT_SYMLINK_NOFOLLOW) &&
            fstatat(d->root, n, &st, AT_SYMLINK_NOFOLLOW))
            continue;
        if (!S_ISREG(st.st_mode))
            continue;
        if (d->dta + 43 > RAM) {
            fail(r, 5);
            return;
        }
        uint8_t *out = mem + d->dta;
        memset(out, 0, 43);
        out[21] = 0x20;
        put(out + 26, st.st_size);
        put(out + 28, st.st_size >> 16);
        strcpy((char *)out + 30, n);
        r->ax = 0;
        return;
    }
    end_search(d);
    fail(r, 18);
}

static void allocate(Dos *d, Regs *r, bool resize)
{
    if (resize && (r->es >= END_SEG || !d->blocks[r->es])) {
        fail(r, 9);
        return;
    }
    unsigned largest = 0;
    for (unsigned i = PSP; i < END_SEG;) {
        if (!resize && d->blocks[i]) {
            i += d->blocks[i];
            continue;
        }
        if (resize && i != r->es) {
            i++;
            continue;
        }
        unsigned end = i + (resize ? d->blocks[i] : 0);
        while (end < END_SEG && !d->blocks[end])
            end++;
        if (end - i >= r->bx && r->bx) {
            d->blocks[i] = r->bx;
            if (!resize)
                r->ax = i;
            return;
        }
        if (end - i > largest)
            largest = end - i;
        if (resize)
            break;
        i = end;
    }
    r->bx = largest;
    fail(r, 8);
}

bool dos_int(Dos *d, uc_engine *cpu, uint8_t *mem, Regs *r)
{
    uint8_t fn = r->ax >> 8, al = r->ax;
    unsigned ptr = addr(r->ds, r->dx);
    uint8_t *p = mem + ptr;
    char name[128];
    bool cd;
    FILE *f = r->bx < HANDLES ? d->file[r->bx] : NULL;
    d->opened[0] = 0;
    r->flags &= ~1u;
    switch (fn) {
    case 2:
        putchar(r->dx & 255);
        break;
    case 9:
        for (; p < mem + RAM && *p != '$'; p++)
            putchar(*p);
        fflush(stdout);
        break;
    case 0x0e:
        r->ax = 0x0e04;
        break;
    case 0x19:
        r->ax = 0x1902;
        break;
    case 0x1a:
        d->dta = ptr;
        break;
    case 0x25:
        put(mem + 4 * al, r->dx);
        put(mem + 4 * al + 2, r->ds);
        break;
    case 0x2a:
    case 0x2c: {
        // Noon, 1 January 1992 UTC, for reproducible replays.
        time_t t = clock_virtual ? 694267200 + (time_t)(clock_ms() / 1000) : time(NULL);
        struct tm tm;
        localtime_r(&t, &tm);
        if (fn == 0x2a) {
            r->cx = tm.tm_year + 1900;
            r->dx = ((tm.tm_mon + 1) << 8) | tm.tm_mday;
            r->ax = tm.tm_wday;
        } else {
            r->cx = tm.tm_hour << 8 | tm.tm_min;
            r->dx = tm.tm_sec << 8;
        }
        break;
    }
    case 0x2f:
        r->es = d->dta >> 4;
        r->bx = d->dta & 15;
        break;
    case 0x30:
        r->ax = 0x1606;
        r->bx = 0xff00;
        r->cx = 0;
        break;
    case 0x33:
        r->dx = 0;
        break;
    case 0x35:
        r->bx = word(mem + 4 * al);
        r->es = word(mem + 4 * al + 2);
        break;
    case 0x36:
        r->ax = 8;
        r->bx = 32000;
        r->cx = 512;
        r->dx = 64000;
        break;
    case 0x3c:
    case 0x3d:
    case 0x41:
    case 0x43:
    case 0x4e: {
        if (!parse_path(p, RAM - ptr, name, &cd)) {
            fail(r, 3);
            break;
        }
        if (d->trace)
            fprintf(stderr, "  %02x %c:%s\n", fn, cd ? 'D' : 'C', name);
        if (fn == 0x3d && !cd && !strcmp(name, "EMMXXXX0")) {
            r->ax = EMM_DEVICE;
            break;
        }
        if (fn == 0x41) {
            if (cd || strchr(name, '/') || unlinkat(d->save, name, 0))
                fail(r, 2);
            break;
        }
        if (fn == 0x4e && !cd) {
            if (!find_first(d, name)) {
                fail(r, 8);
                break;
            }
            find_next(d, mem, r);
            break;
        }
        int i = 5;
        while (i < HANDLES && d->file[i])
            i++;
        if (i == HANDLES) {
            fail(r, 4);
            break;
        }
        // The ISO reader splits the path in place.
        if (fn == 0x3d)
            strcpy(d->opened, name);
        f = game_open(d, name, cd, fn == 0x3c, fn == 0x3d && (al & 3), i);
        if (!f) {
            d->opened[0] = 0;
            fail(r, 2);
            break;
        }
        if (fn == 0x43) {
            fclose(f);
            r->cx = 0x20;
            break;
        }
        if (fn == 0x4e) {
            fclose(f);
            r->ax = 0;
            break;
        }
        d->file[i] = f;
        d->executable[i] = !strcmp(name, "FALCONCD.EXE");
        r->ax = i;
        break;
    }
    case 0x3e:
        if (r->bx == EMM_DEVICE)
            break;
        if (f) {
            fclose(f);
            d->file[r->bx] = NULL;
        } else
            fail(r, 6);
        break;
    case 0x3f:
    case 0x40: {
        if (fn == 0x40 && (r->bx == 1 || r->bx == 2))
            f = stdout;
        if (!f) {
            fail(r, 6);
            break;
        }
        if (ptr + r->cx > RAM)
            return false;
        if (fn == 0x3f) {
            uint8_t buf[65536];
            r->ax = fread(buf, 1, r->cx, f);
            if (r->ax && uc_mem_write(cpu, ptr, buf, r->ax) != UC_ERR_OK)
                return false;
            /* The overlay manager reuses addresses for unrelated code. */
            if (d->executable[r->bx] && r->ax &&
                uc_ctl_remove_cache(cpu, ptr, ptr + r->ax) != UC_ERR_OK)
                return false;
        } else {
            if (f != stdout) {
                if (!d->writable[r->bx] || !promote(d, r->bx)) {
                    fail(r, 5);
                    break;
                }
                f = d->file[r->bx];
            }
            r->ax = fwrite(p, 1, r->cx, f);
            if (!r->cx && f != stdout && ftruncate(fileno(f), ftell(f)))
                fail(r, 5);
            fflush(f);
        }
        if (ferror(f))
            fail(r, 5);
        break;
    }
    case 0x42: {
        int32_t off = (uint32_t)r->cx << 16 | r->dx;
        if (!f || al > 2 || fseek(f, off, al)) {
            fail(r, 6);
            break;
        }
        long pos = ftell(f);
        r->ax = pos;
        r->dx = pos >> 16;
        break;
    }
    case 0x44:
        if (al == 0)
            r->dx = r->bx == EMM_DEVICE ? 0x8080 : r->bx < 5 ? 0x80d3 : 2;
        else if (al == 7 && r->bx == EMM_DEVICE)
            r->ax = 0x44ff;
        else
            fail(r, 1);
        break;
    case 0x47:
        mem[addr(r->ds, r->si)] = 0;
        r->ax = 0x100;
        break;
    case 0x48:
    case 0x4a:
        allocate(d, r, fn == 0x4a);
        break;
    case 0x49:
        if (r->es < END_SEG && d->blocks[r->es])
            d->blocks[r->es] = 0;
        else
            fail(r, 9);
        break;
    case 0x4b: {
        if (al != 3 || !parse_path(p, RAM - ptr, name, &cd))
            return false;
        unsigned base = word(mem + addr(r->es, r->bx)) * 16u;
        f = game_open(d, name, cd, false, false, 0);
        if (!f) {
            fail(r, 2);
            break;
        }
        if (d->trace)
            fprintf(stderr, "  overlay %s at %05x\n", name, base);
        fseek(f, 0, SEEK_END);
        long n = ftell(f);
        rewind(f);
        if (n < 0 || base + n > END_SEG * 16 || fread(mem + base, 1, n, f) != (size_t)n)
            fail(r, 8);
        else if (n && uc_ctl_remove_cache(cpu, base, base + n) != UC_ERR_OK)
            fail(r, 8);
        fclose(f);
        break;
    }
    case 0x4f:
        find_next(d, mem, r);
        break;
    case 0x58:
        if (al == 0)
            r->ax = 0;
        else
            fail(r, 1);
        break;
    case 0x51:
    case 0x62:
        r->bx = PSP;
        break;
    default:
        return false;
    }
    return true;
}
