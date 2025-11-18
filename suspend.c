#define _POSIX_C_SOURCE 200809
#include <signal.h>
#include <stdlib.h>
#include <stdio.h>

int main(int argc, char *argv[]) {
    for (int i = 1; i < argc; ++i) {
        signal(atoi(argv[i]), SIG_IGN);
    }
    sigset_t s;
    sigemptyset(&s);
    sigsuspend(&s);
    fprintf(stderr, "At the end of suspend!\n");
}