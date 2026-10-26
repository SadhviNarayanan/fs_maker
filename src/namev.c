#include "vfs.h"
#include "vnode.h"

/*
 * TODO: implement me!
 */
long namev_lookup(vnode_t *dir, const char *name, long namelen,
                  vnode_t **out) {
    // We go through the vnode's own lookup, so this works for any file system.
    // Regular files have no lookup.
    if (dir->vn_ops->lookup == NULL) {
        return -1;
    }
    return dir->vn_ops->lookup(dir, name, namelen, out);
}

/*
 * TODO: implement me!
 */
long namev_open(vnode_t *base, const char *path, vnode_t **res_vnode) {
    // Absolute paths start at the root; relative paths start at base.
    vnode_t *cur = base;
    if (path[0] == '/') {
        cur = vfs_root_fs.fs_root;
    }

    long i = 0;
    while (path[i] != '\0') {
        // Skip the '/' (or several) before the next name.
        while (path[i] == '/') {
            i++;
        }
        if (path[i] == '\0') {
            break; // the path ended with a '/'
        }

        // Only directories can hold names.
        if (cur->vn_mode != DIRECTORY) {
            return -1;
        }

        // The next name runs until the next '/' or the end of the path.
        const char *name = &path[i];
        long namelen = 0;
        while (path[i] != '\0' && path[i] != '/') {
            namelen++;
            i++;
        }
        int is_last = (path[i] == '\0');

        // Step into that name, creating it if it isn't there: a directory
        // along the way, or a regular file at the end.
        vnode_t *next;
        if (namev_lookup(cur, name, namelen, &next) < 0) {
            long made;
            if (is_last) {
                made = cur->vn_ops->mknod(cur, name, namelen, &next);
            } else {
                made = cur->vn_ops->mkdir(cur, name, namelen, &next);
            }
            if (made < 0) {
                return -1;
            }
        }
        cur = next;
    }

    *res_vnode = cur;
    return 0;
}

/*
 * TODO: implement me!
 */
long namev_get_child(vnode_t *base, const char *name, long namelen,
                     vnode_t **out) {
    // We only go one level down: the child is whatever lookup finds in base.
    return namev_lookup(base, name, namelen, out);
}

/*
 * TODO: implement me!
 */
long namev_get_parent(vnode_t *base, vnode_t **out) {
    // Every directory's ".." entry is its parent (the root's ".." is itself).
    return namev_lookup(base, "..", 2, out);
}

/*
 * TODO: implement me!
 */
long namev_is_descendent(vnode_t *a, vnode_t *b) {
    // We walk up from b through ".." until we reach a (b is a descendent)
    // or the root (it isn't).
    vnode_t *cur = b;
    while (cur != a) {
        vnode_t *parent;
        if (namev_get_parent(cur, &parent) < 0 || parent == cur) {
            return 0; // we reached the root (or a file) without finding a
        }
        cur = parent;
    }
    return 1;
}
