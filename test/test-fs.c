// whole file system tests (instructions 6)
// each run mounts the fs with svfs_init() and uses the vnode ops.
// split into subcommands so the persistence test can run across two
// separate processes (write+flush, exit, then read back).
//
//   import  <hostfile> <fsname>    host file -> fs
//   export  <fsname>   <hostfile>  fs file -> host
//   pwrite  <fsname>   <string>    write + flush, then exit
//   pread   <fsname>   <string>    fresh mount, read back and compare
//   dirtest <dirname>              mkdir + lookup + readdir

#include <stdio.h>
#include <string.h>

// don't include <stdlib.h>: it drags in libc's pid_t, which clashes with the
// one ktypes.h defines. we only need exit().
extern void exit(int status);

#include "svfs.h"
#include "mobj.h"
#include "dirent.h"
#include "slab_allocator.h"   // mem_init, slab_init

#define MAX_BYTES (64 * 1024)

static void die(const char *msg) {
    fprintf(stderr, "FAIL: %s\n", msg);
    exit(1);
}

// mount the fs and return the root vnode
static vnode_t *mount_fs(void) {
    // the kernel sets up memory before the fs, so do that first
    if (mem_init() != 0) die("mem_init failed");
    slab_init();
    svfs_init();
    vnode_t *root = vfs_root_fs.fs_root;
    if (!root) die("no root vnode after svfs_init");
    return root;
}

static long slen(const char *s) { return (long) strlen(s); }

// write a whole buffer to a file at offset 0, then flush to disk
static void write_and_flush(vnode_t *f, const char *buf, long n) {
    if (f->vn_ops->write(f, 0, buf, n) != 0) die("write failed");
    mobj_flush(&f->vn_mobj);   // only flush actually hits the disk
}

static int cmd_import(const char *hostfile, const char *fsname) {
    FILE *h = fopen(hostfile, "rb");
    if (!h) die("can't open host file");
    char buf[MAX_BYTES];
    long n = (long) fread(buf, 1, sizeof(buf), h);
    fclose(h);

    vnode_t *root = mount_fs();
    vnode_t *f = NULL;
    if (root->vn_ops->mknod(root, fsname, slen(fsname), &f) != 0) die("mknod failed");
    write_and_flush(f, buf, n);

    printf("imported %ld bytes into /%s\n", n, fsname);
    return 0;
}

static int cmd_export(const char *fsname, const char *hostfile) {
    vnode_t *root = mount_fs();
    vnode_t *f = NULL;
    if (root->vn_ops->lookup(root, fsname, slen(fsname), &f) != 0) die("file not found");

    char buf[MAX_BYTES];
    long n = f->vn_len;
    if (f->vn_ops->read(f, 0, buf, n) != 0) die("read failed");

    FILE *h = fopen(hostfile, "wb");
    if (!h) die("can't open host file");
    fwrite(buf, 1, n, h);
    fclose(h);

    printf("exported %ld bytes from /%s\n", n, fsname);
    return 0;
}

static int cmd_pwrite(const char *fsname, const char *str) {
    vnode_t *root = mount_fs();
    vnode_t *f = NULL;
    if (root->vn_ops->mknod(root, fsname, slen(fsname), &f) != 0) die("mknod failed");
    write_and_flush(f, str, slen(str));
    printf("wrote and flushed /%s\n", fsname);
    return 0;
}

static int cmd_pread(const char *fsname, const char *expected) {
    vnode_t *root = mount_fs();          // fresh mount: data must be on disk
    vnode_t *f = NULL;
    if (root->vn_ops->lookup(root, fsname, slen(fsname), &f) != 0) die("file not found");

    char buf[MAX_BYTES];
    long want = slen(expected);
    if (f->vn_ops->read(f, 0, buf, want) != 0) die("read failed");

    if (f->vn_len != want || memcmp(buf, expected, want) != 0) {
        fprintf(stderr, "FAIL: /%s did not persist correctly\n", fsname);
        return 1;
    }
    printf("/%s persisted across runs\n", fsname);
    return 0;
}

static int cmd_dirtest(const char *name) {
    vnode_t *root = mount_fs();
    vnode_t *dir = NULL;
    if (root->vn_ops->mkdir(root, name, slen(name), &dir) != 0) die("mkdir failed");

    // look it up again and make sure it's a directory
    vnode_t *found = NULL;
    if (root->vn_ops->lookup(root, name, slen(name), &found) != 0) die("can't find new dir");
    if (found->vn_mode != DIRECTORY) die("new node isn't a directory");

    // a new directory should have . and ..
    int dot = 0, dotdot = 0;
    long pos = 0;
    for (;;) {
        dirent_t *de = NULL;
        if (found->vn_ops->readdir(found, pos, &de) != 0 || !de) break;
        if (strcmp(de->d_name, ".")  == 0) dot = 1;
        if (strcmp(de->d_name, "..") == 0) dotdot = 1;
        pos += sizeof(dirent_t);
    }
    if (!dot || !dotdot) die("new directory missing . or ..");

    printf("/%s created, has . and ..\n", name);
    return 0;
}

int main(int argc, char **argv) {
    if (argc == 4 && strcmp(argv[1], "import")  == 0) return cmd_import(argv[2], argv[3]);
    if (argc == 4 && strcmp(argv[1], "export")  == 0) return cmd_export(argv[2], argv[3]);
    if (argc == 4 && strcmp(argv[1], "pwrite")  == 0) return cmd_pwrite(argv[2], argv[3]);
    if (argc == 4 && strcmp(argv[1], "pread")   == 0) return cmd_pread(argv[2], argv[3]);
    if (argc == 3 && strcmp(argv[1], "dirtest") == 0) return cmd_dirtest(argv[2]);

    fprintf(stderr, "usage: %s import|export|pwrite|pread|dirtest ...\n", argv[0]);
    return 2;
}
