#define _POSIX_C_SOURCE 200809L
#define _GNU_SOURCE
#include <stdlib.h>
#include <stdio.h>
#include <err.h>
#include <errno.h>
#include <unistd.h>
#include <ctype.h>
#include <string.h>

int main(int argc, char* argv[])
{
    // Test parameters
    int num_words = 3;
    char* words[3] = {"Hello", ">", "world"};

    // Edge case: Only an operator is given
    if (num_words == 1 && (strcmp(words[0], "<") == 0
            || strcmp(words[0], ">") == 0
            || strcmp(words[0], ">>") == 0
            || strcmp(words[0], "&") == 0
        )
    ) err(1, "Operator has no operand");

    // Iterate over word list
    int redirect_index = 0;
    char** redirections = (char**)malloc(num_words * sizeof(char *));
    if (!redirections) err(1, "malloc");
    char** redirect_targets = (char**)malloc(num_words * sizeof(char *));
    if (!redirect_targets) err(1, "malloc");

    int child_args_index = 0;
    char** child_arguments = (char**)malloc(num_words * sizeof(char *));
    if (!child_arguments) err(1, "malloc");

    for (size_t i = 0; i < num_words; ++i) {

        // Redirection operator
        if (strcmp(words[i], "<") == 0 || strcmp(words[i], ">") == 0 || strcmp(words[i], ">>") == 0) {

            // Check to ensure redirection operator is not last word
            if (i == num_words - 1) err(1, "no argument supplied for '%s' redirection operator", words[i]);

            // Add operators and targets to their respective arrays
            redirections[redirect_index] = words[i];
            redirect_targets[redirect_index] = words[i + 1];

            // Increment indices
            ++redirect_index;
            ++i;

        // Child argument
        } else {
            child_arguments[child_args_index] = words[i];
            ++child_args_index;
        }
    }

    // Free arrays
    for (int i = 0; i < redirect_index; ++i) {
        printf("%s: %s\n", redirections[i], redirect_targets[i]);
    }
    free(redirections);
    free(redirect_targets);
    for (int i = 0; i < child_args_index; ++i) {
        printf("%s\n", child_arguments[i]);
    }
    free(child_arguments);

    return 0;
}
