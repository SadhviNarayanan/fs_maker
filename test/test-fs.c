/*
 * test-fs.c
 * ----------------------------------------------------------------------------
 * Whole-file-system integration tests, per instructions.md section 6. Each run
 * "launches an instance of the System V File System" by calling svfs_init()
 * (which mounts the image named by config.cfg) and then drives the file system
 * through the file-system-agnostic vnode interface (vn_ops) and mobj_flush --
 * i.e. the same abstraction a real kernel would use, not SVFS internals.
 *
 * The four section-6 scenarios are exposed as subcommands so they can be
 * orchestrated by test/run-fs-tests.sh. Crucially, the persistence test (6.3)
 * MUST span two separate processes -- write+flush+exit, then a fresh mount that
 * reads the data back -- which is why this is a subcommand driver rather than
 * one monolithic main.
 *
 *   import  <hostfile> <fsname>        (6.1) read a host file, write it into FS
 *   export  <fsname>   <hostfile>      (6.2) read FS file, write it onto host
 *   pwrite  <fsname>   <string>        (6.3a) create+write+flush, then exit
 *   pread   <fsname>   <string>        (6.3b) fresh mount: read back, compare
 *   dirtest <dirname>                  (6.4) mkdir + lookup + readdir (. and ..)
 *
 * Exit status 0 = pass, non-zero = failure (so a script / CI can gate on it).
 *
 * NOTE: these tests describe the intended behavior of a COMPLETE file system.
 * They link against svfs/mobj/namev/vnode, so they cannot run until those
 * compile and work; that is expected. This file itself is written only against
 * the public headers (svfs.h, vfs.h, vnode.h, mobj.h, dirent.h) and compiles to
 * an object on its own (`cc -c`), which validates it against the API contract.
 * ----------------------------------------------------------------------------
 */

#include <stdio.h>
#include <string.h>

/*
 * NB: we deliberately do NOT include <stdlib.h>. The project's util/ktypes.h
 * redefines pid_t as `unsigned long`, which collides with libc's pid_t the
 * moment <stdlib.h> pulls in the system type. We only need exit(), so declare
 * it directly and keep the kernel headers and libc from fighting over pid_t.
 */
extern void exit(int status);

#include "svfs.h"     /* pulls in vfs.h + vnode.h: svfs_init, fs_t, vnode_t */
#include "mobj.h"     /* mobj_flush                                        */
#include "dirent.h"   /* dirent_t                                          */
#include "slab_allocator.h" /* mem_init, slab_init                         */

#define MAX_FILE_BYTES (64 * 1024)   /* plenty for test payloads */

/* --------------------------------------------------------------------------
 * small helpers
 * -------------------------------------------------------------------------- */
static void die(const char *msg) {
    fprintf(stderr, "FAIL: %s\n", msg);
    exit(1);
}

/* Read an entire host file into buf (capacity cap); returns byte count. */
static long read_host_file(const char *path, char *buf, long cap) {
    FILE *f = fopen(path, "rb");
    if (!f) die("could not open host file for reading");
    long n = (long)fread(buf, 1, (size_t)cap, f);
    fclose(f);
    return n;
}

/* Write n bytes to a host file. */
static void write_host_file(const char *path, const char *buf, long n) {
    FILE *f = fopen(path, "wb");
    if (!f) die("could not open host file for writing");
    if ((long)fwrite(buf, 1, (size_t)n, f) != n) die("short write to host file");
    fclose(f);
}

/*
 * Mount the file system and hand back the root vnode. Every subcommand starts
 * here, so a fresh process always re-reads on-disk state -- which is what makes
 * the persistence test meaningful.
 */
static vnode_t *mount_fs(void) {
    /* The kernel sets up memory before the file system; we stand in for it. */
    if (mem_init() != 0) die("mem_init failed");
    slab_init();
    svfs_init();
    vnode_t *root = vfs_root_fs.fs_root;
    if (!root) die("svfs_init did not set a root vnode");
    return root;
}

/* Create a regular file `name` in directory `dir` via the vnode mknod op. */
static vnode_t *fs_create(vnode_t *dir, const char *name) {
    if (!dir->vn_ops || !dir->vn_ops->mknod) die("directory has no mknod op");
    vnode_t *out = NULL;
    if (dir->vn_ops->mknod(dir, name, (long)strlen(name), &out) != 0 || !out)
        die("mknod failed");
    return out;
}

/* Look up `name` in directory `dir` via the vnode lookup op. */
static vnode_t *fs_lookup(vnode_t *dir, const char *name) {
    if (!dir->vn_ops || !dir->vn_ops->lookup) die("directory has no lookup op");
    vnode_t *out = NULL;
    if (dir->vn_ops->lookup(dir, name, (long)strlen(name), &out) != 0 || !out)
        die("lookup failed (file not found)");
    return out;
}

/* Write the whole buffer to a file vnode at offset 0 and flush to disk. */
static void fs_write_all(vnode_t *file, const char *buf, long n) {
    if (!file->vn_ops || !file->vn_ops->write) die("file has no write op");
    if (file->vn_ops->write(file, 0, buf, n) != 0) die("vnode write failed");
    /* Durability: only mobj_flush pushes the in-memory pages to the disk image
     * (instructions.md 3.2). Without this the bytes live only in memory. */
    mobj_flush(&file->vn_mobj);
}

/* Read the whole file (vn_len bytes) into buf; returns byte count. */
static long fs_read_all(vnode_t *file, char *buf, long cap) {
    if (!file->vn_ops || !file->vn_ops->read) die("file has no read op");
    long n = file->vn_len;
    if (n < 0 || n > cap) die("file length out of range");
    if (file->vn_ops->read(file, 0, buf, n) != 0) die("vnode read failed");
    return n;
}

/* --------------------------------------------------------------------------
 * 6.1  host -> simulated FS
 * -------------------------------------------------------------------------- */
static int cmd_import(const char *hostfile, const char *fsname) {
    char buf[MAX_FILE_BYTES];
    long n = read_host_file(hostfile, buf, sizeof(buf));

    vnode_t *root = mount_fs();
    vnode_t *file = fs_create(root, fsname);
    fs_write_all(file, buf, n);

    printf("[ ok ] imported %ld bytes from host:%s -> fs:/%s\n",
           n, hostfile, fsname);
    return 0;
}

/* --------------------------------------------------------------------------
 * 6.2  simulated FS -> host
 * -------------------------------------------------------------------------- */
static int cmd_export(const char *fsname, const char *hostfile) {
    char buf[MAX_FILE_BYTES];

    vnode_t *root = mount_fs();
    vnode_t *file = fs_lookup(root, fsname);
    long n = fs_read_all(file, buf, sizeof(buf));
    write_host_file(hostfile, buf, n);

    printf("[ ok ] exported %ld bytes from fs:/%s -> host:%s\n",
           n, fsname, hostfile);
    return 0;
}

/* --------------------------------------------------------------------------
 * 6.3a  create + write + flush, then exit (first process)
 * -------------------------------------------------------------------------- */
static int cmd_pwrite(const char *fsname, const char *str) {
    long n = (long)strlen(str);

    vnode_t *root = mount_fs();
    vnode_t *file = fs_create(root, fsname);
    fs_write_all(file, str, n);

    printf("[ ok ] wrote+flushed %ld bytes to fs:/%s (process will now exit)\n",
           n, fsname);
    return 0;
}

/* --------------------------------------------------------------------------
 * 6.3b  fresh mount: read the data written by a PRIOR process, compare
 * -------------------------------------------------------------------------- */
static int cmd_pread(const char *fsname, const char *expected) {
    char buf[MAX_FILE_BYTES];
    long want = (long)strlen(expected);

    vnode_t *root = mount_fs();                /* re-reads disk from scratch */
    vnode_t *file = fs_lookup(root, fsname);   /* must have survived on disk */
    long n = fs_read_all(file, buf, sizeof(buf));

    if (n != want || memcmp(buf, expected, (size_t)want) != 0) {
        fprintf(stderr,
                "FAIL: persisted data mismatch (got %ld bytes, wanted %ld)\n",
                n, want);
        return 1;
    }
    printf("[ ok ] data persisted across runs: fs:/%s == %ld expected bytes\n",
           fsname, want);
    return 0;
}

/* --------------------------------------------------------------------------
 * 6.4  directory test: mkdir, look it up, and confirm "." / ".." entries
 *       (every new directory reserves these -- instructions.md 2.3)
 * -------------------------------------------------------------------------- */
static int cmd_dirtest(const char *dirname) {
    vnode_t *root = mount_fs();

    if (!root->vn_ops || !root->vn_ops->mkdir) die("root has no mkdir op");
    vnode_t *dir = NULL;
    if (root->vn_ops->mkdir(root, dirname, (long)strlen(dirname), &dir) != 0 || !dir)
        die("mkdir failed");

    /* it must be resolvable afterwards, and be a directory */
    vnode_t *found = fs_lookup(root, dirname);
    if (found->vn_mode != DIRECTORY) die("created node is not a DIRECTORY");

    /* readdir must yield at least "." and ".." */
    if (!found->vn_ops->readdir) die("directory has no readdir op");
    int saw_dot = 0, saw_dotdot = 0, entries = 0;
    long pos = 0;
    for (;;) {
        dirent_t *de = NULL;
        long r = found->vn_ops->readdir(found, pos, &de);
        if (r != 0 || !de) break;             /* end of directory */
        entries++;
        if (strcmp(de->d_name, ".") == 0)  saw_dot = 1;
        if (strcmp(de->d_name, "..") == 0) saw_dotdot = 1;
        /* advance: prefer the entry's own next-offset, else fixed stride */
        long next = de->d_off;
        pos = (next > pos) ? next : pos + (long)sizeof(dirent_t);
        if (entries > 4096) die("readdir did not terminate");
    }

    if (!saw_dot)    die("new directory missing \".\" entry");
    if (!saw_dotdot) die("new directory missing \"..\" entry");

    printf("[ ok ] mkdir /%s: found, is a DIRECTORY, has \".\" and \"..\" (%d entries)\n",
           dirname, entries);
    return 0;
}

/* -------------------------------------------------------------------------- */
static void usage(const char *prog) {
    fprintf(stderr,
        "usage:\n"
        "  %s import  <hostfile> <fsname>   # 6.1 host -> FS\n"
        "  %s export  <fsname>   <hostfile> # 6.2 FS -> host\n"
        "  %s pwrite  <fsname>   <string>   # 6.3a write+flush, then exit\n"
        "  %s pread   <fsname>   <string>   # 6.3b fresh mount, verify persisted\n"
        "  %s dirtest <dirname>             # 6.4 mkdir + lookup + readdir\n",
        prog, prog, prog, prog, prog);
}

int main(int argc, char **argv) {
    if (argc < 2) { usage(argv[0]); return 2; }
    const char *cmd = argv[1];

    if (strcmp(cmd, "import")  == 0 && argc == 4) return cmd_import(argv[2], argv[3]);
    if (strcmp(cmd, "export")  == 0 && argc == 4) return cmd_export(argv[2], argv[3]);
    if (strcmp(cmd, "pwrite")  == 0 && argc == 4) return cmd_pwrite(argv[2], argv[3]);
    if (strcmp(cmd, "pread")   == 0 && argc == 4) return cmd_pread(argv[2], argv[3]);
    if (strcmp(cmd, "dirtest") == 0 && argc == 3) return cmd_dirtest(argv[2]);

    usage(argv[0]);
    return 2;
}
