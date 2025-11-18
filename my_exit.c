#define _POSIX_C_SOURCE 200809L
#define _GNU_SOURCE
#include <stdlib.h>
#include <stdio.h>
#include <err.h>
#include <errno.h>
#include <unistd.h>
#include <ctype.h>
#include <string.h>

char param_scan(char const *word, char **start, char **end)
{
    static char const *prev;
    if (!word) word = prev;

    char ret = 0;
    *start = 0;
    *end = 0;
    for (char const *s = word; *s && !ret; ++s) {
        s = strchr(s, '$');
        if (!s) break;
        switch (s[1]) {
            case '$':
            case '!':
            case '?':
                ret = s[1];
                *start = s;
                *end = s + 2;
                break;
            case '{':;
                char *e = strchr(s + 2, '}');
                if (e) {
                    ret = s[1];
                    *start = s;
                    *end = e + 1;
                }
                break;
        }
    }
    prev = *end;
    return ret;
}

char* build_str(char const *start, char const *end)
{
    static size_t base_len = 0;
    static char* base = 0;

    if (!start) {
        /* Reset; new base string, return old one */
        char* ret = base;
        base = NULL;
        base_len = 0;
        return ret;
    }
    /* Append [start, end) to base string
    * If end is NULL, append whole start string to base string.
    * Returns a newly allocated string that the caller must free.
    */
    size_t n = end ? end - start : strlen(start);
    size_t newsize = sizeof *base *(base_len + n + 1);
    void* tmp = realloc(base, newsize);
    if (!tmp) err(1, "realloc");
    base = tmp;
    memcpy(base + base_len, start, n);
    base_len += n;
    base[base_len] = '\0';

    return base;
}

int last_fg_exit_status = 0;
char* last_bg_command_PID = "";

char* expand(char const *word)
{
    char const *position = word;
    char *start, *end;
    char c = param_scan(position, &start, &end);
    build_str(NULL, NULL);
    build_str(position, start);
    while (c) {

        // $!: Replace with PID of most recent background process
        if (c == '!') build_str(last_bg_command_PID, NULL);

        // $$: Replace with PID of shell process
        else if (c == '$') {
            pid_t pid_int = getpid();
            char pid_string[32];
            sprintf(pid_string, "%d", pid_int);
            build_str(pid_string, NULL);
        }

        // $?: Replace with PID of exit status of last foreground command (default: "0")
        else if (c == '?') {
            char exit_status_as_str[32];
            sprintf(exit_status_as_str, "%d", last_fg_exit_status);
            build_str(exit_status_as_str, NULL);
        }

        // ${}: Replace with value corresponding to ENV variable
        else if (c == '{') {

            char env_var_name[512];
            size_t env_var_len = (end - 1) - (start + 2);
            strncpy(env_var_name, start + 2, env_var_len);
            char* env_variable = getenv(env_var_name);
            if (!env_variable) env_variable = "";

            build_str(env_variable, NULL);

        }
        position = end;
        c = param_scan(position, &start, &end);
        build_str(position, start);
    }
    return build_str(start, NULL);
}

int main(int argc, char* argv[])
{
    // Test parameters
    int num_words = 1;
    char* words[1] = {"exit"};
    int child_args_index = 0;
    char** child_arguments = (char**)malloc((num_words) * sizeof(char *));
    if (!child_arguments) err(1, "malloc");
    for (int i = 1; i < num_words; ++i) {
        child_arguments[i] = words[i];
    }

    // If no argument provided, defaults to the expansion of $?.
    int exit_status = 0;
    if (child_args_index == 0) {

        exit_status = last_fg_exit_status;

    // Convert argument to integer, throw error if argument is not an integer
    } else if (child_args_index == 1) {

        for (int i = 0; i < strlen(child_arguments[child_args_index]); ++i) {
            if (child_arguments[child_args_index][i] < '0' || child_arguments[child_args_index][i] > '9') {
                err(1, "Command requires integer input");
            } else {
                int digit = child_arguments[child_args_index][i] - '0';
                for (int j = 0; j < strlen(child_arguments[child_args_index]) - i - 1; ++j) {
                    digit *= 10;
                }
                exit_status += digit;
            }
        }

    // Throw error if too many arguments
    } else {
        err(1, "Too many arguments");
    }

    // shell will exit with the specified value (argument).
    // Does not need to wait for child process, can exit immediately.
    printf("Exiting with exit status %d\n", exit_status);
    exit(exit_status);

    return 0;
}
