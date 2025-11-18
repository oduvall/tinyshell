#define _POSIX_C_SOURCE 200809L
#define _GNU_SOURCE
#include <stdlib.h>
#include <stdio.h>
#include <err.h>
#include <errno.h>
#include <unistd.h>
#include <ctype.h>
#include <string.h>
#include <fcntl.h>
#include <sys/types.h>
#include <signal.h>
#include <inttypes.h>

#ifndef MAX_WORDS
#define MAX_WORDS 512
#endif

//#define DEBUGGING_MODE 20

size_t wordsplit(char const *line);
char* expand(char const *word);
void sigint_handler(int sig);

char* words[MAX_WORDS];
int last_fg_exit_status = 0;
char last_bg_command_PID[32] = "";
int num_bg_processes = 0;
pid_t most_recent_pid;
pid_t bg_processes[20];

int main(int argc, char* argv[])
{
// ----------------------------------- Preamble ------------------------------------------------------------------------
    FILE* input = stdin;
    char* input_fn = "(stdin)";
    if (argc == 2) {
        input_fn = argv[1];
        input = fopen(input_fn, "re");          // Opens file in read mode with O_CLOEXEC flag
        if (!input) err(1, "%s", input_fn);
    } else if (argc > 2) {
        errx(1, "too many arguments\n");
    }

// ----------------------------------- 1. INPUT ------------------------------------------------------------------------
    char* line = NULL;
    size_t n = 0;
    pid_t shell_pid = getpid();
    pid_t shell_pgid = getpgid(shell_pid);
    char* ps1_parameter = expand("${PS1}");

    for (;;) {

#ifdef DEBUGGING_MODE
        fprintf(stderr, "------------------ BEGIN LOOP ----------------\n");
#endif
    prompt:;

        // Check for any un-waited-for background processes (in same process GID as shell)
        for (int i = 0; i < num_bg_processes; ++i) {
            int wait_status;
            pid_t status_is_avail = waitpid(bg_processes[i], &wait_status, WNOHANG | WUNTRACED);

#ifdef DEBUGGING_MODE
            fprintf(stderr, "Finishing up background process %jd\n", (intmax_t) most_recent_pid);
#endif

            if (status_is_avail != 0) {

                // If exited, print exit message to stderr
                if (WIFEXITED(wait_status)) {
                    fprintf(stderr, "Child process %jd done. Exit status %d.\n", (intmax_t) bg_processes[i],
                            WEXITSTATUS(wait_status));

                // If signalled, print signaled message to stderr
                } else if (WIFSIGNALED(wait_status)) {
                    fprintf(stderr, "Child process %jd done. Signaled %d.\n", (intmax_t) bg_processes[i],
                            WTERMSIG(wait_status));

                // If a child process is stopped:
                } else if (WIFSTOPPED(wait_status)) {

                    // Send SIGCONT signal to child process
                    kill(bg_processes[i], SIGCONT);

                    // Print stopped message to stderr
                    fprintf(stderr, "Child process %jd stopped. Continuing.\n", (intmax_t) bg_processes[i]);
                }
                num_bg_processes -= 1;

            }
        }

        // Any other child state changes (e.g. WIFCONTINUED) are ignored

        // Initialize SIGTSTP sigaction structs
        struct sigaction ignore_SIGTSTP = {0};
        struct sigaction restore_SIGTSTP = {0};
        ignore_SIGTSTP.sa_handler = SIG_IGN;

        // Initialize SIGINT sigaction structs
        struct sigaction ignore_SIGINT = {0};
        struct sigaction handle_SIGINT = {0};
        struct sigaction restore_SIGINT = {0};
        ignore_SIGINT.sa_handler = SIG_IGN;
        handle_SIGINT.sa_handler = sigint_handler;

#ifdef DEBUGGING_MODE
        // DEBUGGING
        printf("input_fn = %s\n", input_fn);
        printf("PID of this process = %jd\n", (intmax_t)getpid());
#endif

        // Interactive mode
        ssize_t line_len;
        if (strcmp(input_fn, "(stdin)") == 0) {

#ifdef DEBUGGING_MODE
            // DEBUGGING
            printf("In interactive mode\n");
#endif

            // Print prompt to stderr by expanding PS1 (Prompt String 1) parameter
                // "$" for users
                // "#" for root user if unset
            fprintf(stderr, "%s", ps1_parameter);

            // Ignore SIGTSTP signal
            int ignore_SIGTSTP_status = sigaction(SIGTSTP, &ignore_SIGTSTP, &restore_SIGTSTP);
            if (ignore_SIGTSTP_status < 0) err(1, "Failed to ignore SIGTSTP\n");

            // Ignore SIGINT except during reading a line of input
            int handle_SIGINT_status = sigaction(SIGINT, &handle_SIGINT, &restore_SIGINT);
            if (handle_SIGINT_status < 0) err(1, "Failed to handle SIGINT\n");

            // Read input
            line_len = getline(&line, &n, input);       // Re-allocates memory

            // Ignore SIGINT except during reading a line of input
            int ignore_SIGINT_status = sigaction(SIGINT, &ignore_SIGINT, &handle_SIGINT);
            if (ignore_SIGINT_status < 0) err(1, "Failed to ignore SIGINT\n");

        } else {
            line_len = getline(&line, &n, input);       // Re-allocates memory
        }

        if (errno == EINTR) {

            // Print new line
            fprintf(stderr, "\n");

            // Reset errno if error set to EINTR (CLEARERR(3))
            clearerr(input);
            errno = 0;

            // Goto prompt
            goto prompt;
        } else if (line_len < 0) {
            exit(last_fg_exit_status);
        }

// ----------------------------------- 2. WORD SPLITTING --------------------------------------------------------------
        size_t num_words = wordsplit(line);                 // Re-allocates memory
        if (num_words == 0) goto prompt;

// ----------------------------------- 3. EXPANSION -------------------------------------------------------------------
        for (size_t i = 0; i < num_words; ++i) {

#ifdef DEBUGGING_MODE
            fprintf(stderr, "Word %zu: %s -> ", i, words[i]);
#endif

            char* expanded_word = expand(words[i]);
            free(words[i]);
            words[i] = expanded_word;

#ifdef DEBUGGING_MODE
            fprintf(stderr, "%s\n", words[i]);
#endif
        }

#ifdef DEBUGGING_MODE
        // DEBUGGING
        for (int i = 0; i < num_words; ++i) {
            printf("words[%d] = %s\n", i, words[i]);
        }
#endif

// ----------------------------------- 4. PARSING ---------------------------------------------------------------------
        // Edge case: Only an operator is given
        if (num_words == 1 && (strcmp(words[0], "<") == 0
                               || strcmp(words[0], ">") == 0
                               || strcmp(words[0], ">>") == 0
                               || strcmp(words[0], "&") == 0
                               )
        ) err(1, "Operator has no operand");

        // Parse the command string
        char* command = words[0];

        // Allocate redirections and redirect_targets arrays
        int redirect_index = 0;
        char** redirections = (char**)malloc((num_words) * sizeof(char *));
        if (!redirections) err(1, "malloc\n");
        char** redirect_targets = (char**)malloc((num_words) * sizeof(char *));
        if (!redirect_targets) err(1, "malloc\n");

        // Allocate child arguments array
        int child_args_index = 0;
        char** child_arguments = (char**)malloc((num_words + 1) * sizeof(char *));
        if (!child_arguments) err(1, "malloc\n");

        // Initialize background operator boolean
        int background_mode = 0;

        // Iterate over word list
        for (size_t i = 0; i < num_words; ++i) {

            // Redirection operator
            if (strcmp(words[i], "<") == 0 || strcmp(words[i], ">") == 0 || strcmp(words[i], ">>") == 0) {

                // Check to ensure redirection operator is not last word
                if (i == num_words - 1) err(1, "no argument supplied for '%s' redirection operator\n", words[i]);

                // Add operators and targets to their respective arrays
                redirections[redirect_index] = words[i];
                redirect_targets[redirect_index] = words[i + 1];

                // Increment indices
                ++redirect_index;
                ++i;

            // Background operator
            } else if (i == num_words - 1 && strcmp(words[i], "&") == 0) {

#ifdef DEBUGGING_MODE
                // DEBUGGING
                fprintf(stderr, "Background mode enabled\n");
#endif

                background_mode = 1;

            // Child argument
            } else {
                child_arguments[child_args_index] = words[i];

#ifdef DEBUGGING_MODE
                printf("Child arg #%d inside loop: %s, should be %s\n", child_args_index, child_arguments[child_args_index], words[i]);
#endif
                ++child_args_index;
            }
        }
        child_arguments[child_args_index] = NULL;

#ifdef DEBUGGING_MODE
        // DEBUGGING
        for (int i = 0; i < child_args_index + 1; ++i) {
            printf("Child arg #%d: %s\n", i, child_arguments[i]);
        }
#endif

// ----------------------------------- 5. EXECUTION --------------------------------------------------------------------

        // a) If no command is present, nothing to do, return to step 1

        // b) If command is exit or cd, execute built-in exit/cd:
        if (strcmp(command, "exit") == 0) {

#ifdef DEBUGGING_MODE
            // DEBUGGING
            printf("Executing built-in exit...\n");
#endif

            // If no argument provided, defaults to the expansion of $?.
            int exit_status = 0;
            if (child_args_index == 1) {

                exit_status = last_fg_exit_status;

            // Convert argument to integer, throw error if argument is not an integer
            } else if (child_args_index == 2) {

                for (int i = 0; i < strlen(child_arguments[child_args_index - 1]); ++i) {
                    if (child_arguments[child_args_index - 1][i] < '0' || child_arguments[child_args_index - 1][i] > '9') {
                        err(1, "Command requires integer input\n");
                    } else {
                        int digit = child_arguments[child_args_index - 1][i] - '0';
                        for (int j = 0; j < strlen(child_arguments[child_args_index - 1]) - i - 1; ++j) {
                            digit *= 10;
                        }
                        exit_status += digit;
                    }
                }

            // Throw error if too many arguments
            } else {
                err(1, "Too many arguments\n");
            }

            // shell will exit with the specified value (argument).
            // Does not need to wait for child process, can exit immediately.
            exit(exit_status);

        } else if (strcmp(command, "cd") == 0) {

            // Takes 1 argument.
            char* cd_path;

            // If no argument provided, defaults to the expansion of $HOME.
            if (child_args_index == 1) {

                cd_path = expand("${HOME}");

#ifdef DEBUGGING_MODE
                // DEBUGGING
                printf("cd_path = %s\n", cd_path);
#endif

            // Set child argument as target path
            } else if (child_args_index == 2) {
                cd_path = child_arguments[child_args_index - 1];

            // If too many arguments, throw an error.
            } else {
                err(1, "Too many arguments\n");
            }

            // shell changes its current working directory to the specified path.
            // If this operation fails, throw an error.
            int cd_status = chdir(cd_path);
            if (cd_status < 0) err(1, "Directory change failed.\n");

            free(cd_path);

        // c) Else, command is non-built-in.
        } else {

            // If command does not include a "/", command will be searched for in system PATH (EXECVP(3)).

            // Must run in a child process (fork).
            int child_status;
            int restore_SIGTSTP_status;
            int restore_SIGINT_status;
            most_recent_pid = fork();
            switch (most_recent_pid) {

                // Error
                case -1:
                    err(1, "fork() failed.\n");
                    break;

                // Child process
                case 0:

#ifdef DEBUGGING_MODE
                    fprintf(stderr, "Child PID: %jd\n", (intmax_t)getpid());
#endif
                    // If error occurs, print error to stderr and exit with non-zero status

                    // Reset signals to original settings before child process executes:

                    // Restore SIGTSTP signal
                    restore_SIGTSTP_status = sigaction(SIGTSTP, &restore_SIGTSTP, &ignore_SIGTSTP);
                    if (restore_SIGTSTP_status < 0) {
                        fprintf(stderr, "Failed to ignore SIGTSTP\n");
                        exit(1);
                    }

                    // Restore SIGINT signal
                    restore_SIGINT_status = sigaction(SIGINT, &restore_SIGINT, &ignore_SIGINT);
                    if (restore_SIGINT_status < 0) {
                        fprintf(stderr, "Failed to ignore SIGINT\n");
                        exit(1);
                    }

                    // Perform appropriate redirections
                    for (int i = 0; i < redirect_index; ++i) {

                        // Word following operator is the file path
                            // If none specified, throw an error.
                            // If this fails, throw an error.

                        // "<": Open specified file for reading on stdin.
                        if (strcmp(redirections[i], "<") == 0) {

                            // Open source file in read mode
                            int source_file_desc = open(redirect_targets[i], O_RDONLY);
                            if (source_file_desc < 0) {
                                fprintf(stderr, "failed to open file %s\n", redirect_targets[i]);
                                exit(1);
                            }

                            // Redirect stdin to source file
                            int redirect_status = dup2(source_file_desc, 0);
                            if (redirect_status < 0) {
                                fprintf(stderr, "failed to redirect stdin to %s\n", redirect_targets[i]);
                                exit(1);
                            }

                        // ">": Open specified file for writing on stdout.
                        } else if (strcmp(redirections[i], ">") == 0) {

                            // Open file in write (truncate) mode
                            int target_file_desc = open(redirect_targets[i], O_WRONLY | O_CREAT | O_TRUNC, 0777);
                            if (target_file_desc < 0) {
                                fprintf(stderr, "failed to open file %s\n", redirect_targets[i]);
                                exit(1);
                            }

                            // Redirect stdout to target file
                            int redirect_status = dup2(target_file_desc, 1);
                            if (redirect_status < 0) {
                                fprintf(stderr, "failed to redirect %s to stdout\n", redirect_targets[i]);
                                exit(1);
                            }

                        // ">>": Open specified file for appending on stdout.
                        } else {

                            // Open file in write (append) mode
                            int target_file_desc = open(redirect_targets[i], O_WRONLY | O_CREAT | O_APPEND, 0777);
                            if (target_file_desc < 0) {
                                fprintf(stderr, "failed to open file %s", redirect_targets[i]);
                                exit(1);
                            }

                            // Redirect stdout to target file
                            int redirect_status = dup2(target_file_desc, 1);
                            if (redirect_status < 0) {
                                fprintf(stderr, "failed to redirect %s to stdout", redirect_targets[i]);
                                exit(1);
                            }

                        }

                    }

#ifdef DEBUGGING_MODE
                    // DEBUGGING
                    printf("About to execute child process...\n");
#endif

                    // If child process fails to exec, throw an error
                    // Ensure that exit succeeds unconditionally
                    int execute_status = execvp(command, child_arguments);
                    if (execute_status < 0) {
                        fprintf(stderr, "Child process execution failed\n");

                        // Free resources
                        for (int i = 0; i < num_words; ++i) {
                            free(words[i]);
                        }
                        free(redirections);
                        free(redirect_targets);
                        free(child_arguments);

                        exit(1);
                    }

#ifdef DEBUGGING_MODE
                    // DEBUGGING
                    printf("Returned from child process execution.\n");
#endif

                    // Free resources
                    free(redirections);
                    free(redirect_targets);
                    free(child_arguments);

                    exit(0);
                    break;

// ----------------------------------- 6. WAITING ----------------------------------------------------------------------
                default:

                    // If command is non-built-in AND "&" background operator not present:
                    if (!background_mode) {

                        // shell parent process performs a blocking-wait (WAITPID(2)) on child.
                        most_recent_pid = waitpid(most_recent_pid, &child_status, WUNTRACED);
                        if (most_recent_pid < 0) {
                            err(1, "Wait for child process failed\n");
                        } else {
#ifdef DEBUGGING_MODE
                            // DEBUGGING
                            fprintf(stderr, "Parent PID %jd: returned from child process %jd execution.\n", (intmax_t)getpid(), (intmax_t)most_recent_pid);
#endif
                        }

                        // "$?" will be set to the exit status of the waited-for command.
                        if (WIFEXITED(child_status)) {
                            last_fg_exit_status = WEXITSTATUS(child_status);

                        // If waited-for command is terminated by a signal:
                        } else if (WIFSIGNALED(child_status)) {

                            // Set "$?" to 128 + [signal number of signal that caused termination]
                            last_fg_exit_status = 128 + WTERMSIG(child_status);

                        // If waited-for command is stopped:
                        } else if (WIFSTOPPED(child_status)) {

                            // Send SIGCONT signal.
                            kill(most_recent_pid, SIGCONT);

                            // Print stopped message to stderr (KILL(2)).
                            fprintf(stderr, "Child process %jd stopped. Continuing.\n", (intmax_t)most_recent_pid);

                            // "$!" is updated to PID of child process.
                            sprintf(last_bg_command_PID, "%jd", (intmax_t)most_recent_pid);

                            // No longer block-wait this process
                            // Continue to run process in background
                            background_mode = 1;
                            bg_processes[num_bg_processes] = most_recent_pid;
                            num_bg_processes += 1;

                        }

                    // Child process runs in background (default behavior)
                    } else {

                        bg_processes[num_bg_processes] = most_recent_pid;
                        num_bg_processes += 1;

                        // Parent shell process does not wait on child

                        // "$!" is updated to PID of child process.
                        sprintf(last_bg_command_PID, "%jd", (intmax_t)most_recent_pid);

#ifdef DEBUGGING_MODE
                        // DEBUGGING
                        fprintf(stderr, "last_bg_command_PID = %s\n", last_bg_command_PID);
#endif
                    }

                    // Free resources
                    free(redirections);
                    free(redirect_targets);
                    free(child_arguments);

                    break;

            }

        }
    }
}

char* words[MAX_WORDS] = {0};


/* Splits a string into words delimited by whitespace. Recognizes
 * comments as '#' at the beginning of a word, and backslash escapes.
 *
 * Returns number of words parsed, and updates the words[] array
 * with pointers to the words, each as an allocated string.
 */
size_t wordsplit(char const *line)
{
    size_t word_length = 0;
    size_t word_index = 0;

    char const *current_char = line;
    for (;*current_char && isspace(*current_char); ++current_char); /* discard leading space */

    for (; *current_char;) {
        if (word_index == MAX_WORDS) break;
        
        /* read a word */
        if (*current_char == '#') break;
        for (;*current_char && !isspace(*current_char); ++current_char) {
            if (*current_char == '\\') ++current_char;
            void* tmp = realloc(words[word_index], sizeof **words * (word_length + 2));
            if (!tmp) err(1, "realloc");
            words[word_index] = tmp;
            words[word_index][word_length++] = *current_char;
            words[word_index][word_length] = '\0';
        }
        ++word_index;
        word_length = 0;
        for (;*current_char && isspace(*current_char); ++current_char);
    }
    return word_index;
}


/* Find next instance of a parameter within a word. Sets
 * start and end pointers to the start and end of the parameter
 * token.
 */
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

/* Simple string-builder function. Builds up a base
 * string by appending supplied strings/character ranges
 * to it.
 */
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

/* Expands all instances of $! $$ $? and ${param} in a string 
 * Returns a newly allocated string that the caller must free
 */
char* expand(char const *word)
{
    char const *position = word;
    char *start, *end;

    // Find first instance of character/substring
    char c = param_scan(position, &start, &end);

    // Clear base string
    build_str(NULL, NULL);

    build_str(position, start);
    while (c) {

        // $!: Replace with PID of most recent background process
        if (c == '!') {
            build_str(last_bg_command_PID, NULL);
        }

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

            // Build environment variable name through pointer arithmetic
            char env_var_name[512];
            int env_var_index = 0;
            for (char* i = start + 2; i < end - 1; ++i) {
                env_var_name[env_var_index] = *i;
                ++env_var_index;
            }
            env_var_name[env_var_index] = '\0';

            char* env_variable = getenv(env_var_name);
            if (!env_variable) env_variable = "";

#ifdef DEBUGGING_MODE
            // DEBUGGING
            fprintf(stderr, "env_var_name = %s\n", env_var_name);
#endif

            build_str(env_variable, NULL);

        }
        position = end;
        c = param_scan(position, &start, &end);
        build_str(position, start);
    }
    return build_str(start, NULL);
}

void sigint_handler(int sig) {}