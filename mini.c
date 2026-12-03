#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <sys/wait.h>

#define MAX_ARGS 64

int main(void) {
    char *line = NULL;
    size_t cap = 0;

    while(1) {
        printf("mysh> ");
        fflush(stdout);

        if (getline(&line, &cap, stdin) == -1) break;
        
        char *args[MAX_ARGS];
        int n = 0;
        for (char *tok = strtok(line, " \t\n"); tok && n < MAX_ARGS - 1;
             tok = strtok(NULL, " \t\n"))
            args[n++] = tok;
        args[n] = NULL;
        if (n == 0) continue;

        if (strcmp(args[0], "exit") == 0) break;
        if (strcmp(args[0], "cd") == 0) {
            if (chdir(args[1] ? args[1] : getenv("HOME")) != 0) perror("cd");
            continue;
        }

        pid_t pid = fork();
        if (pid == 0) {
            execvp(args[0], args);
            perror(args[0]);
            _exit(127);
        } else if (pid > 0) {
            int status;
            waitpid(pid, &status, 0);
        } else {
            perror("fork");
        }
    }
    free(line);
    return 0;
}