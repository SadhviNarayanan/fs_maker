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
    // We keep our own copy of the ops, and start with no frames in memory.
    o->mo_ops = *ops;
    list_init(&o->mo_pframes);
    spinlock_init(&o->mo_mutex);

    o->parent = NULL;
}

/*
 * TODO: implement me!
 *
 * Hints:
 *   - in this function, where do we search for frame?
 *   - if we don't find the frame, set the pfp to NULL
 */
void mobj_find_pframe(mobj_t *o, long pagenum, pframe_t **pfp) {
    // We only look at the frames already in memory; nothing is read from disk.
    *pfp = NULL;
    spinlock_lock(&o->mo_mutex);
    for (list_link_t *i = o->mo_pframes.head; i != NULL; i = i -> next) {
        pframe_t *pf = i->parent; // each list link's parent is its pframe
        if (pf->pf_pagenum == pagenum) {
            *pfp = pf;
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
void mobj_get_pframe(mobj_t *o, long pagenum, pframe_t **pfp) {
    // If the frame is already in memory, we use it. Otherwise we read it from
    // disk and add it to our list of frames.
    mobj_find_pframe(o, pagenum, pfp);
    if (*pfp == NULL) {
        spinlock_lock(&o->mo_mutex);
        o->mo_ops.read_pframe(o, pagenum, pfp); // goes through the vnode to svfs_read_pframe
        if (*pfp == NULL) {
            spinlock_unlock(&o->mo_mutex);
            return; // the file has no block for this page
        }

        list_link_init(&(*pfp)->pf_link, *pfp);
        list_insert_back(&o->mo_pframes, &(*pfp)->pf_link);

        (*pfp)->pf_pagenum = pagenum;
        (*pfp)->pf_addr = (*pfp)->bytes; // where this frame's data lives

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
    long done = 0; // how many bytes we've read into buf so far
    while (done < len) {
        pframe_t *pfp = NULL;
        mobj_get_pframe(o, (pos + done) / FRAME_LEN, &pfp); // the frame holding our next byte
        if (pfp == NULL) {
            return done; // read as much as we could
        }
        // Copy from where we are in this frame until the frame ends or we're done.
        for (long j = (pos + done) % FRAME_LEN; j < FRAME_LEN && done < len; ++j) {
            buf[done++] = pfp->bytes[j];
        }
    }
    return done;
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
    long done = 0; // how many bytes of buf we've written so far
    while (done < len) {
        pframe_t *pfp = NULL;
        // The frame holding our next byte. We load it from disk so the bytes we
        // don't overwrite stay the same.
        mobj_get_pframe(o, (pos + done) / FRAME_LEN, &pfp);
        if (pfp == NULL) {
            return done; // wrote as much as we could
        }
        // Copy from where we are in this frame until the frame ends or we're done.
        for (long j = (pos + done) % FRAME_LEN; j < FRAME_LEN && done < len; ++j) {
            pfp->bytes[j] = buf[done++];
        }
    }
    return done;
}

/*
 * TODO: implement me!
 *
 * Hints:
 *   - make sure that disk is up to date in the places that we care about!
 */
void mobj_flush(mobj_t *o) {
    // Write every frame we have in memory back to disk. We walk the list itself
    // because the page numbers in it can have gaps.
    spinlock_lock(&o->mo_mutex);
    for (list_link_t *i = o->mo_pframes.head; i != NULL; i = i->next) {
        pframe_t *pfp = i->parent;
        o->mo_ops.write_pframe(o, pfp); // goes through the vnode to svfs_write_pframe
    }
    spinlock_unlock(&o->mo_mutex);
}
