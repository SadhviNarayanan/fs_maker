// tests for fs-maker (instructions 2.4)
// reads back the disk image and checks the superblock, inode free list,
// and data block free list make sense.
//
// build + run from repo root:
//   make test-fs-maker && ./bin/test-fs-maker

#include <stdio.h>
#include <string.h>

#include "svfs.h"
#include "sys/disk/disk.h"

// layout: block 0 = superblock, blocks 1..32 = inodes (one per block),
// blocks 33..160 = 128 data blocks
#define NUM_INODES      32
#define NUM_DATA_BLOCKS 128
#define SUPER_IDX       0
#define INODE_START     1
#define INODE_END       (INODE_START + NUM_INODES)   // 33
#define DATA_START      INODE_END                    // 33
#define DATA_END        (DATA_START + NUM_DATA_BLOCKS) // 161

static int is_inode(long b) { return b >= INODE_START && b < INODE_END; }
static int is_data(long b)  { return b >= DATA_START  && b < DATA_END;  }

static int checks = 0, fails = 0;

static void check(int ok, const char *msg) {
    checks++;
    if (!ok) fails++;
    printf("  [%s] %s\n", ok ? "ok" : "FAIL", msg);
}

// the superblock only fits 30 free-block entries; the last one points to a
// data block holding the rest. read that block back as an array of longs and
// collect the valid data-block numbers (stop at the first 0 / bad entry).
static long read_overflow(long blk, long *out) {
    char buf[FRAME_LEN];
    read_disk_block(blk, buf);
    long *vals = (long *) buf;
    long n = 0;
    for (long i = 0; i < FRAME_LEN / (long) sizeof(long); i++) {
        if (!is_data(vals[i])) break;
        out[n++] = vals[i];
    }
    return n;
}

// test 1: superblock reads back correctly
static void test_super(void) {
    printf("superblock:\n");
    char buf[FRAME_LEN];
    read_disk_block(SUPER_IDX, buf);
    svfs_super_t *sb = (svfs_super_t *) buf;

    check(sb->svs_magic == SV_MAGIC_NO, "magic is 134");
    check(sb->svs_num_inodes == NUM_INODES, "32 inodes");
    check(is_inode(sb->svs_root_inode), "root inode in range");
    check(is_inode(sb->svs_free_inode), "first free inode in range");
    check(sb->svs_nfree >= 0 && sb->svs_nfree <= NUM_DATA_BLOCKS, "nfree in range");
    check(sb->svs_version >= 1, "version set");
}

// test 2: free inodes chain to each other
static void test_inode_list(void) {
    printf("inode free list:\n");
    char buf[FRAME_LEN];
    read_disk_block(SUPER_IDX, buf);
    svfs_super_t *sb = (svfs_super_t *) buf;
    long root = sb->svs_root_inode;

    char seen[NUM_INODES] = {0};
    long count = 0, cur = sb->svs_free_inode;
    int cycle = 0;

    while (is_inode(cur)) {
        if (seen[cur - INODE_START]) { cycle = 1; break; }
        seen[cur - INODE_START] = 1;
        count++;

        read_disk_block(cur, buf);
        cur = ((svfs_inode_t *) buf)->svi_un.svi_next_free;
    }

    check(count > 0, "chain is non-empty");
    check(!cycle, "chain has no loop");
    check(!seen[root - INODE_START], "root inode is not free");
    check(count == NUM_INODES - 1, "31 free inodes (32 minus root)");
}

// test 3: free block list reaches every data block, using at least one
// overflow block for the ones that don't fit in the superblock
static void test_block_list(void) {
    printf("data block free list:\n");
    char buf[FRAME_LEN];
    read_disk_block(SUPER_IDX, buf);
    svfs_super_t *sb = (svfs_super_t *) buf;

    int seen[NUM_DATA_BLOCKS] = {0};
    long free_blocks = 0;

    // first 29 entries are plain free blocks
    for (int i = 0; i < SV_NFBLKS_PER_NODE - 1; i++) {
        long b = sb->svs_free_blocks[i];
        if (is_data(b)) { seen[b - DATA_START]++; free_blocks++; }
    }

    // last entry points to the overflow block
    long overflow = sb->svs_free_blocks[SV_NFBLKS_PER_NODE - 1];
    check(is_data(overflow), "last superblock entry points to a data block");

    if (is_data(overflow)) {
        seen[overflow - DATA_START]++;             // the overflow block is in use
        long extra[NUM_DATA_BLOCKS];
        long n = read_overflow(overflow, extra);
        check(n > 0, "overflow block lists more free blocks");
        for (long i = 0; i < n; i++) {
            if (is_data(extra[i])) { seen[extra[i] - DATA_START]++; free_blocks++; }
        }
    }

    // root directory's data block is used, not free
    long root = sb->svs_root_inode;
    if (is_inode(root)) {
        read_disk_block(root, buf);
        long rblk = ((svfs_inode_t *) buf)->svi_direct_blocks[0];
        if (is_data(rblk)) seen[rblk - DATA_START]++;
    }

    int missing = 0, dup = 0;
    for (int i = 0; i < NUM_DATA_BLOCKS; i++) {
        if (seen[i] == 0) missing++;
        if (seen[i] > 1)  dup++;
    }
    check(dup == 0, "no block listed twice");
    check(missing == 0, "every data block accounted for");
    printf("  (%ld free blocks)\n", free_blocks);
}

int main(void) {
    if (disk_init() != 0) {
        printf("disk_init failed -- is config.cfg set and the image built?\n");
        return 2;
    }

    test_super();
    test_inode_list();
    test_block_list();

    printf("\n%d checks, %d failed\n", checks, fails);
    return fails ? 1 : 0;
}
