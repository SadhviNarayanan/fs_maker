CC = cc
CFLAGS = -std=c99 -Wall -Wextra -I include -I .

empty-iso:
	dd if=/dev/zero bs=4096 count=161 > sys/empty-fs.iso

# Build the disk image maker and write sys/empty-fs.iso:
#   make fs
fs-maker: src/fs-maker.c include/svfs.h
	$(CC) $(CFLAGS) src/fs-maker.c -o bin/fs-maker

fs: fs-maker
	./bin/fs-maker

test-fs-maker: test/test-fs-maker.c sys/disk/disk.c
	$(CC) $(CFLAGS) test/test-fs-maker.c sys/disk/disk.c -o bin/test-fs-maker

# Objects the whole-file-system tests link against.
FS_SRCS = src/svfs.c src/mobj.c src/namev.c src/vnode.c src/slab_allocator.c \
          sys/disk/disk.c sys/mem/mem.c \
          util/list.c util/spinlock.c util/string.c

test-fs: test/test-fs.c $(FS_SRCS)
	$(CC) $(CFLAGS) test/test-fs.c $(FS_SRCS) -o bin/test-fs

clean:
	rm -f bin/*
