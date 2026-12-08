#define _POSIX_C_SOURCE 200809L
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <stdint.h>
#include <stdarg.h>
#include <stdlib.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>
#include <ctype.h>

#define VERSION "1.2.0"

// command options
static int opt_silent = 0;
static int opt_one_dev = 0;
static int opt_ignore_dot = 0;
static int opt_only_files = 0;
static int opt_only_dirs = 0;
static int opt_color = 0;
static int opt_track_entry_types = 0;

/*
    Type tracker for tracking counts of dirs, files and symlinks.
    Used when option -T was chosen.

    TODO: Possible upgrade to Td, Tf, Ts, Tdf, Tds, Tfs options via getopt T::
*/
typedef struct {
    size_t directories;
    size_t files;
    size_t symlinks;
} type_tracker;

/*
    Either a file or directory record in target directory (CWD or agument-specified).

    Attributes:
    - `name` of the file/directory
    - `size` of the file or combined size of all the files and directories in the dir
*/
typedef struct {
    char * name;
    size_t size;
} entry;

/*
    LIFO stack.

    Attributes:
    - `paths` paths to directories left to be searched in, must be malloc'd
    - `size` current pos of the top of the stack
    - `capacity` maximum capacity (automatically reallocated when needed)

    Methods (associated functions):
    - `stack_init` initializes the stack
    - `push` pushes a path on the top of the stack
    - `pop` pops a path from the top of the stack
    - `free_stack` destroys the stack and frees all allocated memory
*/
typedef struct {
    char ** paths;
    size_t size;
    size_t capacity;
} paths_stack_t;

/*
    Extracts if sb is dir, file or symlink and writes it to the type tracker.
    Used when option -T was chosen.
    If `t` is `NULL`, it does nothing.

    Args:
    - `t` type_tracker pointer to write the result into
    ` `sb` stat struct of the entry from fstatat
*/
static void track_entry_type(type_tracker *t, const struct stat *sb) {
    if (!t) return;

    if (S_ISDIR(sb->st_mode)) t->directories++;
    else if (S_ISREG(sb->st_mode)) t->files++;
    else if (S_ISLNK(sb->st_mode)) t->symlinks++;
}

/*
    Fancy print function for errors with variable amount of arguments.

    All arguments shall be valid null terminated strings.
*/
static void print_error(const char * format, ...) {
    if (opt_silent) return;
    fprintf(stderr, "dutop: ");

    va_list args;
    va_start(args, format);
    vfprintf(stderr, format, args);
    va_end(args);
}

/*
    Safe free for a LIFO stack.

    ---
    The stack holds dynamically allocated directory paths (`char *`) which are yet to be searched in.
*/
static void free_stack(paths_stack_t ** stack) {
    if (!stack || !*stack) return;
    for (size_t i = 0; i < (*stack)->size; i++) {
        free((*stack)->paths[i]);
    }
    free((*stack)->paths);
    free(*stack);
    *stack = NULL;
}

/*
    Initialize a LIFO stack.

    ---
    The stack holds dynamically allocated directory paths (`char *`) which are yet to be searched in.
*/
static void stack_init(paths_stack_t ** stack) {
    *stack = NULL;
    *stack = malloc(sizeof(**stack));
    if (!*stack) return;
    (*stack)->capacity = 16;
    (*stack)->size = 0;
    (*stack)->paths = malloc((*stack)->capacity * sizeof(char *));
    if (!(*stack)->paths) {
        free(*stack);
        *stack = NULL;
    }
}

/*
    Push into a LIFO stack.

    ---
    The stack holds dynamically allocated directory paths (`char *`) which are yet to be searched in.
*/
static int push(paths_stack_t ** stack, char * path) {
    if ((*stack)->size + 1 >= (*stack)->capacity) {
        size_t new_capacity = (*stack)->capacity * 2;
        char ** new_ptr = realloc((*stack)->paths, new_capacity * sizeof(char *));
        if (!new_ptr) {
            free_stack(stack);
            return -1;
        }
        (*stack)->paths = new_ptr;
        (*stack)->capacity = new_capacity;
    }
    (*stack)->paths[(*stack)->size++] = path;
    return 0;
}

/*
    Pop from a LIFO stack.

    Args:
    - `stack` ref to ref to the LIFO stack

    Returns:
    - the next path added on top
    - `NULL` otherwise

    ---
    The stack holds dynamically allocated directory paths (`char *`) which are yet to be searched in.
*/
static char * pop(paths_stack_t ** stack) {
    if (!*stack || (*stack)->size == 0) return NULL;
    return (*stack)->paths[--(*stack)->size];
}

/*
    Search the directory and calculate its size. The name and size are saved in the `entry`.

    Args:
    - `entry` the record of the name of the directory along with its calculated size
    - `dir_path` the directory path to search in
    - `source_dev` the filesystem id (used to isolate files in one dev: option -x)

    Returns:
    - `0` if no errors occured, else `-1`
*/
static int get_entry_from_dir(entry * v_entry, char * dir_path, dev_t source_dev, type_tracker * type_track) {
    int retval = -1;
    paths_stack_t * stack = NULL;
    DIR * dir = NULL;
    v_entry->size = 0;
    // snprintf(entry->name, PATH_MAX, "%s", dir_path);
    v_entry->name = strdup(dir_path);
    if (!v_entry->name) {
        print_error("memory allocation failed: %s\n", strerror(errno));
        goto err;
    }

    stack_init(&stack);
    if (!stack) {

        goto err;
    }
    char * initial_path = strdup(dir_path);
    if (!initial_path) {
        print_error("memory allocation failed: %s\n", strerror(errno));
        goto err;
    }
    push(&stack, initial_path);

    while (stack->size > 0) {
        char * curr_dir_path = pop(&stack);

        dir = opendir(curr_dir_path);
        if (!dir) {
            print_error("cannot open directory '%s': %s\n", curr_dir_path, strerror(errno));
            free(curr_dir_path);
            continue;
        }

        int dir_fd = dirfd(dir);
        if (dir_fd == -1) {
            print_error("cannot get file descriptor for '%s': %s\n", curr_dir_path, strerror(errno));
            free(curr_dir_path);
            closedir(dir);
            continue;
        }

        struct dirent * dirent;
        struct stat sb;
        rewinddir(dir);
        while ((dirent = readdir(dir))) {
            if (strcmp(dirent->d_name, ".") == 0 || strcmp(dirent->d_name, "..") == 0) continue;
            if (fstatat(dir_fd, dirent->d_name, &sb, AT_SYMLINK_NOFOLLOW) == -1) continue;
            if (opt_one_dev && sb.st_dev != source_dev) continue;
            v_entry->size += (size_t)sb.st_size;

            if (S_ISDIR(sb.st_mode)) {
                size_t path_len = strlen(curr_dir_path) + 1 + strlen(dirent->d_name) + 1;
                char * new_path = malloc(path_len);
                if (!new_path) {
                    closedir(dir);
                    free(curr_dir_path);
                    goto err;
                }
                snprintf(new_path, path_len, "%s/%s", curr_dir_path, dirent->d_name);
                push(&stack, new_path);
            }
            track_entry_type(type_track, &sb);
        }
        if (dir) closedir(dir);
        dir = NULL;
        free(curr_dir_path);
    }
    retval = 0;
err:
    if (stack) free_stack(&stack);
    if (dir) closedir(dir);
    if (retval != 0 && v_entry->name) {
        free(v_entry->name);
        v_entry->name = NULL;
    }
    return retval;
}

/*
    Compares entries (`entry` type) based on their attribute `size`. Used as custom sort function. Behaviour standard.
*/
static int cmp_entries(const void * a , const void * b) {
    size_t size_a = ((const entry *)a)->size;
    size_t size_b = ((const entry *)b)->size;
    if (size_b > size_a) return 1;
    if (size_b < size_a) return -1;
    return 0;
}

static void free_entries(entry * entries, size_t entries_count) {
    if (!entries) return;
    for (size_t i = 0; i < entries_count; i++) {
        if (entries[i].name) {
            free(entries[i].name);
        }
    }
}

/*
    Prints custom bar using [] brackets and # hash, ie. `[####  ]` showing how much **roughly** `actual_size` is compared to `max_size`.

    Args:
    - `actual_size` the size of the entry
    - `max_size` the size of the largest entry in the directory
    - `bar_width` the step (how many hashes would the full bar have)

    ---
    If the `bar_width` is less than 3, the function does nothing and ends silently.
*/
static void print_bar(size_t actual_size, size_t max_size, size_t bar_width) {
    if (bar_width < 3) return;

    char * bar = malloc(bar_width + 1);
    if (!bar) return;

    memset(bar, ' ', bar_width);

    size_t hash_count = 0;
    if (max_size > 0) {
        hash_count = (size_t)(((double)actual_size / (double)max_size) * (double)(bar_width - 2));
    }

    if (hash_count > bar_width - 2) hash_count = bar_width - 2;

    memset(bar + 1, '#', hash_count);
    bar[0] = '[';
    bar[bar_width - 1] = ']';
    bar[bar_width] = '\0';

    if (opt_color) {
        double ratio = 0.0;
        if (max_size > 0) {
            ratio = (double)actual_size / (double)max_size;
        }

        int r = (ratio < 0.5) ? (int)(255 * (ratio * 2.0)) : 255;
        int g = (ratio > 0.5) ? (int)(255 * ((1.0 - ratio) * 2.0)) : 255;
        int b = 0;

        printf("[\033[38;2;%d;%d;%dm%.*s\033[0m]", r, g, b, (int)(bar_width - 2), bar + 1);
    } else {
        printf("%s", bar);
    }

    free(bar);
}

/*
    Formats the size in bytes into more readable form.

    Args:
    - `size` of the entry
    - `buf` the buffer to write the final format into
*/
static void format_size(size_t size, char *buf) {
    const double TB = 1024.0 * 1024.0 * 1024.0 * 1024.0;
    const double GB = 1024.0 * 1024.0 * 1024.0;
    const double MB = 1024.0 * 1024.0;
    const double KB = 1024.0;
    if (size >= TB) {
        sprintf(buf, "%.2f TB", (double)size / TB);
    } else if (size >= GB) {
        sprintf(buf, "%.2f GB", (double)size / GB);
    } else if (size >= MB) {
        sprintf(buf, "%.2f MB", (double)size / MB);
    } else if (size >= KB) {
        sprintf(buf, "%.2f KB", (double)size / KB);
    } else {
        sprintf(buf, "%lu B", size);
    }
}

/*
    Prints formatted entry types if -T option was chosen.

    Args:
    - `t` type_tracker pointer to read data from
*/
static void print_entry_types(const type_tracker *t) {
    const char *parts[3];
    size_t counts[3];
    int n = 0;

    if (t->directories > 0) { counts[n] = t->directories; parts[n++] = "dirs"; }
    if (t->files > 0) { counts[n] = t->files; parts[n++] = "files"; }
    if (t->symlinks > 0) { counts[n] = t->symlinks; parts[n++] = "symlinks"; }

    if (n == 0) return;

    printf(" across ");
    for (int i = 0; i < n; i++) {
        if (i > 0) printf(i == n - 1 ? " and " : ", ");
        printf("%zu %s", counts[i], parts[i]);
    }
}

/*
    Parses size for the -t option

    Args:
    - `str` the string to parse from (1, 2kB, 3MB, 4567GB)
    - `out` parsed size in bytes
*/
static int parse_size(const char *str, size_t *out) {
    if (!str) return -1;
    while (isspace((unsigned char)*str)) str++;
    if (*str == '\0' || *str == '-') return -1;

    char *end = NULL;
    errno = 0;
    unsigned long long val = strtoull(str, &end, 10);
    if (errno == ERANGE || end == str) return -1;

    size_t mult = 1;
    if (*end != '\0') {
        char unit = (char)toupper((unsigned char)*end);
        if (end[1] != '\0' && !(unit != 'B' && toupper((unsigned char)end[1]) == 'B' && end[2] == '\0')) {
            return -1;
        }

        switch (unit) {
            case 'B': mult = 1; break;
            case 'K': mult = 1024ULL; break;
            case 'M': mult = 1024ULL * 1024; break;
            case 'G': mult = 1024ULL * 1024 * 1024; break;
            case 'T': mult = 1024ULL * 1024 * 1024 * 1024; break;
            default:  return -1;
        }
    }

    if (val > SIZE_MAX / mult) return -1;
    *out = (size_t)val * mult;
    return 0;
}

// main
int main(int argc, char * argv[]) {
    // entry is one record (file, dir, symlink...) in currently processed dir
    int retval = EXIT_FAILURE;
    size_t n_entries = 10;           // default amount of printed out entries
    size_t bar_width = 47;           // the final bar summary default width (45 + 2 for brackets)
    char * target_dir = ".";         // default dir is cwd
    DIR * dir = NULL;                // dir pointer, defined before goto err
    entry * entries = NULL;          // a place to store entries
    size_t n_entry = 0;              // tracks how many entries have been loaded, this has to be defined before the first `goto err`
    type_tracker type_track = { 0 }; // tracks how many dirs, files and symlinks were searched
    size_t min_size = 1;             // every entry below this size is ommitted

    opt_color = (isatty(STDOUT_FILENO) && getenv("NO_COLOR") == NULL);

    int opt;  // love getopt <3
    while ((opt = getopt(argc, argv, "n:w:sxidfcChVt:T")) != -1) {
        switch (opt) {
            case 'V': {
                printf("dutop version %s\n", VERSION);
                exit(EXIT_SUCCESS);
            }
            case 'n': {
                long arg_entries = atol(optarg);
                if (arg_entries < 0) {
                    print_error("invalid argument: count should be greater or equal to 0.\n");
                    goto err;
                }
                if (arg_entries == 0) {
                    n_entries = (size_t)-1;  // max amount (18 446 744 073 709 551 615 entries)
                } else {
                    n_entries = (size_t)arg_entries;
                }
                break;
            }
            case 'w': {
                long arg_bar_width = atol(optarg);
                if (arg_bar_width < 1) {
                    print_error("invalid argument: bar width should be greater or equal to 1.\n");
                    goto err;
                }
                bar_width = (size_t)arg_bar_width + 2; // + 2 for brackets
                break;
            }
            case 'i': {
                opt_ignore_dot = 1; // ignore (hidden) .files/directories
                break;
            }
            case 's': {
                opt_silent = 1; // supress error print
                break;
            }
            case 'x': {
                opt_one_dev = 1; // limit to current filesystem
                break;
            }
            case 'd': {
                opt_only_dirs = 1; // limit to only directories
                break;
            }
            case 'f': {
                opt_only_files = 1; // limit to only files
                break;
            }
            case 'c': {
                opt_color = 1; // force color mode (last -c | -C wins)
                break;
            }
            case 'C': {
                opt_color = 0; // force colorless mode (last -c | -C wins)
                break;
            }
            case 't': {
                if (parse_size(optarg, &min_size) != 0) {  // completely ommit files smaller than value
                    print_error("invalid size argument: '%s' (use e.g. 4K, 10M, 2G).\n", optarg);
                    goto err;
                }
                break;
            }
            case 'T': {
                opt_track_entry_types = 1; // track dir, file and symlink count
                break;
            }
            case 'h':
            case '?':
            default: // help
            fprintf(stderr, "Usage: %s [-n count] [-w barwidth] [-t size] [-isxcCTVh] [-d | -f] [directory]\n", argv[0]);
            fprintf(stderr, "Options:\n");
            fprintf(stderr, "  -n count     Number of entries to show (0 for all, default: 10)\n");
            fprintf(stderr, "  -w barwidth  Width of the bar graph excluding [] brackets (default: 45)\n");
            fprintf(stderr, "  -t size      Ignore entries below (2, 20B, 4096, 4k, 1M, 2GB...) (default: 1B)\n");
            fprintf(stderr, "  -s           Silent mode (suppress errors)\n");
            fprintf(stderr, "  -x           Stay on one file system (ignore /proc, /sys, USBs, etc.)\n");
            fprintf(stderr, "  -i           Ignore hidden files/directories\n");
            fprintf(stderr, "  -d           Show only directories (exclusive with -f)\n");
            fprintf(stderr, "  -f           Show only files (exclusive with -d)\n");
            fprintf(stderr, "  -C           Disable color output (monochrome)\n");
            fprintf(stderr, "  -c           Force color output (even when piping)\n");
            fprintf(stderr, "  -T           Print out counted dirs, files and symlinks\n");
            fprintf(stderr, "  -V           Show version information and exit\n");
            fprintf(stderr, "  -h           Show this very helpful message\n");
            fprintf(stderr, "\nDefault directory is current working directory.\n");
            goto err;
        }
    }

    if (optind < argc) { // optional argument path
        target_dir = argv[optind];
    }

    if (opt_only_dirs && opt_only_files) {
        print_error("options -d and -f are mutually exclusive");
        goto err;
    }

    if (chdir(target_dir) != 0) { // cwd change
        print_error("cannot access '%s': %s\n", target_dir, strerror(errno));
        goto err;
    }

    struct dirent * dirent = NULL;
    struct stat sb;

    size_t entries_size = 256;
    entries = calloc(entries_size, sizeof(entry));
    if (!entries) {
        print_error("memory allocation failed: %s\n", strerror(errno));
        goto err;
    }

    dir = opendir(".");
    if (!dir) {
        print_error("cannot open target directory: %s\n", strerror(errno));
        goto err;
    }
    int dir_fd = dirfd(dir);
    if (dir_fd == -1) {
        print_error("cannot get directory file descriptor: %s\n", strerror(errno));
        goto err;
    }

    struct stat target_sb;
    if (fstat(dir_fd, &target_sb) == -1) {
        print_error("cannot stat target directory: %s\n", strerror(errno));
        goto err;
    }
    dev_t source_dev = target_sb.st_dev; // filesystem id

    // size_t total_entries = 0;
    size_t others_size = 0;

    rewinddir(dir);
    while ((dirent = readdir(dir))) {
        if (opt_ignore_dot && dirent->d_name[0] == '.') continue;
        if (strcmp(dirent->d_name, ".") == 0 || strcmp(dirent->d_name, "..") == 0) continue;
        if (fstatat(dir_fd, dirent->d_name, &sb, AT_SYMLINK_NOFOLLOW) == -1) continue;
        if (opt_one_dev && sb.st_dev != source_dev) continue;
        entry curr_entry = { .size = 0, .name = NULL};
        if (S_ISDIR(sb.st_mode) && !opt_only_files) {
            if (get_entry_from_dir(&curr_entry, dirent->d_name, source_dev, opt_track_entry_types ? &type_track : NULL)) {
                print_error("failed to traverse directory '%s'\n", dirent->d_name);
                continue;
            }
        } else if (S_ISREG(sb.st_mode) && !opt_only_dirs) {
            curr_entry.name = strdup(dirent->d_name);
            if (!curr_entry.name) {
                print_error("memory allocation failed: %s\n", strerror(errno));
                goto err;
            }
            curr_entry.size = (size_t)sb.st_size;
        }
        if (curr_entry.name && curr_entry.size >= min_size) {
            if (n_entry + 1 == entries_size) {
                entry * new_entries = realloc(entries, entries_size * 2 * sizeof(entry));
                if (!new_entries) {
                    free(curr_entry.name);
                    goto err;
                };
                entries = new_entries;
                entries_size *= 2;
            }
            entries[n_entry++] = curr_entry;
        } else {
            // if size is 0, deallocation of potentially allocated name needed
            if (curr_entry.name) free(curr_entry.name);
        }
        track_entry_type(&type_track, &sb);
    }
    if (n_entry > 0) {
        qsort(entries, n_entry, sizeof(entry), cmp_entries);
    }

    size_t to_print = (n_entry < n_entries) ? n_entry : n_entries;
    others_size = 0;
    for (size_t i = to_print; i < n_entry; i++) {
        others_size += entries[i].size;
    }

    size_t max_val = (n_entry > 0) ? entries[0].size : 0;
    if (others_size > max_val) max_val = others_size;
    if (max_val == 0) max_val = 1;


    for (size_t i = 0; i < to_print; i++) {
        char size_str[32];
        format_size(entries[i].size, size_str);
        printf("%12s ", size_str);
        print_bar(entries[i].size, max_val, bar_width);
        printf(" %s\n", entries[i].name);
    }

    if (others_size > 0) {
        char size_str[32];
        format_size(others_size, size_str);

        printf("%12s ", size_str);
        print_bar(others_size, max_val, bar_width);
        printf(" ...and %lu others.\n", n_entry - to_print);
    }

    size_t total_size = others_size;
    for(size_t i=0; i<to_print; i++) total_size += entries[i].size;
    // printf("----------------------------------------------------------------\n");
    char total_size_str[32];
    format_size(total_size, total_size_str);
    printf("%12s TOTAL", total_size_str);
    if (opt_track_entry_types) {
        print_entry_types(&type_track);
    }
    putchar('\n');

    retval = 0;
err:
    if (dir) closedir(dir);
    if (entries) free_entries(entries, n_entry);
    if (entries) free(entries);
    return retval;
}
