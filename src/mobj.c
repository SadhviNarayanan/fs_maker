#include "mobj.h"

#include "pframe.h"
#include "util/string.h"

/*
 * TODO: implement me!
 *
 * Hints:
 *   - when we write the ops, we want to make sure that we copy the value
 *     of the parameters into the space that we've been provided
 */
void mobj_create(mobj_t *o, mobj_ops_t *ops) {
    o->mo_ops = *ops;
    list_init(o->mo_frames);
    spinlock_init(o->mo_mutex);

    o->parent = NULL;
}

/*
 * TODO: implement me!
 *
 * Hints:
 *   - in this function, where do we search for frame?
 *   - if we don't find the frame, set the pfp to NULL
 */
 // just checks in cache in memory
void mobj_find_pframe(mobj_t *o, long pagenum, pframe_t **pfp) {
    *pfp = NULL;
    spinlock_lock(&o->mo_mutex);
    for (auto i = o->mo_pframes.head; i != NULL; i = i -> next) { 
        if (i->pagenum == pagenum) {
            *pfp = i->parent; // NOTE: we are choosing to store the pframe as the parent
            spinlock_unlock(&o->mo_mutex);
            return;
        }
    }
    spinlock_unlock(&o->mo_mutex);
    return;
}

/*
 * TODO: implement me!
 *
 * Hints:
 *   - the frame might be in our list already...
 *   - we have access to a function to read the pframe from disk!
 *   - check how we get data from disk in sys/disk/disk.{h,c}...
 */
 // calls find pframe
 // if that doesnt work out, it calls mobj readpframe
void mobj_get_pframe(mobj_t *o, long pagenum, pframe_t **pfp) {

    mobj_find_pframe(o, pagenum, pfp);
    if (*pfp == NULL) {
        spinlock_lock(&o->mo_mutex);
        mobj->mobj_ops->readpframe(...)
        
        list_link_init(*pfp->pf_link, *pfp);
        list_insert_back(&o->mo_pframes, *pfp->pf_link);

        *pfp->pf_pagenum = pagenum;
        *pfp->pf_addr = *pfp; // TODO: come back

        spinlock_unlock(&o->mo_mutex);
    }
}


/*
 * TODO: implement me!
 *
 * Hints:
 *   - pos describes where to read from in terms of bytes
 *   - len is the maximum number of bytes to read... when can we not read all
 *     of the way up to len?
 *   - save what we read to buf
 */
long mobj_read(mobj_t *o, long pos, long len, char *buf) {
    
    

    // (pos % 4096 + len + (4096-1)) / 4096
    int num_frames = (pos % FRAME_LEN + len + (FRAME_LEN - 1)) / FRAME_LEN;

    // POS / FRAME_LEN gives us page frame num to start at in mobj page frame list
    int start_frame = pos / FRAME_LEN;

    // loop until the formula abova (line 85)

    // each time we translate from pframe to buf all of pframes buf except first and last (which may be partial reads)
        // on the first - FRAME_LEN - (pos % FRAME_LEN)
        // on the last - 
    for (int i = 0; i < num_frames; ++i) {
        pframe_t *pfp;
        *pfp = NULL;
        mobj_get_pframe(o, pos / FRAME_LEN, &pfp);
        if (pfp == NULL) {
            return -1;
        }
        if (i == 0) {
            // first frame
            int first_frame_offset = pos % FRAME_LEN;
            int first_frame_bytes;
            if (first_frame_offset + len < FRAME_LEN) {
                first_frame_bytes = first_frame_offset + len;
            } else {
                first_frame_bytes = FRAME_LEN;
            }
            for (int j = first_frame_offset; j < first_frame_bytes; ++j) {
                buf[j] = pfp->bytes[j];
            }
        } else if (i == num_frames - 1) {
            // last frame
            int last_frame_bytes = (len - (4096 - (pos % FRAME_LEN))) % FRAME_LEN; // total_bytes_to_read - how much we read in first frame
            for (int j = 0; j < last_frame_bytes; ++j) {
                buf[j] = pfp->bytes[j];
            }
        } else {
            // middle frames
            for (int j = 0; j < FRAME_LEN; ++j) {
                buf[j] = pfp->bytes[j];
            }
        }
    }

    return len;
}

/*
 * TODO: implement me!
 *
 * Hints:
 *   - pos describes where to write to in terms of bytes
 *   - len is the maximum number of bytes to write... when can we not read all
 *     of the way up to len?
 *   - save what we read to buf
 */
long mobj_write(mobj_t *o, long pos, long len, const char *buf) {
     

    // (pos % 4096 + len + (4096-1)) / 4096
    int num_frames = (pos % FRAME_LEN + len + (FRAME_LEN - 1)) / FRAME_LEN;

    // POS / FRAME_LEN gives us page frame num to start at in mobj page frame list
    int start_frame = pos / FRAME_LEN;

    // loop until the formula abova (line 85)

    // each time we translate from pframe to buf all of pframes buf except first and last (which may be partial reads)
        // on the first - FRAME_LEN - (pos % FRAME_LEN)
        // on the last - 
    for (int i = 0; i < num_frames; ++i) {
        pframe_t *pfp;
        mobj_find_pframe(o, start_frame + i, &pfp);
        if (pfp == NULL) {
            return -1;
        }
        if (i == 0) {
            // first frame
            int first_frame_offset = pos % FRAME_LEN;
            int first_frame_bytes;
            if (first_frame_offset + len < FRAME_LEN) {
                first_frame_bytes = first_frame_offset + len;
            } else {
                first_frame_bytes = FRAME_LEN;
            }
            for (int j = first_frame_offset; j < first_frame_bytes; ++j) {
                pfp->bytes[j] = buf[j];
            }
        } else if (i == num_frames - 1) {
            // last frame
            int last_frame_bytes = (len - (4096 - (pos % FRAME_LEN))) % FRAME_LEN; // total_bytes_to_read - how much we read in first frame
            for (int j = 0; j < last_frame_bytes; ++j) {
                pfp->bytes[j] = buf[j];
            }
        } else {
            // middle frames
            for (int j = 0; j < FRAME_LEN; ++j) {
                pfp->bytes[j] = buf[j];
            }
        }
    }

    return len;
}

/*
 * TODO: implement me!
 *
 * Hints:
 *   - make sure that disk is up to date in the places that we care about!
 */
void mobj_flush(mobj_t *o) {
    for(int i = 0; i < o->mo_pframes.size; ++i) {
        pframe_t *pfp;
        *pfp = NULL;
        mobj_find_pframe(o, i, &pfp);
        if (pfp == NULL) {
            return;
        }
        mobj->mobj_ops->write_pframe(...)
    }
}
