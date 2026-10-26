empty-iso:
	dd if=/dev/zero bs=4096 count=161 > sys/empty-fs.iso

# TODO: add your compilation settings here!
CC = cc
CFLAGS = -Wall -Iinclude -I.

fs-maker: src/fs-maker.c include/svfs.h
	$(CC) $(CFLAGS) src/fs-maker.c -o bin/fs-maker

fs: fs-maker
	./bin/fs-maker

clean:
	rm -f bin/*
