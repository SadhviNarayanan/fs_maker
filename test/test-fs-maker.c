/*
 * test-fs-maker.c
 * ----------------------------------------------------------------------------
 * Tests for the fs-maker, per instructions.md section 2.4. These tests do NOT
 * run the OS kernel; they read the raw disk image that fs-maker produced (the
 * file named by config.cfg, via the provided disk interface) and interpret the
 * bytes as SVFS structures to confirm the file system is well formed.
 *
 * The three required checks (instructions.md 2.4):
 *   1. The superblock, read back and interpreted as svfs_super_t, is coherent.
 *   2. Free inodes chain to one another, forming the inode free list.
 *   3. The data-block free list reaches every data block, and at least one data
 *      block is used to track the free blocks that do not fit in the superblock.
 *
 * Run from the repository root (config.cfg + sys/<image> must be reachable):
 *     make test-fs-maker && ./bin/test-fs-maker
 *
 * NOTE: these tests describe the *intended* on-disk layout. They cannot be run
 * against a correct image until fs-maker emits one; that is expected. Every
 * layout/encoding assumption is a named constant or a single clearly marked
 * function below, so it is trivial to adjust to the exact choices fs-maker made.
 * ----------------------------------------------------------------------------
 */

#include <stdio.h>
#include <string.h>

#include "svfs.h"
#include "sys/disk/disk.h"

/* ===========================================================================
 * LAYOUT / ENCODING ASSUMPTIONS  --  edit here if fs-maker differs
 * ===========================================================================
 * Disk geometry (from instructions.md 1.1 and the image size of 161 blocks):
 *   block 0            : superblock
 *   blocks 1 .. 32     : 32 inodes, ONE inode per 4096-byte block
 *   blocks 33 .. 160   : 128 data blocks
 */
#define NUM_BOOT_BLOCKS   0
#define NUM_SUPER_BLOCKS  1
#define NUM_INODES        32
#define NUM_DATA_BLOCKS   128

#define SUPER_IDX   (NUM_BOOT_BLOCKS)                                  /* 0   */
#define INODE_START (NUM_BOOT_BLOCKS + NUM_SUPER_BLOCKS)              /* 1   */
#define INODE_END   (INODE_START + NUM_INODES)                        /* 33  (exclusive) */
#define DATA_START  (INODE_END)                                       /* 33  */
#define DATA_END    (DATA_START + NUM_DATA_BLOCKS)                    /* 161 (exclusive) */

/*
 * Sentinel that terminates the inode free list / marks "no block". block 0 is
 * the superblock and can never be a valid inode or data index, so any value
 * that is not a valid index (<= 0 or out of range) is treated as the end.
 */
static int is_inode_idx(long b) { return b >= INODE_START && b < INODE_END; }
static int is_data_idx(long b)  { return b >= DATA_START  && b < DATA_END;  }

/*
 * Decode the overflow free-block list stored in a data block. The superblock
 * only has room for SV_NFBLKS_PER_NODE (30) entries; its final entry points to
 * a data block that lists the remaining free blocks (instructions.md 1.1, 2.1).
 *
 * ASSUMED ENCODING: the overflow block is a packed array of `long` free-block
 * indices, terminated by a sentinel (any value that is not a valid data index,
 * e.g. 0) or by the end of the block. If fs-maker instead prefixes the list
 * with a count, change ONLY this function.
 *
 * Returns the number of indices written into out[] (capacity out_cap).
 */
static long decode_overflow_block(long overflow_idx, long *out, long out_cap) {
    char buf[FRAME_LEN];
    read_disk_block(overflow_idx, buf);

    long *entries = (long *)buf;
    long max_entries = FRAME_LEN / (long)sizeof(long);
    long n = 0;
    for (long i = 0; i < max_entries && n < out_cap; ++i) {
        if (!is_data_idx(entries[i])) break; /* sentinel / end of list */
        out[n++] = entries[i];
    }
    return n;
}

/* ===========================================================================
 * tiny assertion harness
 * ===========================================================================
 */
static int g_checks = 0;
static int g_failures = 0;

static int check(int cond, const char *msg) {
    g_checks++;
    if (cond) {
        printf("    [ ok ] %s\n", msg);
    } else {
        printf("    [FAIL] %s\n", msg);
        g_failures++;
    }
    return cond;
}

/* ===========================================================================
 * TEST 1  --  superblock is coherent when read back (instructions.md 2.4.1)
 * ===========================================================================
 */
static void test_superblock(void) {
    printf("Test 1: superblock format round-trips as svfs_super_t\n");

    char buf[FRAME_LEN];
    read_disk_block(SUPER_IDX, buf);
    svfs_super_t *sb = (svfs_super_t *)buf;

    check(sb->svs_magic == SV_MAGIC_NO,
          "magic number equals SV_MAGIC_NO (134)");
    check(sb->svs_num_inodes == NUM_INODES,
          "svs_num_inodes equals 32");
    check(is_inode_idx(sb->svs_root_inode),
          "svs_root_inode is a valid inode index (1..32)");
    check(is_inode_idx(sb->svs_free_inode) || sb->svs_free_inode == 0,
          "svs_free_inode is a valid free-inode index (or 0 if full)");
    check(sb->svs_nfree >= 0 && sb->svs_nfree <= NUM_DATA_BLOCKS,
          "svs_nfree is within 0..128");
    check(sb->svs_version >= 1,
          "svs_version is set (>= 1)");

    /* Every superblock free-block slot must be a valid data index or an unused
     * (sentinel) slot; no slot may point outside the data region. */
    int slots_ok = 1;
    for (int j = 0; j < SV_NFBLKS_PER_NODE; ++j) {
        long e = sb->svs_free_blocks[j];
        if (!(is_data_idx(e) || e == 0 || e == -1)) { slots_ok = 0; break; }
    }
    check(slots_ok,
          "every svs_free_blocks[] slot is a data index or a sentinel");

    printf("\n");
}

/* ===========================================================================
 * TEST 2  --  free inodes chain to one another (instructions.md 2.4.2)
 * ===========================================================================
 * Walk the free-inode list starting at svs_free_inode, following each free
 * inode's svi_un.svi_next_free. The chain must stay in range, never revisit an
 * inode (no cycles), and terminate at a sentinel. The allocated root inode must
 * NOT appear in the chain (it was consumed to build "/" per 2.3).
 */
static void test_inode_free_list(void) {
    printf("Test 2: free inodes form the inode free list\n");

    char sbuf[FRAME_LEN];
    read_disk_block(SUPER_IDX, sbuf);
    svfs_super_t *sb = (svfs_super_t *)sbuf;
    long root = sb->svs_root_inode;

    char seen[NUM_INODES]; /* indexed by (inode_idx - INODE_START) */
    memset(seen, 0, sizeof(seen));

    int in_range = 1, no_cycle = 1, links_valid = 1;
    long count = 0;
    long cur = sb->svs_free_inode;

    while (is_inode_idx(cur)) {
        long slot = cur - INODE_START;
        if (seen[slot]) { no_cycle = 0; break; } /* revisited => cycle */
        seen[slot] = 1;
        count++;

        char ibuf[FRAME_LEN];
        read_disk_block(cur, ibuf);
        svfs_inode_t *in = (svfs_inode_t *)ibuf;

        long next = in->svi_un.svi_next_free;
        if (!(is_inode_idx(next) || next == 0 || next == -1)) {
            links_valid = 0; /* next pointer is neither a valid inode nor a sentinel */
            break;
        }
        cur = next;
    }
    if (is_inode_idx(cur) == 0 && cur != 0 && cur != -1) in_range = 0;

    check(count > 0,            "free-inode chain is non-empty");
    check(no_cycle,             "free-inode chain has no cycle");
    check(links_valid,          "each free inode's next pointer is a valid inode or sentinel");
    check(in_range,             "chain terminates at a sentinel (does not run off the inode region)");

    int root_free = is_inode_idx(root) ? seen[root - INODE_START] : 0;
    check(!root_free,           "root inode is NOT on the free list (it was allocated for \"/\")");

    /* With the root consumed, exactly NUM_INODES - 1 inodes should be free. */
    check(count == NUM_INODES - 1,
          "free-inode count equals 31 (32 inodes minus the allocated root)");

    printf("    (free inodes found: %ld)\n\n", count);
}

/* ===========================================================================
 * TEST 3  --  data-block free list reaches every data block, with overflow
 *             (instructions.md 2.4.3)
 * ===========================================================================
 * The superblock holds SV_NFBLKS_PER_NODE (30) entries. The first 29 are direct
 * free data blocks; the final (30th) entry references a data block that lists
 * the remaining free blocks. Together, the direct frees + the overflow bookkeep
 * block + the overflow-listed frees + any blocks already in use (the root dir's
 * data block) must cover all 128 data blocks exactly once.
 */
static void test_data_free_list(void) {
    printf("Test 3: data-block free list covers every data block (with overflow)\n");

    char sbuf[FRAME_LEN];
    read_disk_block(SUPER_IDX, sbuf);
    svfs_super_t *sb = (svfs_super_t *)sbuf;

    /* coverage[k] counts how many ways data block (DATA_START + k) is accounted
     * for; every block must end up covered exactly once. */
    int coverage[NUM_DATA_BLOCKS];
    memset(coverage, 0, sizeof(coverage));
    int dup = 0, oob = 0;

#define COVER(idx) do {                                   \
        long _i = (idx);                                  \
        if (!is_data_idx(_i)) { oob = 1; }                \
        else {                                            \
            int _k = (int)(_i - DATA_START);              \
            if (coverage[_k]++) dup = 1;                  \
        }                                                 \
    } while (0)

    /* (a) first 29 superblock entries: direct free blocks. */
    long free_count = 0;
    for (int j = 0; j < SV_NFBLKS_PER_NODE - 1; ++j) {
        long e = sb->svs_free_blocks[j];
        if (is_data_idx(e)) { COVER(e); free_count++; }
    }

    /* (b) the final (30th) entry must point to an overflow data block. */
    long overflow_idx = sb->svs_free_blocks[SV_NFBLKS_PER_NODE - 1];
    int have_overflow = is_data_idx(overflow_idx);
    check(have_overflow,
          "final svs_free_blocks[] entry references a data block (overflow list)");

    if (have_overflow) {
        COVER(overflow_idx); /* the overflow block itself is a USED data block */

        long extra[NUM_DATA_BLOCKS];
        long n = decode_overflow_block(overflow_idx, extra, NUM_DATA_BLOCKS);
        check(n > 0, "overflow block lists at least one free data block");
        for (long i = 0; i < n; ++i) { COVER(extra[i]); free_count++; }
    }

    /* (c) blocks already in use: the root directory's first data block. */
    long root = sb->svs_root_inode;
    if (is_inode_idx(root)) {
        char ibuf[FRAME_LEN];
        read_disk_block(root, ibuf);
        svfs_inode_t *rin = (svfs_inode_t *)ibuf;
        long rblk = rin->svi_direct_blocks[0];
        if (is_data_idx(rblk)) COVER(rblk); /* root dir data: used, not free */
    }

    check(!oob, "no free-list entry points outside the data region");
    check(!dup, "no data block is referenced more than once");

    int missing = 0, first_missing = -1;
    for (int k = 0; k < NUM_DATA_BLOCKS; ++k) {
        if (coverage[k] == 0) { missing++; if (first_missing < 0) first_missing = k; }
    }
    check(missing == 0,
          "every data block (33..160) is accounted for exactly once");
    if (missing) {
        printf("    (missing %d blocks; first uncovered = block %d)\n",
               missing, DATA_START + first_missing);
    }

    printf("    (free data blocks reachable: %ld of %d)\n\n",
           free_count, NUM_DATA_BLOCKS);
#undef COVER
}

int main(void) {
    if (disk_init() != 0) {
        fprintf(stderr, "disk_init failed: is config.cfg present and the image built?\n");
        return 2;
    }

    printf("=== fs-maker tests (instructions.md 2.4) ===\n\n");
    test_superblock();
    test_inode_free_list();
    test_data_free_list();

    printf("=== %d checks, %d fail%s ===\n",
           g_checks, g_failures, g_failures == 1 ? "ure" : "ures");
    return g_failures == 0 ? 0 : 1;
}
