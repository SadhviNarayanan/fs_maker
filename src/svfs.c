#include "svfs.h"

#include "dirent.h"
#include "slab_allocator.h"
#include "sys/disk/disk.h"

fs_ops_t svfs_fsops = { .fs_init = svfs_init,
                        .read_vnode = svfs_read_vnode};

static vnode_ops_t svfs_dir_vops = {.read = NULL,
                                    .write = NULL,
                                    .mknod = svfs_mknod,
                                    .mkdir = svfs_mkdir,
                                    .lookup = svfs_lookup,
                                    .readdir = svfs_readdir,
                                    .read_pframe = svfs_read_pframe,
                                    .write_pframe = svfs_write_pframe,
                                    .flush_pframe = NULL};

static vnode_ops_t svfs_file_vops = {.read = svfs_read,
                                     .write = svfs_write,
                                     .mknod = NULL,
                                     .mkdir = NULL,
                                     .lookup = NULL,
                                     .readdir = NULL,
                                     .read_pframe = svfs_read_pframe,
                                     .write_pframe = svfs_write_pframe,
                                     .flush_pframe = NULL};

// Our mobjs pass frame requests to their vnode, which calls back into svfs
// through vn_ops (see vnode.c).
static mobj_ops_t svfs_mobj_ops = {.read_pframe = vnode_read_pframe,
                                   .write_pframe = vnode_write_pframe,
                                   .flush_pframe = vnode_flush_pframe};

// Our one svfs instance: the in-memory superblock and its lock. svfs_init fills
// it in, and the rest of svfs uses it to reach the free inode and block lists.
svfs_t svfs;

/*
 * TODO: implement me!
 *
 * Hints:
 *   - what is the main file system reference? how should our svfs instance
 *     refer to this main system?
 *   - it is your job here to implement both the fields of the svfs_t struct
 *     and the fs_t struct!
 */
void svfs_init() {
    // Our file system is the main (root) file system.
    fs_t *fs = &vfs_root_fs;

    // Load the superblock from disk into our in-memory svfs_t, and make sure
    // the disk really holds a System V file system.
    char *block = (char *) page_alloc_n(1); // one page for the one superblock
    read_disk_block(SV_SUPER_BLOCK, block);
    svfs.svfs_super = *(svfs_super_t *) block;
    if (svfs_check_super(&svfs.svfs_super) != 0) {
        return; // not a System V disk
    }

    spinlock_init(&svfs.svfs_mutex);

    // Our svfs instance refers back to the main file system.
    svfs.svfs_fs = fs;

    // There is only one file system, so it uses the svfs ops.
    fs->fs_ops = &svfs_fsops;

    // Every vnode in our file system is part of an svfs_node (a vnode plus its
    // inode), so the vnode allocator hands out svfs_node-sized objects. It is
    // static because fs keeps a pointer to it after we return.
    static slab_allocator_t svfs_vnode_allocator;
    fs->vnode_allocator = &svfs_vnode_allocator;
    slab_allocator_init(fs->vnode_allocator, sizeof(svfs_node_t));

    // Create the root vnode (/). We set its inode number and mode, then
    // svfs_read_vnode loads the rest of its inode from disk.
    svfs_node_t *root_node = (svfs_node_t *) slab_obj_alloc(svfs_vnode_allocator);
    root_node->vnode.vn_ops = &svfs_dir_vops;
    root_node->inode.svi_number = svfs.svfs_super.svs_root_inode;
    root_node->dirtied_inode = 0;
    root_node->vnode.vn_fs = fs;
    root_node->vnode.vn_mode = DIRECTORY; // the root is a directory
    svfs_read_vnode(fs, &root_node->vnode);
    fs->fs_root = &root_node->vnode;

    // Track the root vnode in the file system's list of vnodes.
    list_init(&fs->vnode_list);
    spinlock_init(&fs->vnode_list_mutex);

    spinlock_lock(&fs->vnode_list_mutex);
    list_link_init(&root_node->vnode.vn_link, root_node);
    list_insert_back(&fs->vnode_list, &root_node->vnode.vn_link);
    spinlock_unlock(&fs->vnode_list_mutex);

}

/*
 * Initialize a svfs_node/vnode after reading a file from disk.
 *
 * TODO: implement me!
 *
 * Hints:
 *   - how do we get data from disk?
 *   - what should the svfs_node/vnode fields be for a given file?
 *   - think about the distinction between normal file and directory!
 */
void svfs_read_vnode(fs_t *fs, vnode_t *vn) {
    svfs_node_t *svfs_node = (svfs_node_t *) vn;

    // We already know the inode number, so we read the inode from disk to fill
    // in the rest of the svfs_node.
    char buf[SV_BLOCK_SIZE];
    read_disk_block(svfs_node->inode.svi_number, buf);
    svfs_node->inode = *(svfs_inode_t *) buf;

    vn->vn_fs = fs;

    // The file's data is cached in its mobj.
    mobj_create(&vn->vn_mobj, &svfs_mobj_ops);
    vn->vn_mobj.parent = vn;

    // The length comes from the inode; which ops we get depends on the mode.
    vn->vn_len = svfs_node->inode.svi_un.svi_size;

    if (vn->vn_mode == DIRECTORY) {
        vn->vn_ops = &svfs_dir_vops;
    } else {
        vn->vn_ops = &svfs_file_vops;
    }

}


/*
 * Check the super block. Return 0 on success, else -1
 *
 * TODO: implement me!
 */
long svfs_check_super(svfs_super_t *super) {
    if (super == NULL) {
        return -1;
    }

    if (super->svs_magic != SV_MAGIC_NO) {
        return -1;
    }
 
    if (super->svs_num_inodes <= 0) {
        return -1;
    }
    if (super->svs_root_inode < SV_SUPER_BLOCK + 1 ||
        super->svs_root_inode > super->svs_num_inodes) {
        return -1;
    }
    if (super->svs_nfree < 0) {
        return -1;
    }

    return 0;
}

/*
 * On file creation, this is called to attach an inode to the newly created
 * file. Choose an unused inode from the file system. Returns 0 on succes,
 * -1 on failure.
 *
 * TODO: implement me!
 *
 * Hints:
 *   - what is the next available inode?
 *   - where do we find the next available inode after we allocate this inode?
 */
long svfs_alloc_inode(svfs_t *svfs) {
    spinlock_lock(&svfs->svfs_mutex);
    // The superblock refers to the first free inode.
    long inode_number = svfs->svfs_super.svs_free_inode;

    if (inode_number < SV_SUPER_BLOCK + 1 || inode_number > svfs->svfs_super.svs_num_inodes) {
        spinlock_unlock(&svfs->svfs_mutex);
        return -1; // no free inodes available
    }
    // A free inode refers to the next free inode, which becomes the new head of
    // the list. Once the inode is in use, that same field holds its size.
    char buf[SV_BLOCK_SIZE];
    read_disk_block(inode_number, buf);
    svfs_inode_t *inode = (svfs_inode_t *) buf;
    
    inode-> svi_number = inode_number;
    inode-> svi_count = 1; // one reference: the new file
    svfs->svfs_super.svs_free_inode = inode->svi_un.svi_next_free; 
    inode-> svi_un.svi_size = 0; // a new file is empty

    // Save the superblock so the next run sees the new head of the free inode
    // list (otherwise this inode would be handed out again).
    *(svfs_super_t *) buf = svfs->svfs_super;
    write_disk_block(SV_SUPER_BLOCK, buf);

    spinlock_unlock(&svfs->svfs_mutex);
    return inode_number;
}

/*
 * Find a directory entry from a svfs_node with the input name/namelen and
 * pass the associated svfs_node/vnode to the ent pointer. Return 0 on success,
 * else -1.
 *
 * TODO: implement me!
 *
 * Hints:
 *   - how should we read a directory entry?
 */
long svfs_find_dirent(svfs_node_t *dir, const char *name, long namelen,
                      svfs_node_t *ent) {
    // Only directories hold dirents.
    if (dir->vnode.vn_mode != DIRECTORY) {
        return -1;
    }

    if (namelen < 0 || namelen > NAME_LEN) {
        return -1;
    }

    long dirent_sz = (long) sizeof(dirent_t);
    // The directory's size tells us how many dirents it holds.
    long nentries = dir->inode.svi_un.svi_size / dirent_sz;
    long dirents_per_block = SV_BLOCK_SIZE / dirent_sz;

    char block[SV_BLOCK_SIZE];
    long scanned = 0;

    for (long b = 0; b < SV_NDIRECT_BLKS && scanned < nentries; b++) {
        // Look through the dirents in each of the directory's blocks.
        long blkno = dir->inode.svi_direct_blocks[b];
        if (blkno == -1) {
            continue;
        }

        read_disk_block(blkno, block);
        dirent_t *dirents = (dirent_t *) block;
        for (long i = 0; i < dirents_per_block && scanned < nentries;
             i++, scanned++) {
            dirent_t *de = &dirents[i];

            // Compare names (name isn't null-terminated, but d_name is).
            long j = 0;
            while (j < namelen && de->d_name[j] == name[j]) {
                j++;
            }
            if (j != namelen || de->d_name[namelen] != '\0') {
                continue;
            }

            // Found it: load its inode from disk and fill in its vnode.
            fs_t *fs = dir->vnode.vn_fs;
            ent->inode.svi_number = de->d_ino;

            read_disk_block(ent->inode.svi_number, block);
            ent->inode = *(svfs_inode_t *) block;

            ent->vnode.vn_fs = fs;
            ent->vnode.vn_len = ent->inode.svi_un.svi_size;

            // Our inodes have no mode field, so we tell a directory apart by its
            // first dirent: a directory always starts with ".", whose d_ino is an
            // inode number.
            ent->vnode.vn_mode = REGULAR;
            long first_blk = ent->inode.svi_direct_blocks[0];
            if (first_blk != -1) {
                read_disk_block(first_blk, block);
                long d_ino = ((dirent_t *) block)->d_ino;
                long lo = svfs.svfs_super.svs_root_inode;
                long hi = lo + svfs.svfs_super.svs_num_inodes;
                if (d_ino >= lo && d_ino < hi) {
                    ent->vnode.vn_mode = DIRECTORY;
                }
            }

            ent->vnode.vn_ops = (ent->vnode.vn_mode == DIRECTORY)
                                    ? &svfs_dir_vops
                                    : &svfs_file_vops;

            mobj_create(&ent->vnode.vn_mobj, &svfs_mobj_ops);
            ent->vnode.vn_mobj.parent = &ent->vnode;

            ent->dirtied_inode = 0;
            return 0;
        }
    }

    return -1;
    
}

/*
 * Read len bytes from the file associated with the vnode_t from position pos
 * and save the result into the buffer. Return 0 on success, -1 on failure.
 *
 * TODO: implement me!
 *
 * Hints:
 *   - where is the data?
 *   - how do we access data from a svfs_node/vnode?
 */
long svfs_read(vnode_t *vn, long pos, char *buf, long len) {
    if (pos < 0 || pos + len > vn->vn_len) {
        return -1; // reading past the end of the file
    }
    // The data lives in the file's mobj, which loads frames from disk as needed.
    mobj_t *mobj = &vn->vn_mobj;
    long num = mobj_read(mobj, pos, len, buf);
    if (num != len) {
        return -1;
    } else {
        return 0;
    }
}

/*
 * Write len bytes from the buffer into the file at position pos. If the write
 * requires more bytes than are currently available, svfs should allocate
 * another data block to the file. Returns 0 on success, else -1.
 *
 * TODO: implement me!
 *
 * Hints:
 *   - where do new data blocks come from?
 *   - where should we put the data relative to the vnode?
 */
long svfs_write(vnode_t *vn, long pos, const char *buf, long len) {
    svfs_node_t *node = (svfs_node_t *) vn;

    // The blocks this write touches: first_blk up to (not including) last_blk.
    long first_blk = pos / SV_BLOCK_SIZE;
    long last_blk = (pos + len + SV_BLOCK_SIZE - 1) / SV_BLOCK_SIZE; // round up
    long len_list = SV_BLOCK_SIZE / sizeof(long); // block numbers per indirect block
    if (pos < 0 || last_blk > SV_NDIRECT_BLKS + len_list) {
        return -1; // bigger than a file can be (28 direct + 512 indirect blocks)
    }

    // Give the file a data block for every block of the write it doesn't have yet.
    for (long b = first_blk; b < last_blk; b++) {
        // slot is where block b's number lives: a direct block, or an entry in
        // the indirect block.
        char ind[SV_BLOCK_SIZE];
        long *slot;
        if (b < SV_NDIRECT_BLKS) {
            slot = &node->inode.svi_direct_blocks[b];
        } else if (node->inode.svi_indirect_block == -1) {
            slot = &node->inode.svi_indirect_block; // no indirect block yet, so take that first
        } else {
            read_disk_block(node->inode.svi_indirect_block, ind);
            slot = &((long *) ind)[b - SV_NDIRECT_BLKS];
        }
        if (*slot != -1) {
            continue; // the file already has this block
        }

        // Take a free block. We use the superblock's slots first; once they're
        // all taken (-1), we take from the list block that the last slot refers to.
        spinlock_lock(&svfs.svfs_mutex);
        long *free_blocks = svfs.svfs_super.svs_free_blocks;
        long nb = -1;
        for (int j = 0; j < SV_NFBLKS_PER_NODE - 1 && nb == -1; j++) {
            if (free_blocks[j] != -1) {
                nb = free_blocks[j];
                free_blocks[j] = -1;
            }
        }
        long list_blk = free_blocks[SV_NFBLKS_PER_NODE - 1];
        if (nb == -1 && list_blk != -1) {
            char list_buf[SV_BLOCK_SIZE];
            read_disk_block(list_blk, list_buf);
            long *list = (long *) list_buf;
            long end = 0;
            while (list[end] != -1) end++;
            if (end > 0) {
                nb = list[end - 1];
                list[end - 1] = -1;
                write_disk_block(list_blk, list_buf);
            } else {
                nb = list_blk; // the list is empty, so the list block itself is the last free one
                free_blocks[SV_NFBLKS_PER_NODE - 1] = -1;
            }
        }
        if (nb != -1) {
            svfs.svfs_super.svs_nfree--;
            char super_buf[SV_BLOCK_SIZE] = {0};
            *(svfs_super_t *) super_buf = svfs.svfs_super;
            write_disk_block(SV_SUPER_BLOCK, super_buf);
        }
        spinlock_unlock(&svfs.svfs_mutex);
        if (nb == -1) {
            return -1; // disk full
        }

        *slot = nb;
        if (slot == &node->inode.svi_indirect_block) {
            // A new indirect block starts with no entries. Then we go back and
            // give block b its data block.
            for (long k = 0; k < len_list; k++) ((long *) ind)[k] = -1;
            write_disk_block(nb, ind);
            b--;
        } else if (b >= SV_NDIRECT_BLKS) {
            write_disk_block(node->inode.svi_indirect_block, ind); // save the updated entry
        }
    }

    // Writing past the end of the file makes it bigger.
    if (pos + len > node->inode.svi_un.svi_size) {
        node->inode.svi_un.svi_size = pos + len; // on-disk size
        vn->vn_len = pos + len;                  // in-memory length (svfs_read checks this)
    }

    // Save the inode (its new blocks and size) to disk.
    char inode_buf[SV_BLOCK_SIZE] = {0};
    *(svfs_inode_t *) inode_buf = node->inode;
    write_disk_block(node->inode.svi_number, inode_buf); // an inode's number is its block number

    // The bytes themselves go into the file's mobj (in memory). They reach the
    // disk when the mobj is flushed, through svfs_write_pframe.

    mobj_t *mobj = &vn->vn_mobj;
    long num = mobj_write(mobj, pos, len, buf);

    if (num != len) {
        return -1;
    } else {
        return 0;
    }
}

/*
 * Creates a new entry for a file (e.g., a call to "touch") for a file that
 * does not yet exist. Creates the file in the provided directory with the
 * the provided name and passes the newly created vnode to the out parameter.
 * Returns 0 on success, -1 on failure.
 *
 * TODO: implement me!
 *
 * Hints:
 *   - don't forget to add the newly created vnode to any global tracking
 *     mechanisms!
 */
long svfs_mknod(vnode_t *dir, const char *name, long namelen, vnode_t **out) {
    svfs_node_t *d = (svfs_node_t *) dir;
    fs_t *fs = dir->vn_fs;
    svfs_node_t tmp;

    // 1. The name must not already exist in this directory.
    if (svfs_find_dirent(d, name, namelen, &tmp) == 0) return -1;

    // 2. Take a free inode.
    long ino = svfs_alloc_inode(&svfs);
    if (ino == -1) return -1;

    // 3. Set up the new inode.
    svfs_node_t *node = slab_obj_alloc(*fs->vnode_allocator);
    node->inode.svi_un.svi_size = 0;
    node->inode.svi_number = ino;
    node->inode.svi_count = 1;
    for (int i = 0; i < SV_NDIRECT_BLKS; i++) node->inode.svi_direct_blocks[i] = -1;
    node->inode.svi_indirect_block = -1;
    node->dirtied_inode = 0;

    // Save the new inode to disk.
    char inode_buf[SV_BLOCK_SIZE] = {0};
    *(svfs_inode_t *) inode_buf = node->inode;
    write_disk_block(ino, inode_buf); // an inode's number is its block number

    // 4. Set up its vnode.
    node->vnode.vn_fs = fs;
    node->vnode.vn_ops = &svfs_file_vops;
    node->vnode.vn_mode = REGULAR;
    node->vnode.vn_len = 0;
    mobj_create(&node->vnode.vn_mobj, &svfs_mobj_ops);
    node->vnode.vn_mobj.parent = &node->vnode;

    // 5. Add a dirent for it at the end of the parent directory.
    long i   = d->inode.svi_un.svi_size / sizeof(dirent_t);   // index of the new dirent
    long blk = i / SV_DIRENTS_PER_BLOCK;
    long off = (i % SV_DIRENTS_PER_BLOCK) * sizeof(dirent_t);
    if (blk >= SV_NDIRECT_BLKS) return -1;

    char buf[SV_BLOCK_SIZE] = {0};
    if (off == 0) {                              // the new dirent starts a new block
        // Take a free block. We use the superblock's slots first; once they're
        // all taken (-1), we take from the list block that the last slot refers to.
        spinlock_lock(&svfs.svfs_mutex);
        long *free_blocks = svfs.svfs_super.svs_free_blocks;
        long nb = -1;
        for (int j = 0; j < SV_NFBLKS_PER_NODE - 1 && nb == -1; j++) {
            if (free_blocks[j] != -1) {
                nb = free_blocks[j];
                free_blocks[j] = -1;
            }
        }
        long list_blk = free_blocks[SV_NFBLKS_PER_NODE - 1];
        if (nb == -1 && list_blk != -1) {
            char list_buf[SV_BLOCK_SIZE];
            read_disk_block(list_blk, list_buf);
            long *list = (long *) list_buf;
            long end = 0;
            while (list[end] != -1) end++;
            if (end > 0) {
                nb = list[end - 1];
                list[end - 1] = -1;
                write_disk_block(list_blk, list_buf);
            } else {
                nb = list_blk; // the list is empty, so the list block itself is the last free one
                free_blocks[SV_NFBLKS_PER_NODE - 1] = -1;
            }
        }
        if (nb != -1) {
            svfs.svfs_super.svs_nfree--;
            char super_buf[SV_BLOCK_SIZE] = {0};
            *(svfs_super_t *) super_buf = svfs.svfs_super;
            write_disk_block(SV_SUPER_BLOCK, super_buf);
        }
        spinlock_unlock(&svfs.svfs_mutex);

        if (nb == -1) return -1; // disk full
        d->inode.svi_direct_blocks[blk] = nb;
    } else {
        read_disk_block(d->inode.svi_direct_blocks[blk], buf);
    }

    dirent_t *de = (dirent_t *) (buf + off);
    de->d_ino = ino;
    de->d_off = 0;
    for (int i = 0; i < namelen; i++) {
        de->d_name[i] = name[i];
    }
    de->d_name[namelen] = '\0';
    write_disk_block(d->inode.svi_direct_blocks[blk], buf);

    d->inode.svi_un.svi_size += sizeof(dirent_t);
    dir->vn_len = d->inode.svi_un.svi_size;

    // The parent directory grew (and may have a new block), so save its inode.
    char dir_inode_buf[SV_BLOCK_SIZE] = {0};
    *(svfs_inode_t *) dir_inode_buf = d->inode;
    write_disk_block(d->inode.svi_number, dir_inode_buf);

    // 6. Track the new vnode in the file system's list of vnodes.
    list_link_init(&node->vnode.vn_link, &node->vnode);
    spinlock_lock(&fs->vnode_list_mutex);
    list_insert_back(&fs->vnode_list, &node->vnode.vn_link);
    spinlock_unlock(&fs->vnode_list_mutex);

    *out = &node->vnode;
    return 0;
}

/*
 * Creates a new entry for a directory for a file that does not yet exist.
 * Creates the file in the provided directory with theprovided name and passes
 * the newly created vnode to the out parameter.  Returns 0 on success, -1 on
 * failure.
 *
 * TODO: implement me!
 *
 * Hints:
 *   - don't forget to add the newly created vnode to any global tracking
 *     mechanisms!
 */
long svfs_mkdir(vnode_t *dir, const char *name, long namelen, vnode_t **out) {
    svfs_node_t *d = (svfs_node_t *) dir;
    fs_t *fs = dir->vn_fs;
    svfs_node_t tmp;

    // 1. The name must not already exist in this directory.
    if (svfs_find_dirent(d, name, namelen, &tmp) == 0) return -1;

    // 2. Take a free inode.
    long ino = svfs_alloc_inode(&svfs);
    if (ino == -1) return -1;

    // 3. Set up the new inode.
    svfs_node_t *node = slab_obj_alloc(*fs->vnode_allocator);
    node->inode.svi_un.svi_size = 0;
    node->inode.svi_number = ino;
    node->inode.svi_count = 1;
    for (int i = 0; i < SV_NDIRECT_BLKS; i++) node->inode.svi_direct_blocks[i] = -1;
    node->inode.svi_indirect_block = -1;
    node->dirtied_inode = 0;

    // A new directory gets its own block holding its "." and ".." entries.
    // Take a free block. We use the superblock's slots first; once they're
    // all taken (-1), we take from the list block that the last slot refers to.
    spinlock_lock(&svfs.svfs_mutex);
    long *free_blocks = svfs.svfs_super.svs_free_blocks;
    long dot_blk = -1;
    for (int j = 0; j < SV_NFBLKS_PER_NODE - 1 && dot_blk == -1; j++) {
        if (free_blocks[j] != -1) {
            dot_blk = free_blocks[j];
            free_blocks[j] = -1;
        }
    }
    long list_blk = free_blocks[SV_NFBLKS_PER_NODE - 1];
    if (dot_blk == -1 && list_blk != -1) {
        char list_buf[SV_BLOCK_SIZE];
        read_disk_block(list_blk, list_buf);
        long *list = (long *) list_buf;
        long end = 0;
        while (list[end] != -1) end++;
        if (end > 0) {
            dot_blk = list[end - 1];
            list[end - 1] = -1;
            write_disk_block(list_blk, list_buf);
        } else {
            dot_blk = list_blk; // the list is empty, so the list block itself is the last free one
            free_blocks[SV_NFBLKS_PER_NODE - 1] = -1;
        }
    }
    if (dot_blk != -1) {
        svfs.svfs_super.svs_nfree--;
        char super_buf[SV_BLOCK_SIZE] = {0};
        *(svfs_super_t *) super_buf = svfs.svfs_super;
        write_disk_block(SV_SUPER_BLOCK, super_buf);
    }
    spinlock_unlock(&svfs.svfs_mutex);

    if (dot_blk == -1) return -1; // disk full

    // "." refers to the new directory and ".." to its parent.
    char dot_buf[SV_BLOCK_SIZE] = {0};
    dirent_t *dots = (dirent_t *) dot_buf;
    dots[0].d_ino = ino;
    dots[0].d_off = sizeof(dirent_t);
    dots[0].d_name[0] = '.';
    dots[0].d_name[1] = '\0';
    dots[1].d_ino = d->inode.svi_number;
    dots[1].d_off = 2 * sizeof(dirent_t);
    dots[1].d_name[0] = '.';
    dots[1].d_name[1] = '.';
    dots[1].d_name[2] = '\0';
    write_disk_block(dot_blk, dot_buf);

    node->inode.svi_direct_blocks[0] = dot_blk;
    node->inode.svi_un.svi_size = 2 * sizeof(dirent_t);

    // Save the new inode to disk.
    char inode_buf[SV_BLOCK_SIZE] = {0};
    *(svfs_inode_t *) inode_buf = node->inode;
    write_disk_block(ino, inode_buf); // an inode's number is its block number

    // 4. Set up its vnode.
    node->vnode.vn_fs = fs;
    node->vnode.vn_ops = &svfs_dir_vops;
    node->vnode.vn_mode = DIRECTORY;
    node->vnode.vn_len = node->inode.svi_un.svi_size; // "." and ".."
    mobj_create(&node->vnode.vn_mobj, &svfs_mobj_ops);
    node->vnode.vn_mobj.parent = &node->vnode;

    // 5. Add a dirent for it at the end of the parent directory.
    long i   = d->inode.svi_un.svi_size / sizeof(dirent_t);   // index of the new dirent
    long blk = i / SV_DIRENTS_PER_BLOCK;
    long off = (i % SV_DIRENTS_PER_BLOCK) * sizeof(dirent_t);
    if (blk >= SV_NDIRECT_BLKS) return -1;

    char buf[SV_BLOCK_SIZE] = {0};
    if (off == 0) {                              // the new dirent starts a new block
        // Take a free block. We use the superblock's slots first; once they're
        // all taken (-1), we take from the list block that the last slot refers to.
        spinlock_lock(&svfs.svfs_mutex);
        long nb = -1;
        for (int j = 0; j < SV_NFBLKS_PER_NODE - 1 && nb == -1; j++) {
            if (free_blocks[j] != -1) {
                nb = free_blocks[j];
                free_blocks[j] = -1;
            }
        }
        list_blk = free_blocks[SV_NFBLKS_PER_NODE - 1];
        if (nb == -1 && list_blk != -1) {
            char list_buf[SV_BLOCK_SIZE];
            read_disk_block(list_blk, list_buf);
            long *list = (long *) list_buf;
            long end = 0;
            while (list[end] != -1) end++;
            if (end > 0) {
                nb = list[end - 1];
                list[end - 1] = -1;
                write_disk_block(list_blk, list_buf);
            } else {
                nb = list_blk; // the list is empty, so the list block itself is the last free one
                free_blocks[SV_NFBLKS_PER_NODE - 1] = -1;
            }
        }
        if (nb != -1) {
            svfs.svfs_super.svs_nfree--;
            char super_buf[SV_BLOCK_SIZE] = {0};
            *(svfs_super_t *) super_buf = svfs.svfs_super;
            write_disk_block(SV_SUPER_BLOCK, super_buf);
        }
        spinlock_unlock(&svfs.svfs_mutex);

        if (nb == -1) return -1; // disk full
        d->inode.svi_direct_blocks[blk] = nb;
    } else {
        read_disk_block(d->inode.svi_direct_blocks[blk], buf);
    }

    dirent_t *de = (dirent_t *) (buf + off);
    de->d_ino = ino;
    de->d_off = 0;
    for (int i = 0; i < namelen; i++) {
        de->d_name[i] = name[i];
    }
    de->d_name[namelen] = '\0';
    write_disk_block(d->inode.svi_direct_blocks[blk], buf);

    d->inode.svi_un.svi_size += sizeof(dirent_t);
    dir->vn_len = d->inode.svi_un.svi_size;

    // The parent directory grew (and may have a new block), so save its inode.
    char dir_inode_buf[SV_BLOCK_SIZE] = {0};
    *(svfs_inode_t *) dir_inode_buf = d->inode;
    write_disk_block(d->inode.svi_number, dir_inode_buf);

    // 6. Track the new vnode in the file system's list of vnodes.
    list_link_init(&node->vnode.vn_link, &node->vnode);
    spinlock_lock(&fs->vnode_list_mutex);
    list_insert_back(&fs->vnode_list, &node->vnode.vn_link);
    spinlock_unlock(&fs->vnode_list_mutex);

    *out = &node->vnode;
    return 0;
}

/*
 * Search for a given entry within a directory. If found, entry is passed back
 * via the out pointer. Returns 0 on success, -1 on failure.
 *
 * TODO: implement me!
 *
 * Hints:
 *   - recall that the data in a directory is a series of dirents (defined in
 *     dirent.h)
 *   - what happens if we can't find the directory?
 */
long svfs_lookup(vnode_t *dir, const char *name, long namelen, vnode_t **out) {
    fs_t *fs = dir->vn_fs;

    // Make room for the vnode we might find.
    svfs_node_t *node = slab_obj_alloc(*fs->vnode_allocator);

    // Search the directory. If the name is there, node gets filled in.
    if (svfs_find_dirent((svfs_node_t *) dir, name, namelen, node) < 0) {
        slab_obj_free(*fs->vnode_allocator, node);   // not found
        return -1;
    }

    // If this file already has a vnode, we hand back that one: two vnodes for
    // the same file would disagree about its size and blocks. Otherwise we
    // track the new one.
    spinlock_lock(&fs->vnode_list_mutex);
    for (list_link_t *l = fs->vnode_list.head; l != NULL; l = l->next) {
        svfs_node_t *existing = (svfs_node_t *) l->parent;
        if (existing->inode.svi_number == node->inode.svi_number) {
            spinlock_unlock(&fs->vnode_list_mutex);
            slab_obj_free(*fs->vnode_allocator, node);
            *out = &existing->vnode;
            return 0;
        }
    }
    list_link_init(&node->vnode.vn_link, &node->vnode);
    list_insert_back(&fs->vnode_list, &node->vnode.vn_link);
    spinlock_unlock(&fs->vnode_list_mutex);

    *out = &node->vnode;
    return 0;
}

/*
 * Retrieve the directory entry at the location specified by pos in the
 * provided directory. Return 0 on success, -1 on failure.
 *
 * TODO: implement me!
 *
 * Hints:
 *   - index the data associated with the directory
 *   - what happens if pos is not aligned to the dirent?
 */
long svfs_readdir(vnode_t *vnode, long pos, dirent_t **d) {
    svfs_node_t *super_node = (svfs_node_t *) vnode;
    svfs_inode_t * inode = &super_node->inode;
    int dirent_num = pos / sizeof(dirent_t);
    int block = dirent_num / SV_DIRENTS_PER_BLOCK; // which of the directory's blocks

    int offset = (dirent_num % SV_DIRENTS_PER_BLOCK); // which dirent within that block
    int byte_ind_of_dirent = offset * sizeof(dirent_t);

    // pos must point at the start of a dirent that exists.
    if (pos < 0 || pos >= inode->svi_un.svi_size || pos % sizeof(dirent_t) != 0) {
        return -1;
    }

    char buf[SV_BLOCK_SIZE];
    if (block < SV_NDIRECT_BLKS) {
        read_disk_block(inode->svi_direct_blocks[block], buf);
    } else {
        read_disk_block(inode->svi_indirect_block, buf);
        long index_of_block = ((long *) buf)[block - SV_NDIRECT_BLKS];
        read_disk_block(index_of_block, buf);
    }

    // buf goes away when we return, so we hand back a copy that stays valid.
    static dirent_t ret;
    ret = *(dirent_t *) &buf[byte_ind_of_dirent];
    *d = &ret;
    return 0;
}

/*
 * Read the data associated with a file from disk. Return 0 on success, -1 on
 * error.
 *
 * TODO: implement me!
 *
 * Hints:
 *   - are there helper functions that can help us out?
 *   - how do we access these helpers?
 */
long svfs_read_pframe(vnode_t *vnode, long pagenum, pframe_t **pfp) {
    svfs_node_t *node = (svfs_node_t *) vnode;

    // Page k of the file is in direct block k, or past the direct blocks, in
    // entry k - 28 of the indirect block.
    long blkno;
    if (pagenum < SV_NDIRECT_BLKS) {
        blkno = node->inode.svi_direct_blocks[pagenum];
    } else {
        char ind[SV_BLOCK_SIZE];
        read_disk_block(node->inode.svi_indirect_block, ind);
        blkno = ((long *) ind)[pagenum - SV_NDIRECT_BLKS];
    }
    if (blkno == -1) {
        *pfp = NULL;
        return -1;
    }

    *pfp = (pframe_t *) page_alloc_n(2); // a pframe is 4096 bytes plus a header, so 2 pages
    (*pfp)->pf_pagenum = pagenum;
    read_disk_block(blkno, (*pfp)->bytes);
    if (*pfp == NULL) {
        return -1;
    } 
    return 0;
    
}

/*
 * Write pframe to disk. Return 0 on success, -1 on error.
 *
 * TODO: implement me!
 */
long svfs_write_pframe(vnode_t *vnode, pframe_t *pf) {
    svfs_node_t *node = (svfs_node_t *) vnode;
    long pagenum = pf->pf_pagenum;

    // Page k of the file is in direct block k, or past the direct blocks, in
    // entry k - 28 of the indirect block.
    long blkno;
    if (pagenum < SV_NDIRECT_BLKS) {
        blkno = node->inode.svi_direct_blocks[pagenum];
    } else {
        char ind[SV_BLOCK_SIZE];
        read_disk_block(node->inode.svi_indirect_block, ind);
        blkno = ((long *) ind)[pagenum - SV_NDIRECT_BLKS];
    }
    if (blkno == -1) {
        return -1;
    }

    write_disk_block(blkno, pf->bytes);
    return 0;
}
