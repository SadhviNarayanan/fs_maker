#include "svfs.h"

#include "dirent.h"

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
    // intiialize the main highest level file system struct
    fs_t *fs = &vfs_root_fs;

    // initialized the entire svfs file system struct in memory (child filesystems)
    slab_allocator_t svfs_slab_allocator;
    slab_allocator_init(&svfs_slab_allocator, sizeof(svfs_t));
    svfs_t *svfs = (svfs_t *) slab_obj_alloc(&svfs_slab_allocator);

    // mounting our superblock node from disk into the svfs_t struct (realized in memory)
    // initialize the svfs_t struct
    // start with super block
    char *block = (char *) page_alloc_n(1); // we only have 1 super block
    read_disk_blocks(SV_SUPER_BLOCK, block);
    svfs->svfs_super = *(svfs_super_t *) block; // copy the super block (its contents) into the svfs_t struct

    spinlock_init(&svfs->svfs_mutex);

    // point back to the parent file system
    svfs->svfs_fs = fs;

    // we just have one baby file system, so only one set of ops for our entire big file system
    fs->ops = &svfs_fsops;

    // initialize the slab allocator for the root vnode (the root vnode lives in svfs --> it corresponds to the baby file systems)
    slab_allocator_t svfs_vnode_allocator;
    fs->vnode_allocator = &svfs_vnode_allocator; // because we only have one baby file system in our parent file system, they share the allocator
    // this function only sets the size
    slab_allocator_init(fs->vnode_allocator, sizeof(svfs_node_t)); // allocator for svfs_node which has the vnode to inode mapping

    // have to actually allocate the root node in memory in the svfs system
    svfs_node_t *root_node = (svfs_node_t *) slab_obj_alloc(&svfs_vnode_allocator);
    // initialize the svfs vnode
    root_node->vnode.vn_ops = &svfs_fsops; // TODO: check if this is correct
    root_node->inode.svi_number = svfs->svfs_super.svs_root_inode;
    root_node->dirtied_inode = 0;
    root_node->vn_fs = fs;
    root_node->vnode.vn_mode = DIRECTORY; // root is a directory
    fs->fs_root = &root_node->vnode;

    // add the root vnode to the list of vnodes in the virtual file system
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
    // mobj_create(&vn->vn_mobj, &vn->vn_mobj.mo_ops);
    svfs_node_t *svfs_node = (svfs_node_t *) vn;

    // for a given vnode, upon creation, we know the inode number, so we can read the inode from disk and populate the inode data (we dont init with the inode data)
    char buf[SV_BLOCK_SIZE];
    read_disk_block(svfs_node->inode.svi_number, buf);
    svfs_node->inode = *(svfs_inode_t *) buf;

    vn->vn_fs = fs;

    mobj_create(&vn->vn_mobj, &svfs_fsops);
    vn->vn_mobj.parent = vn;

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
    // get free inode 
    long inode_number = svfs->svfs_super.svs_free_inode;

    if (inode_number < SV_SUPER_BLOCK + 1 || inode_number > svfs->svfs_super.svs_num_inodes) {
        spinlock_unlock(&svfs->svfs_mutex);
        return -1; // no free inodes available
    }
    // read from disk the data blcok corres. to this inode number to get the next free inode
    char buf[SV_BLOCK_SIZE];
    read_disk_block(inode_number, buf);
    svfs_inode_t *inode = (svfs_inode_t *) buf;
    
    inode-> svi_number = inode_number;
    inode-> svi_count = 1; // we are allocating it, so count is 1
    svfs->svfs_super.svs_free_inode = inode->svi_un.svi_next_free; 
    inode-> svi_un.svi_size = 0; // new file, so size is 0
    
    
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
    /* Only directories hold dirents; never scan a regular file's data. */
    if (dir->vnode.vn_mode != DIRECTORY) {
        return -1;
    }

    if (namelen < 0 || namelen > NAME_LEN) {
        return -1;
    }

    long dirent_sz = (long) sizeof(dirent_t);
    // how many dirents we have in this inode (at this inode's level). how many children does it have
    long nentries = dir->inode.svi_un.svi_size / dirent_sz;
    long dirents_per_block = SV_BLOCK_SIZE / dirent_sz;

    char block[SV_BLOCK_SIZE];
    long scanned = 0;

    for (long b = 0; b < SV_NDIRECT_BLKS && scanned < nentries; b++) {
        // we loop up till number of direct blocks
        long blkno = dir->inode.svi_direct_blocks[b];
        if (blkno == -1) {
            continue;
        }

        read_disk_block(blkno, block);
        dirent_t *dirents = (dirent_t *) block;
        for (long i = 0; i < dirents_per_block && scanned < nentries;
             i++, scanned++) {
            dirent_t *de = &dirents[i];

            long j = 0;
            while (j < namelen && de->d_name[j] == name[j]) {
                j++;
            }
            if (j != namelen || de->d_name[namelen] != '\0') {
                continue;
            }

            /*
             * Materialize ent directly, inlining the work svfs_read_vnode would
             * do: pull the inode off disk, then set the vnode's fs/len/mode/ops
             * and its page-cache mobj. (Reuses `block` as scratch; we've already
             * captured d_ino, so clobbering the dirent buffer is fine.)
             */
            fs_t *fs = dir->vnode.vn_fs;
            ent->inode.svi_number = de->d_ino;

            read_disk_block(ent->inode.svi_number, block);
            ent->inode = *(svfs_inode_t *) block;

            ent->vnode.vn_fs = fs;
            ent->vnode.vn_len = ent->inode.svi_un.svi_size;

            ent->vnode.vn_mode = REGULAR;
            long first_blk = ent->inode.svi_direct_blocks[0];
            if (first_blk != -1) {
                read_disk_block(first_blk, block);
                long d_ino = ((dirent_t *) block)->d_ino;
                long lo = svfs_root->svfs_super.svs_root_inode;
                long hi = lo + svfs_root->svfs_super.svs_num_inodes;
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
 // when we need to check anything in cache, we have to go to mobj read
long svfs_read(vnode_t *vn, long pos, char *buf, long len) {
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
    mobj_t *mobj = &vn->vn_mobj;
    long num = mobj_write(mobj, pos, len, buf);
    // if we get -1, then we need to write to the disk through write_disk_block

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
    // get first free data block
    vfs_node_t *d = (svfs_node_t *) dir;
    fs_t *fs = dir->vn_fs;
    svfs_node_t tmp;

    /* 1. already exists? */
    if (svfs_find_dirent(d, name, namelen, &tmp) == 0) return -1;

    /* 2. free inode */
    long ino = svfs_alloc_inode(&svfs);
    if (ino == -1) return -1;

    /* 3. empty file inode */
    svfs_node_t *node = slab_obj_alloc(*fs->vnode_allocator);
    node->inode.svi_un.svi_size = 0;
    node->inode.svi_number = ino;
    node->inode.svi_count = 1;
    node->inode.svi_type = 0;                    // regular file
    for (int i = 0; i < SV_NDIRECT_BLKS; i++) node->inode.svi_direct_blocks[i] = -1;
    node->inode.svi_indirect_block = -1;
    node->dirtied_inode = 0;
    svfs_write_inode(&node->inode);

    /* 4. vnode */
    node->vnode.vn_fs = fs;
    node->vnode.vn_ops = &svfs_file_vops;
    node->vnode.vn_mode = REGULAR;
    node->vnode.vn_len = 0;
    mobj_create(&node->vnode.vn_mobj, &svfs_mobj_ops);
    node->vnode.vn_mobj.parent = &node->vnode;

    /* 5. append dirent to dir */
    long i   = d->inode.svi_un.svi_size / sizeof(dirent_t);   // next slot
    long blk = i / DIRENTS_PER_BLOCK;
    long off = (i % DIRENTS_PER_BLOCK) * sizeof(dirent_t);
    if (blk >= SV_NDIRECT_BLKS) return -1;

    char buf[SV_BLOCK_SIZE] = {0};
    if (off == 0) {                              // dir block full -> new block
        long nb = svfs_alloc_block();
        if (nb == -1) return -1;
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
    svfs_write_inode(&d->inode);

    /* 6. track + return */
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

    /* 1. already exists? */
    if (svfs_find_dirent(d, name, namelen, &tmp) == 0) return -1;

    /* 2. free inode */
    long ino = svfs_alloc_inode(&svfs);
    if (ino == -1) return -1;

    /* 3. empty file inode */
    svfs_node_t *node = slab_obj_alloc(*fs->vnode_allocator);
    node->inode.svi_un.svi_size = 0;
    node->inode.svi_number = ino;
    node->inode.svi_count = 1;
    node->inode.svi_type = 1;                    // directory
    for (int i = 0; i < SV_NDIRECT_BLKS; i++) node->inode.svi_direct_blocks[i] = -1;
    node->inode.svi_indirect_block = -1;
    node->dirtied_inode = 0;
    svfs_write_inode(&node->inode);

    /* 4. vnode */
    node->vnode.vn_fs = fs;
    node->vnode.vn_ops = &svfs_dir_vops;
    node->vnode.vn_mode = DIRECTORY;
    node->vnode.vn_len = 0;
    mobj_create(&node->vnode.vn_mobj, &svfs_mobj_ops);
    node->vnode.vn_mobj.parent = &node->vnode;

    /* 5. append dirent to dir */
    long i   = d->inode.svi_un.svi_size / sizeof(dirent_t);   // next slot
    long blk = i / DIRENTS_PER_BLOCK;
    long off = (i % DIRENTS_PER_BLOCK) * sizeof(dirent_t);
    if (blk >= SV_NDIRECT_BLKS) return -1;

    char buf[SV_BLOCK_SIZE] = {0};
    if (off == 0) {                              // dir block full -> new block
        long nb = svfs_alloc_block();
        if (nb == -1) return -1;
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
    svfs_write_inode(&d->inode);

    /* 6. track + return */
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

    /* 1. space for the result */
    svfs_node_t *node = slab_obj_alloc(*fs->vnode_allocator);

    /* 2. search dir; on match node is filled via read_vnode */
    if (svfs_find_dirent((svfs_node_t *) dir, name, namelen, node) < 0) {
        slab_obj_free(*fs->vnode_allocator, node);   // 3. not found
        return -1;
    }

    /* 4. track + return */
    list_link_init(&node->vnode.vn_link, &node->vnode);
    spinlock_lock(&fs->vnode_list_mutex);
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
    (svfs_node_t *) super_node = (svfs_node_t *) vnode;
    svfs_inode_t * inode = super_node->inode;
    int dirent_num = pos / sizeof(dirent_t);
    int block = dirent_num / SV_DIRENTS_PER_BLOCK; // which block are we in
    
    int offset = (pos % SV_DIRENTS_PER_BLOCK); 
    int byte_ind_of_dirent = offset * sizeof(dirent_t);

    if (block > (inode->svi_un.svi_size + SV_BLOCK_SIZE - 1 ) / SV_BLOCK_SIZE){
        return -1;
    }

    char buf[SV_BLOCK_SIZE];
    if (block < SV_NDIRECT_BLKS) {
        read_disk_blocks(super_node->inode->svi_direct_blocks[block], buf);
    } else {
        read_disk_blocks(super_node->inode->svi_indirect_blocks, buf);
        long index_of_block = buf[block - SV_NDIRECT_BLKS]
        read_disk_blocks(index_of_block, buf)
    }

    *d = (dirent *) buf[byte_ind_of_dirent];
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
    read_disk_block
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
    write_disk_block
    return -1;
}
