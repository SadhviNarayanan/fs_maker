// Tests for the whole file system (see instructions section 6).
//
// Each command mounts the file system and then uses it through the vnode
// operations, the same way the kernel would. They are separate commands so the
// persistence test can run in two steps: one run writes a file and exits, and a
// second run starts fresh and reads it back from disk.
//
//   import  <hostfile> <fsname>    copy a file from the computer into the fs
//   export  <fsname>   <hostfile>  copy a file from the fs out to the computer
//   pwrite  <fsname>   <text>      create a file, write text, flush, then exit
//   pread   <fsname>   <text>      mount again and check the text is still there
//   dirtest <name>                 make a directory and check it has . and ..

#include <stdio.h>
#include <string.h>

#include "svfs.h"
#include "mobj.h"
#include "dirent.h"
#include "slab_allocator.h"   // mem_init, slab_init

#define MAX_BYTES (64 * 1024)   // biggest file these tests deal with

// Start the file system and return its root directory (NULL if that failed).
static vnode_t *mount_fs(void) {
    mem_init();     // set up memory first, like the kernel does on boot
    slab_init();
    svfs_init();    // read the superblock and build the root vnode
    return vfs_root_fs.fs_root;
}

// import: read a file off the computer and write it into the file system.
static int cmd_import(const char *hostfile, const char *fsname) {
    FILE *in = fopen(hostfile, "rb");
    if (in == NULL) { printf("could not open %s\n", hostfile); return 1; }
    char data[MAX_BYTES];
    long count = (long) fread(data, 1, sizeof(data), in);
    fclose(in);

    vnode_t *root = mount_fs();
    if (root == NULL) { printf("could not mount the file system\n"); return 1; }

    vnode_t *file;
    if (root->vn_ops->mknod(root, fsname, strlen(fsname), &file) != 0) {
        printf("could not create /%s\n", fsname);
        return 1;
    }

    if (file->vn_ops->write(file, 0, data, count) != 0) {
        printf("could not write /%s\n", fsname);
        return 1;
    }
    mobj_flush(&file->vn_mobj);   // flush so the bytes actually reach the disk

    printf("copied %ld bytes from %s into /%s\n", count, hostfile, fsname);
    return 0;
}

// export: read a file out of the file system and save it on the computer.
static int cmd_export(const char *fsname, const char *hostfile) {
    vnode_t *root = mount_fs();
    if (root == NULL) { printf("could not mount the file system\n"); return 1; }

    vnode_t *file;
    if (root->vn_ops->lookup(root, fsname, strlen(fsname), &file) != 0) {
        printf("could not find /%s\n", fsname);
        return 1;
    }

    char data[MAX_BYTES];
    long count = file->vn_len;
    if (file->vn_ops->read(file, 0, data, count) != 0) {
        printf("could not read /%s\n", fsname);
        return 1;
    }

    FILE *out = fopen(hostfile, "wb");
    if (out == NULL) { printf("could not open %s\n", hostfile); return 1; }
    fwrite(data, 1, count, out);
    fclose(out);

    printf("copied %ld bytes from /%s out to %s\n", count, fsname, hostfile);
    return 0;
}

// pwrite: make a file, write some text, flush it, then let the program exit.
static int cmd_pwrite(const char *fsname, const char *text) {
    vnode_t *root = mount_fs();
    if (root == NULL) { printf("could not mount the file system\n"); return 1; }

    vnode_t *file;
    if (root->vn_ops->mknod(root, fsname, strlen(fsname), &file) != 0) {
        printf("could not create /%s\n", fsname);
        return 1;
    }

    long count = (long) strlen(text);
    if (file->vn_ops->write(file, 0, text, count) != 0) {
        printf("could not write /%s\n", fsname);
        return 1;
    }
    mobj_flush(&file->vn_mobj);   // flush so the file survives after we exit

    printf("wrote \"%s\" to /%s and flushed it to disk\n", text, fsname);
    return 0;
}

// pread: mount fresh and confirm the file from the previous run is still there.
static int cmd_pread(const char *fsname, const char *expected) {
    vnode_t *root = mount_fs();   // fresh start, so the file must come from disk
    if (root == NULL) { printf("could not mount the file system\n"); return 1; }

    vnode_t *file;
    if (root->vn_ops->lookup(root, fsname, strlen(fsname), &file) != 0) {
        printf("/%s did not survive to the next run\n", fsname);
        return 1;
    }

    char data[MAX_BYTES];
    long count = (long) strlen(expected);
    if (file->vn_ops->read(file, 0, data, count) != 0) {
        printf("could not read /%s back\n", fsname);
        return 1;
    }

    if (file->vn_len != count || memcmp(data, expected, count) != 0) {
        printf("/%s came back with different contents\n", fsname);
        return 1;
    }

    printf("/%s still says \"%s\" after a fresh mount\n", fsname, expected);
    return 0;
}

// dirtest: make a directory, find it again, and check it has . and ..
static int cmd_dirtest(const char *name) {
    vnode_t *root = mount_fs();
    if (root == NULL) { printf("could not mount the file system\n"); return 1; }

    vnode_t *dir;
    if (root->vn_ops->mkdir(root, name, strlen(name), &dir) != 0) {
        printf("could not make the directory /%s\n", name);
        return 1;
    }

    vnode_t *found;
    if (root->vn_ops->lookup(root, name, strlen(name), &found) != 0) {
        printf("could not find /%s after making it\n", name);
        return 1;
    }
    if (found->vn_mode != DIRECTORY) {
        printf("/%s is not a directory\n", name);
        return 1;
    }

    // a brand new directory should already contain "." and ".."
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
        printf("/%s is missing . or ..\n", name);
        return 1;
    }

    printf("made /%s and it has both . and ..\n", name);
    return 0;
}

int main(int argc, char **argv) {
    if (argc == 4 && strcmp(argv[1], "import") == 0)
        return cmd_import(argv[2], argv[3]);
    if (argc == 4 && strcmp(argv[1], "export") == 0)
        return cmd_export(argv[2], argv[3]);
    if (argc == 4 && strcmp(argv[1], "pwrite") == 0)
        return cmd_pwrite(argv[2], argv[3]);
    if (argc == 4 && strcmp(argv[1], "pread") == 0)
        return cmd_pread(argv[2], argv[3]);
    if (argc == 3 && strcmp(argv[1], "dirtest") == 0)
        return cmd_dirtest(argv[2]);

    printf("usage:\n");
    printf("  %s import  <hostfile> <fsname>\n", argv[0]);
    printf("  %s export  <fsname>   <hostfile>\n", argv[0]);
    printf("  %s pwrite  <fsname>   <text>\n", argv[0]);
    printf("  %s pread   <fsname>   <text>\n", argv[0]);
    printf("  %s dirtest <name>\n", argv[0]);
    return 2;
}
