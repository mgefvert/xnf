/* Exercise the Newlib allocator, read-only streams, EOF and per-process errno. */
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

static int print(const char *text)
{
    size_t length = strlen(text);
    return write(1, text, length) == (ssize_t)length ? 0 : 1;
}

static int check_allocator(void)
{
    unsigned char *initial = sbrk(8192);
    if (initial == (void *)-1)
        return 1;
    initial[4096] = 0xff;
    if (sbrk(-8192) != initial + 8192 || sbrk(8192) != initial ||
        initial[4096] || sbrk(-8192) != initial + 8192)
        return 1;

    unsigned char *bytes = malloc(9000);
    if (!bytes)
        return 1;
    for (size_t i = 0; i < 9000; ++i)
        bytes[i] = (unsigned char)i;
    void *end = sbrk(0);
    for (size_t i = 0; i < 9000; ++i)
        if (bytes[i] != (unsigned char)i)
            return 1;
    free(bytes);
    bytes = malloc(8000);
    if (!bytes || end != sbrk(0))
        return 1;
    free(bytes);

    errno = 0;
    volatile size_t oversized = 4u * 1024u * 1024u;
    return malloc(oversized) != NULL || errno != ENOMEM || end != sbrk(0);
}

static int check_file(void)
{
    const char expected[] = "Welcome to XNF.";
    FILE *file = fopen("boot:\\readme.txt", "rb");
    if (!file)
        return 1;
    char bytes[sizeof(expected) - 1];
    if (fread(bytes, 1, sizeof(bytes), file) != sizeof(bytes) ||
        memcmp(bytes, expected, sizeof(bytes)))
        return 1;
    if (fseek(file, 0, SEEK_SET) != 0 || fread(bytes, 1, sizeof(bytes), file) != sizeof(bytes) ||
        memcmp(bytes, expected, sizeof(bytes)))
        return 1;
    while (fread(bytes, 1, sizeof(bytes), file))
        ;
    if (!feof(file) || ferror(file) || fread(bytes, 1, 1, file) != 0 || fclose(file))
        return 1;
    errno = 0;
    return fopen("boot:\\missing.x", "rb") != NULL || errno != ENOENT;
}

int user_main(void)
{
    if (check_allocator()) {
        print("Newlib allocator failed\n");
        return 1;
    }
    if (check_file()) {
        print("Newlib file I/O failed\n");
        return 1;
    }
    return print("Newlib malloc/free, file I/O, EOF and ENOENT OK\n");
}
