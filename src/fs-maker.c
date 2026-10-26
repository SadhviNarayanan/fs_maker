#include <stdio.h>
#include <string.h>
#include "svfs.h"
#include "dirent.h"

/*
 * FS Maker: builds an empty System V file system image in sys/empty-fs.iso.
 *
 * Our disk layout (one 4096-byte block each):
 *   block 0       superblock
 *   blocks 1-32   inodes (an inode's number is also its block number)
 *   blocks 33-160 data blocks (block 33 holds the root directory)
 */

#define BLOCK_SIZE 4096
#define NUM_BOOT_BLOCKS 0
#define SUPER_BLOCKS 1
#define NUM_INODES 32
#define NUM_DATA_BLOCKS 128

// We build the whole image in memory first, then write it to disk in one go.
char disk [NUM_DATA_BLOCKS + SUPER_BLOCKS + NUM_BOOT_BLOCKS + NUM_INODES][BLOCK_SIZE];

int main(void) {
    // Boot blocks are left empty (we have none, but we zero them if we did).
    int i=0;
    for ( i = 0; i<NUM_BOOT_BLOCKS; ++i){
        for (int j = 0; j < BLOCK_SIZE; ++j) {
            disk[i][j] = 0;
        }
    }

    // Superblock. i now sits right after the boot blocks.
    for ( i = i; i<NUM_BOOT_BLOCKS + SUPER_BLOCKS; ++i){
        svfs_super_t *super_block = (svfs_super_t *) disk[i];

        super_block->svs_magic = SV_MAGIC_NO;
        // The root takes the first inode, so the first free inode is the one after it.
        super_block->svs_free_inode = NUM_BOOT_BLOCKS + SUPER_BLOCKS + 1;
        // The root directory takes the first data block, so one fewer is free.
        super_block->svs_nfree = NUM_DATA_BLOCKS - 1;

        // The superblock only has room to track 30 free blocks. We use the
        // first 29 slots for free blocks, starting after the root's block...
        for (int j = 0; j < SV_NFBLKS_PER_NODE - 1; ++j) {
            super_block->svs_free_blocks[j] = NUM_BOOT_BLOCKS + SUPER_BLOCKS + NUM_INODES + 1 + j;
        }
        // ...and the last slot refers to the data block that holds the rest of
        // the free list. That block is itself free: it gets handed out last,
        // once every entry in it has been used.
        super_block->svs_free_blocks[SV_NFBLKS_PER_NODE - 1] = NUM_BOOT_BLOCKS + SUPER_BLOCKS + NUM_INODES + SV_NFBLKS_PER_NODE;

        // The free list block is just an array of block numbers (longs).
        long len_list = BLOCK_SIZE / sizeof(long);

        // Fill in the rest of the free list, ending it with -1.
        long *list_free_blocks = (long *) disk[SUPER_BLOCKS + NUM_BOOT_BLOCKS + NUM_INODES + SV_NFBLKS_PER_NODE];
        int j = 0;
        for (j = 0; j < NUM_DATA_BLOCKS - SV_NFBLKS_PER_NODE - 1 && j < len_list - 1; ++j) {
            list_free_blocks[j] = j + NUM_BOOT_BLOCKS + SUPER_BLOCKS + NUM_INODES + SV_NFBLKS_PER_NODE + 1;
        }
        list_free_blocks[j] = -1;

        super_block->svs_root_inode = NUM_BOOT_BLOCKS + SUPER_BLOCKS;
        super_block->svs_num_inodes = NUM_INODES;

        super_block->svs_version = 1;

    }

    // Inodes. Free inodes form a list: each one refers to the next free inode.
    for ( i = i; i<NUM_BOOT_BLOCKS + SUPER_BLOCKS + NUM_INODES; ++i){
        svfs_inode_t *inode = (svfs_inode_t *) disk[i];
        if (i == NUM_BOOT_BLOCKS + SUPER_BLOCKS + NUM_INODES - 1) {
            inode->svi_un.svi_next_free = -1; // the last inode ends the list
        } else {
            inode->svi_un.svi_next_free = i + 1;
        }
        inode->svi_number = i;
        inode->svi_count = 0; // nothing refers to a free inode yet
        for (int j = 0; j < SV_NDIRECT_BLKS; ++j) {
            inode->svi_direct_blocks[j] = -1;
        }
        // We only take an indirect block once a file outgrows its direct blocks.
        inode->svi_indirect_block = -1;

        // The root directory (/) is the first inode and is in use, so its union
        // holds a size instead of a next-free pointer. Its data lives in the
        // first data block, which starts with the "." and ".." entries.
        if (i == NUM_BOOT_BLOCKS + SUPER_BLOCKS) {
            inode->svi_un.svi_size = 2 * sizeof(dirent_t);
            inode->svi_count = 1;
            inode->svi_direct_blocks[0] = NUM_BOOT_BLOCKS + SUPER_BLOCKS + NUM_INODES;

            dirent_t *root_dirents = (dirent_t *) disk[NUM_BOOT_BLOCKS + SUPER_BLOCKS + NUM_INODES];
            root_dirents[0].d_ino = i;
            root_dirents[0].d_off = sizeof(dirent_t);
            root_dirents[0].d_name[0] = '.';
            root_dirents[0].d_name[1] = '\0';
            root_dirents[1].d_ino = i; // the root is its own parent
            root_dirents[1].d_off = 2 * sizeof(dirent_t);
            root_dirents[1].d_name[0] = '.';
            root_dirents[1].d_name[1] = '.';
            root_dirents[1].d_name[2] = '\0';
        }
    }

    // Write the finished image out to disk.
    FILE *out = fopen("sys/empty-fs.iso", "wb");
    if (!out) {
        fprintf(stderr, "Could not open sys/empty-fs.iso...\n");
        return 1;
    }
    long total = NUM_DATA_BLOCKS + SUPER_BLOCKS + NUM_BOOT_BLOCKS + NUM_INODES;
    if (fwrite(disk, BLOCK_SIZE, total, out) != total) {
        fprintf(stderr, "Error writing disk image...\n");
        fclose(out);
        return 1;
    }
    fclose(out);
    return 0;
}
