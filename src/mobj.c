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
 // just checks in cache in memory
void mobj_find_pframe(mobj_t *o, long pagenum, pframe_t **pfp) {
    *pfp = NULL;
    spinlock_lock(&o->mo_mutex);
    for (list_link_t *i = o->mo_pframes.head; i != NULL; i = i -> next) {
        pframe_t *pf = i->parent; // NOTE: we are choosing to store the pframe as the parent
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
 // calls find pframe
 // if that doesnt work out, it calls mobj readpframe
void mobj_get_pframe(mobj_t *o, long pagenum, pframe_t **pfp) {

    mobj_find_pframe(o, pagenum, pfp);
    if (*pfp == NULL) {
        spinlock_lock(&o->mo_mutex);
        o->mo_ops.read_pframe(o, pagenum, pfp); // vnode -> svfs_read_pframe loads it from disk
        if (*pfp == NULL) {
            spinlock_unlock(&o->mo_mutex);
            return; // file has no block for this page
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
    long done = 0; // bytes copied into buf so far
    while (done < len) {
        pframe_t *pfp = NULL;
        mobj_get_pframe(o, (pos + done) / FRAME_LEN, &pfp); // next frame we need
        if (pfp == NULL) {
            return done; // read as much as we could
        }
        // copy from where we are in this frame until the frame ends or we're done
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
    long done = 0; // bytes copied out of buf so far
    while (done < len) {
        pframe_t *pfp = NULL;
        // next frame we need (loaded, so we keep the bytes we don't overwrite)
        mobj_get_pframe(o, (pos + done) / FRAME_LEN, &pfp);
        if (pfp == NULL) {
            return done; // wrote as much as we could
        }
        // copy from where we are in this frame until the frame ends or we're done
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
    // walk every cached frame (page numbers can have gaps, so don't look them up by index)
    spinlock_lock(&o->mo_mutex);
    for (list_link_t *i = o->mo_pframes.head; i != NULL; i = i->next) {
        pframe_t *pfp = i->parent;
        o->mo_ops.write_pframe(o, pfp); // vnode -> svfs_write_pframe puts it on disk
    }
    spinlock_unlock(&o->mo_mutex);
}
