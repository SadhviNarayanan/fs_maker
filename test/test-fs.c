#include <stdio.h>
#include <string.h>

#include "svfs.h"
#include "mobj.h"
#include "dirent.h"
#include "slab_allocator.h"

#define MAX_BYTES (64 * 1024)
#define HOST_FILE "Makefile"

static vnode_t *mount_fs(void) {
    mem_init();
    slab_init();
    svfs_init();
    return vfs_root_fs.fs_root;
}

static int test_host_to_fs(void) {
    char data[MAX_BYTES];
    FILE *in = fopen(HOST_FILE, "rb");
    if (in == NULL) { printf("host->fs: could not open %s\n", HOST_FILE); return 1; }
    long count = (long) fread(data, 1, sizeof(data), in);
    fclose(in);

    vnode_t *root = mount_fs();
    if (root == NULL) { printf("host->fs: could not mount\n"); return 1; }

    vnode_t *file;
    if (root->vn_ops->mknod(root, "copy", strlen("copy"), &file) != 0) {
        printf("host->fs: could not create /copy\n");
        return 1;
    }
    if (file->vn_ops->write(file, 0, data, count) != 0) {
        printf("host->fs: could not write /copy\n");
        return 1;
    }
    mobj_flush(&file->vn_mobj);

    printf("host->fs: copied %ld bytes from %s into /copy\n", count, HOST_FILE);
    return 0;
}

static int test_fs_to_host(void) {
    char expected[MAX_BYTES];
    FILE *in = fopen(HOST_FILE, "rb");
    if (in == NULL) { printf("fs->host: could not open %s\n", HOST_FILE); return 1; }
    long want = (long) fread(expected, 1, sizeof(expected), in);
    fclose(in);

    vnode_t *root = mount_fs();
    if (root == NULL) { printf("fs->host: could not mount\n"); return 1; }

    vnode_t *file;
    if (root->vn_ops->lookup(root, "copy", strlen("copy"), &file) != 0) {
        printf("fs->host: could not find /copy\n");
        return 1;
    }

    char data[MAX_BYTES];
    long count = file->vn_len;
    if (file->vn_ops->read(file, 0, data, count) != 0) {
        printf("fs->host: could not read /copy\n");
        return 1;
    }

    if (count != want || memcmp(data, expected, count) != 0) {
        printf("fs->host: /copy does not match the original %s\n", HOST_FILE);
        return 1;
    }

    printf("fs->host: /copy matches %s (%ld bytes)\n", HOST_FILE, count);
    return 0;
}

static int test_persistence(void) {
    const char *text = "this should survive";
    long count = (long) strlen(text);

    vnode_t *root = mount_fs();
    if (root == NULL) { printf("persist: could not mount\n"); return 1; }

    vnode_t *file;
    if (root->vn_ops->mknod(root, "durable", strlen("durable"), &file) != 0) {
        printf("persist: could not create /durable\n");
        return 1;
    }
    if (file->vn_ops->write(file, 0, text, count) != 0) {
        printf("persist: could not write /durable\n");
        return 1;
    }
    mobj_flush(&file->vn_mobj);

    root = mount_fs();
    if (root == NULL) { printf("persist: could not re-mount\n"); return 1; }

    if (root->vn_ops->lookup(root, "durable", strlen("durable"), &file) != 0) {
        printf("persist: /durable did not survive\n");
        return 1;
    }
    char data[MAX_BYTES];
    if (file->vn_ops->read(file, 0, data, count) != 0) {
        printf("persist: could not read /durable back\n");
        return 1;
    }
    if (file->vn_len != count || memcmp(data, text, count) != 0) {
        printf("persist: /durable came back different\n");
        return 1;
    }

    printf("persist: /durable survived a fresh mount\n");
    return 0;
}

static int test_directory(void) {
    vnode_t *root = mount_fs();
    if (root == NULL) { printf("dir: could not mount\n"); return 1; }

    vnode_t *dir;
    if (root->vn_ops->mkdir(root, "subdir", strlen("subdir"), &dir) != 0) {
        printf("dir: could not make /subdir\n");
        return 1;
    }

    vnode_t *found;
    if (root->vn_ops->lookup(root, "subdir", strlen("subdir"), &found) != 0) {
        printf("dir: could not find /subdir after making it\n");
        return 1;
    }
    if (found->vn_mode != DIRECTORY) {
        printf("dir: /subdir is not a directory\n");
        return 1;
    }

    int has_dot = 0;
    int has_dotdot = 0;
    long pos = 0;
    while (1) {
        dirent_t *entry = NULL;
        if (found->vn_ops->readdir(found, pos, &entry) != 0 || entry == NULL)
            break;
        if (strcmp(entry->d_name, ".") == 0)  has_dot = 1;
        if (strcmp(entry->d_name, "..") == 0) has_dotdot = 1;
        pos += sizeof(dirent_t);
    }
    if (!has_dot || !has_dotdot) {
        printf("dir: /subdir is missing . or ..\n");
        return 1;
    }

    printf("dir: /subdir made with both . and ..\n");
    return 0;
}

int main(void) {
    int failed = 0;
    failed += test_host_to_fs();
    failed += test_fs_to_host();
    failed += test_persistence();
    failed += test_directory();

    if (failed == 0)
        printf("\nall tests passed\n");
    else
        printf("\n%d test(s) failed\n", failed);
    return failed != 0;
}
