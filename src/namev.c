#include "vfs.h"
#include "vnode.h"

/*
 * TODO: implement me!
 */
long namev_lookup(vnode_t *dir, const char *name, long namelen,
                  vnode_t **out) {
    we need to go to vnode ops -> lookup (gets all inputs)
}

/*
 * TODO: implement me!
 */
long namev_open(vnode_t *base, const char *path, vnode_t **res_vnode) {
    return -1;
    this is a traversal.
    create a path that obeys this guy, point res_vnode to it. 
    to create the path, mkdir if loopkup shows it isnt there otherwise mkdir each const char between the / and then in the last guy mknod. 
}

/*
 * TODO: implement me!
 */
long namev_get_child(vnode_t *base, const char *name, long namelen,
                     vnode_t **out) {
    //go through all of bases' children by finding the lookup  and then traverse through all of them and then end up returning out pointing to that 
                        // do this for 1 level

}

/*
 * TODO: implement me!
 */
long namev_get_parent(vnode_t *base, vnode_t **out) {
     vnode has a parent and then just return the parent? 
}

/*
 * TODO: implement me!
 */
long namev_is_descendent(vnode_t *a, vnode_t *b) {
    // do this traversal to find if b is child of a. look through the a's dirrents (all of them ) and keep traversing till u either run out or find b 
}
