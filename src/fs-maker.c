#include <stdio.h>
#include <string.h>
#include "svfs.h"
#include "dirent.h"


#define BLOCK_SIZE 4096
#define NUM_BOOT_BLOCKS 0
#define SUPER_BLOCKS 1
#define NUM_INODES 32
#define NUM_DATA_BLOCKS 128

char disk [NUM_DATA_BLOCKS + SUPER_BLOCKS + NUM_BOOT_BLOCKS + NUM_INODES][BLOCK_SIZE];

int main(void) {
    int i=0;
    for ( i = 0; i<NUM_BOOT_BLOCKS; ++i){
        for (int j = 0; j < BLOCK_SIZE; ++j) {
            disk[i][j] = 0;
        }
    }
    // i = at the end of boot blocks 
    // init spuer blocks 

    for ( i = i; i<NUM_BOOT_BLOCKS + SUPER_BLOCKS; ++i){
        svfs_super_t *super_block = (svfs_super_t *) disk[i];

        super_block->svs_magic = SV_MAGIC_NO;
        super_block->svs_free_inode = NUM_BOOT_BLOCKS + SUPER_BLOCKS + 1; // first inode is root
        super_block->svs_nfree = NUM_DATA_BLOCKS - 1; // first data block is the root dir
        // slots [0, N-2] are free blocks, starting after the root dir block
        for (int j = 0; j < SV_NFBLKS_PER_NODE - 1; ++j) {
            super_block->svs_free_blocks[j] = NUM_BOOT_BLOCKS + SUPER_BLOCKS + NUM_INODES + 1 + j;
        }
        // last slot points to the block holding the rest of the free list
        // (that block is free too, hand it out once its entries are used up)
        super_block->svs_free_blocks[SV_NFBLKS_PER_NODE - 1] = NUM_BOOT_BLOCKS + SUPER_BLOCKS + NUM_INODES + SV_NFBLKS_PER_NODE;

        long len_list = BLOCK_SIZE / sizeof(long);

        // write the rest of the free list directly into its disk block, -1 terminated
        long *list_free_blocks = (long *) disk[SUPER_BLOCKS + NUM_BOOT_BLOCKS + NUM_INODES + SV_NFBLKS_PER_NODE];
        int j = 0;
        for (j = 0; j < NUM_DATA_BLOCKS - SV_NFBLKS_PER_NODE - 1 && j < len_list - 1; ++j) {
            list_free_blocks[j] = j + NUM_BOOT_BLOCKS + SUPER_BLOCKS + NUM_INODES + SV_NFBLKS_PER_NODE + 1;
        }
        list_free_blocks[j] = -1;

        super_block->svs_root_inode = NUM_BOOT_BLOCKS + SUPER_BLOCKS;
        super_block->svs_num_inodes = NUM_INODES;

        super_block->svs_version = 1; // TODO

    }

    for ( i = i; i<NUM_BOOT_BLOCKS + SUPER_BLOCKS + NUM_INODES; ++i){
        svfs_inode_t *inode = (svfs_inode_t *) disk[i];
        if (i == NUM_BOOT_BLOCKS + SUPER_BLOCKS + NUM_INODES - 1) {
            inode->svi_un.svi_next_free = -1; // last inode points to nothing
        } else {
            inode->svi_un.svi_next_free = i + 1;
        }
        inode->svi_number = i;
        inode->svi_count = 0; // ??? why
        for (int j = 0; j < SV_NDIRECT_BLKS; ++j) {
            inode->svi_direct_blocks[j] = -1;
        }
        inode->svi_indirect_block = -1; // allocated from the free list once a file outgrows its direct blocks

        // root is in use: dir in the first data block holding "." and ".."
        // (size shares the union with next_free)
        if (i == NUM_BOOT_BLOCKS + SUPER_BLOCKS) {
            inode->svi_un.svi_size = 2 * sizeof(dirent_t);
            inode->svi_count = 1;
            inode->svi_direct_blocks[0] = NUM_BOOT_BLOCKS + SUPER_BLOCKS + NUM_INODES;

            dirent_t *root_dirents = (dirent_t *) disk[NUM_BOOT_BLOCKS + SUPER_BLOCKS + NUM_INODES];
            root_dirents[0].d_ino = i;
            root_dirents[0].d_off = sizeof(dirent_t);
            root_dirents[0].d_name[0] = '.';
            root_dirents[0].d_name[1] = '\0';
            root_dirents[1].d_ino = i; // root's parent is itself
            root_dirents[1].d_off = 2 * sizeof(dirent_t);
            root_dirents[1].d_name[0] = '.';
            root_dirents[1].d_name[1] = '.';
            root_dirents[1].d_name[2] = '\0';
        }
    }

    // write the whole image out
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