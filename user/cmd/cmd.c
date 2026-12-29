/* XNF command interpreter. The shell owns its current drive and directory. */
#include "xnf_abi.h"
#include <stdbool.h>

static const char root[] = "boot:\\";
static char cwd[XNF_PATH_MAX + 1];

static int syscall(uint32_t call, uint32_t first, uint32_t second, uint32_t third)
{
    int result;
    __asm__ volatile ("int $0x80" : "=a"(result)
                      : "a"(call), "b"(first), "c"(second), "d"(third)
                      : "cc", "memory");
    return result;
}

static uint32_t length(const char *text)
{
    uint32_t size = 0;
    while (text[size])
        ++size;
    return size;
}

static void copy_string(char *target, const char *source)
{
    while (*source)
        *target++ = *source++;
    *target = 0;
}

static bool equal(const char *left, const char *right)
{
    while (*left && *left == *right) {
        ++left;
        ++right;
    }
    return *left == *right;
}

static void print(uint32_t fd, const char *text)
{
    syscall(SYS_WRITE, fd, (uint32_t)text, length(text));
}

static bool separator(char c)
{
    return c == '\\' || c == '/';
}

static char lowercase(char c)
{
    return c >= 'A' && c <= 'Z' ? c + ('a' - 'A') : c;
}

static bool resolve_path(const char *argument, char path[XNF_PATH_MAX + 1])
{
    uint32_t drive = 0;
    while (argument[drive] && argument[drive] != ':' && !separator(argument[drive]))
        ++drive;

    uint32_t used, root_length;
    if (argument[drive] == ':') {
        if (!drive || drive + 2 > XNF_PATH_MAX)
            return false;
        for (uint32_t i = 0; i < drive; ++i)
            path[i] = lowercase(argument[i]);
        path[drive] = ':';
        path[drive + 1] = '\\';
        used = root_length = drive + 2;
        argument += drive + 1;
        if (*argument && !separator(*argument))
            return false;
    } else {
        copy_string(path, cwd);
        root_length = 0;
        while (path[root_length] != ':')
            ++root_length;
        root_length += 2;
        used = separator(*argument) ? root_length : length(path);
    }
    while (*argument) {
        if (separator(*argument)) {
            ++argument;
            continue;
        }
        const char *start = argument;
        while (*argument && !separator(*argument) && *argument != ':')
            ++argument;
        if (*argument == ':')
            return false;
        uint32_t part = (uint32_t)(argument - start);
        if (part == 1 && start[0] == '.')
            continue;
        if (part == 2 && start[0] == '.' && start[1] == '.') {
            while (used > root_length && path[used - 1] != '\\')
                --used;
            if (used > root_length)
                --used;
            continue;
        }
        if (used + (used > root_length) + part > XNF_PATH_MAX)
            return false;
        if (used > root_length)
            path[used++] = '\\';
        for (uint32_t i = 0; i < part; ++i)
            path[used++] = lowercase(start[i]);
    }
    path[used] = 0;
    return true;
}

static void list_volumes(void)
{
    XnfVolumeEntry entry;
    uint32_t index = 0;
    int result;
    while ((result = syscall(SYS_READVOL, index++, (uint32_t)&entry, 0)) > 0) {
        print(1, entry.name);
        print(1, ":\n");
    }
    if (result < 0)
        print(2, "lsvol: cannot read volumes\n");
}

static void cat(const char *path)
{
    int fd = syscall(SYS_OPEN, (uint32_t)path, length(path), 0);
    if (fd < 0) {
        print(2, "cat: cannot open file\n");
        return;
    }
    char bytes[XNF_IO_MAX];
    char last = '\n';
    int count;
    while ((count = syscall(SYS_READ, fd, (uint32_t)bytes, sizeof(bytes))) > 0) {
        syscall(SYS_WRITE, 1, (uint32_t)bytes, count);
        last = bytes[count - 1];
    }
    syscall(SYS_CLOSE, fd, 0, 0);
    if (count < 0)
        print(2, "cat: read failed\n");
    else if (last != '\n')
        print(1, "\n");
}

static void directory_command(const char *path, bool change)
{
    int fd = syscall(SYS_OPENDIR, (uint32_t)path, length(path), 0);
    if (fd < 0) {
        print(2, change ? "cd: cannot open directory\n" : "ls: cannot open directory\n");
        return;
    }
    if (change) {
        copy_string(cwd, path);
    } else {
        XnfDirEntry entry;
        int result;
        while ((result = syscall(SYS_READDIR, fd, (uint32_t)&entry, 0)) > 0) {
            print(1, entry.name);
            print(1, entry.directory ? "\\\n" : "\n");
        }
        if (result < 0)
            print(2, "ls: directory read failed\n");
    }
    syscall(SYS_CLOSE, fd, 0, 0);
}

static bool whitespace(char c)
{
    return c == ' ' || c == '\t';
}

int user_main(void)
{
    copy_string(cwd, root);
    print(1, "\nXNF command shell\n");
    for (;;) {
        print(1, cwd);
        print(1, "> ");
        char line[65];
        int count = syscall(SYS_READ, 0, (uint32_t)line, sizeof(line) - 1);
        if (count <= 0)
            return 1;
        if (line[count - 1] == '\n')
            --count;
        while (count && whitespace(line[count - 1]))
            --count;
        line[count] = 0;
        char *command = line;
        while (whitespace(*command))
            ++command;
        if (!*command)
            continue;
        char *argument = command;
        while (*argument && !whitespace(*argument)) {
            *argument = lowercase(*argument);
            ++argument;
        }
        if (*argument)
            *argument++ = 0;
        while (whitespace(*argument))
            ++argument;

        if (equal(command, "exit") && !*argument)
            return 0;
        if (equal(command, "lsvol")) {
            if (*argument)
                print(2, "Usage: lsvol\n");
            else
                list_volumes();
            continue;
        }
        if (equal(command, "cd") && !*argument) {
            print(1, cwd);
            print(1, "\n");
            continue;
        }
        bool list = equal(command, "ls"), change = equal(command, "cd");
        bool show = equal(command, "cat");
        bool external = !list && !change && !show;
        if (external) {
            uint32_t size = length(command);
            if (size < 3 || !equal(command + size - 2, ".x")) {
                print(2, "Commands: ls, lsvol, cat, cd, exit, or a .x path\n");
                continue;
            }
            if (*argument) {
                print(2, "Program arguments are unavailable\n");
                continue;
            }
        }
        if (show && !*argument) {
            print(2, "Usage: cat file\n");
            continue;
        }
        char path[XNF_PATH_MAX + 1];
        if (!resolve_path(external ? command : argument, path)) {
            print(2, "Invalid path\n");
            continue;
        }
        if (external) {
            int status = syscall(SYS_RUN, (uint32_t)path, length(path), 0);
            if (status < 0)
                print(2, "Cannot start program\n");
            else if (status)
                print(2, "Program exited with an error\n");
        } else if (show)
            cat(path);
        else
            directory_command(path, change);
    }
}
