#include <stdio.h>
#include <string.h>
#include "svfs.h"


#define BLOCK_SIZE 4096
#define NUM_BOOT_BLOCKS 0
#define SUPER_BLOCKS 1
#define NUM_INODES 32
#define NUM_DATA_BLOCKS 128

int disk [NUM_DATA_BLOCKS + SUPER_BLOCKS + NUM_BOOT_BLOCKS + NUM_INODES][BLOCK_SIZE];

void main(void) {
    int i=0;
    for ( i = 0; i<NUM_BOOT_BLOCKS; ++i){
        disk[i] = NULL;
    }
    // i = at the end of boot blocks 
    // init spuer blocks 

    for ( i = i; i<NUM_BOOT_BLOCKS + SUPER_BLOCKS; ++i){
        (* svfs_super_t) super_block = (svfs_super_t) disk[i];

        super_block->svs_magic = SV_MAGIC_NO;
        super_block->svs_free_inode = NUM_BOOT_BLOCKS + SUPER_BLOCKS;
        super_block->svs_nfree = NUM_DATA_BLOCKS;
        // 
        for (int j = 0; j < SV_NFBLKS_PER_NODE; ++j) {
            super_block->svs_free_blocks[j] = NUM_BOOT_BLOCKS + SUPER_BLOCKS + NUM_INODES + j;
        }

        long len_list = BLOCK_SIZE / sizeof(long)

        long list_free_blocks[len_list];
        for (int j = 0; j < NUM_DATA_BLOCKS - SV_NFBLKS_PER_NODE; ++j) {
            list_free_blocks[j] = j + NUM_BOOT_BLOCKS + SUPER_BLOCKS + NUM_INODES + SV_NFBLKS_PER_NODE;
        }

        disk[SUPER_BLOCKS + NUM_BOOT_BLOCKS + NUM_INODES + SV_NFBLKS_PER_NODE] = list_free_blocks; // TODO: come back to issue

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
        inode->svi_indirect_block = -1; // this needs to be a valid pointer to a free block
    }
}