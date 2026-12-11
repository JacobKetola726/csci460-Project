
#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <unistd.h>

#define MAX_ARGS 64
#define MAX_CMDS 16
#define MAX_TOKENS 256

typedef struct {
  char *args[MAX_ARGS];
  int argc;
  char *input;
  char *output;
  int append;
} Command;

void setup_signals(void) {
  struct sigaction sa;

  sa.sa_handler = SIG_IGN;
  sigemptyset(&sa.sa_mask);
  sa.sa_flags = 0;

  sigaction(SIGINT, &sa, NULL);
  sigaction(SIGQUIT, &sa, NULL);
  sigaction(SIGTSTP, &sa, NULL);
  sigaction(SIGTTIN, &sa, NULL);
  sigaction(SIGTTOU, &sa, NULL);
}

void reset_signals(void) {
  signal(SIGINT, SIG_DFL);
  signal(SIGQUIT, SIG_DFL);
  signal(SIGTSTP, SIG_DFL);
  signal(SIGTTIN, SIG_DFL);
  signal(SIGTTOU, SIG_DFL);
}

int parse_command(char *line, Command cmds[], int *num_cmds, int *background) {
  char *tokens[MAX_TOKENS];
  int count = 0;

  *num_cmds = 1;
  *background = 0;

  for (int i = 0; i < MAX_CMDS; i++) {
    memset(&cmds[i], 0, sizeof(Command));
  }

  char *tok = strtok(line, " \t\n");

  while (tok != NULL) {
    if (count >= MAX_TOKENS) {
      fprintf(stderr, "Too many tokens\n");
      return -1;
    }

    tokens[count++] = tok;
    tok = strtok(NULL, " \t\n");
  }

  if (count == 0)
    return 0;

  int current = 0;

  for (int i = 0; i < count; i++) {
    Command *cmd = &cmds[current];

    if (strcmp(tokens[i], "|") == 0) {
      if (cmd->argc == 0 || current >= MAX_CMDS - 1) {
        fprintf(stderr, "Invalid pipe\n");
        return -1;
      }

      cmd->args[cmd->argc] = NULL;
      current++;
      (*num_cmds)++;
    } else if (strcmp(tokens[i], "<") == 0 || strcmp(tokens[i], ">") == 0 ||
               strcmp(tokens[i], ">>") == 0) {

      if (i + 1 >= count) {
        fprintf(stderr, "Missing redirection filename\n");
        return -1;
      }

      if (strcmp(tokens[i], "<") == 0) {
        cmd->input = tokens[++i];
      } else {
        cmd->output = tokens[++i];
        cmd->append = strcmp(tokens[i - 1], ">>") == 0;
      }
    } else if (strcmp(tokens[i], "&") == 0) {
      if (i != count - 1 || cmd->argc == 0) {
        fprintf(stderr, "Invalid background operator\n");
        return -1;
      }

      *background = 1;
    } else {
      if (cmd->argc >= MAX_ARGS - 1) {
        fprintf(stderr, "Too many arguments\n");
        return -1;
      }

      cmd->args[cmd->argc++] = tokens[i];
    }
  }

  for (int i = 0; i < *num_cmds; i++) {
    if (cmds[i].argc == 0) {
      fprintf(stderr, "Empty command\n");
      return -1;
    }

    cmds[i].args[cmds[i].argc] = NULL;
  }

  return 1;
}

void execute_commands(Command cmds[], int num_cmds, int background,
                      int interactive, pid_t shell_pgid) {

  int pipes[MAX_CMDS - 1][2];
  pid_t pids[MAX_CMDS];
  pid_t pgid = 0;

  for (int i = 0; i < num_cmds - 1; i++) {
    if (pipe(pipes[i]) == -1) {
      perror("pipe");

      for (int j = 0; j < i; j++) {
        close(pipes[j][0]);
        close(pipes[j][1]);
      }

      return;
    }
  }

  int started = 0;

  for (int i = 0; i < num_cmds; i++) {
    pid_t pid = fork();

    if (pid == 0) {
      if (i == 0)
        setpgid(0, 0);
      else
        setpgid(0, pgid);

      reset_signals();

      if (i > 0)
        dup2(pipes[i - 1][0], STDIN_FILENO);

      if (i < num_cmds - 1)
        dup2(pipes[i][1], STDOUT_FILENO);

      for (int j = 0; j < num_cmds - 1; j++) {
        close(pipes[j][0]);
        close(pipes[j][1]);
      }

      if (cmds[i].input != NULL) {
        int fd = open(cmds[i].input, O_RDONLY);

        if (fd == -1) {
          perror(cmds[i].input);
          _exit(1);
        }

        dup2(fd, STDIN_FILENO);
        close(fd);
      }

      if (cmds[i].output != NULL) {
        int flags = O_WRONLY | O_CREAT;

        if (cmds[i].append)
          flags |= O_APPEND;
        else
          flags |= O_TRUNC;

        int fd = open(cmds[i].output, flags, 0666);

        if (fd == -1) {
          perror(cmds[i].output);
          _exit(1);
        }

        dup2(fd, STDOUT_FILENO);
        close(fd);
      }

      execvp(cmds[i].args[0], cmds[i].args);

      perror(cmds[i].args[0]);
      _exit(127);
    } else if (pid > 0) {
      if (i == 0)
        pgid = pid;

      setpgid(pid, pgid);
      pids[i] = pid;
      started++;
    } else {
      perror("fork");

      if (pgid != 0)
        kill(-pgid, SIGTERM);

      break;
    }
  }

  for (int i = 0; i < num_cmds - 1; i++) {
    close(pipes[i][0]);
    close(pipes[i][1]);
  }

  if (started == 0)
    return;

  if (started != num_cmds) {
    for (int i = 0; i < started; i++)
      waitpid(pids[i], NULL, 0);

    return;
  }

  if (background) {
    printf("[Background process started: %d]\n", pgid);
    return;
  }

  if (interactive)
    tcsetpgrp(STDIN_FILENO, pgid);

  for (int i = 0; i < num_cmds; i++) {
    int status;

    while (waitpid(pids[i], &status, 0) == -1) {
      if (errno != EINTR) {
        perror("waitpid");
        break;
      }
    }
  }

  if (interactive)
    tcsetpgrp(STDIN_FILENO, shell_pgid);
}

int main(void) {
  char *line = NULL;
  size_t cap = 0;

  int interactive = isatty(STDIN_FILENO);
  pid_t shell_pgid = getpid();

  if (interactive) {
    if (getpgrp() != shell_pgid)
      setpgid(0, 0);

    shell_pgid = getpgrp();
    tcsetpgrp(STDIN_FILENO, shell_pgid);
  }

  setup_signals();

  while (1) {
    while (waitpid(-1, NULL, WNOHANG) > 0)
      ;

    printf("mysh> ");
    fflush(stdout);

    if (getline(&line, &cap, stdin) == -1)
      break;

    Command cmds[MAX_CMDS];
    int num_cmds;
    int background;

    int result = parse_command(line, cmds, &num_cmds, &background);

    if (result <= 0)
      continue;

    if (num_cmds == 1 && !background && strcmp(cmds[0].args[0], "exit") == 0)
      break;

    if (num_cmds == 1 && !background && strcmp(cmds[0].args[0], "cd") == 0) {

      char *directory = cmds[0].args[1];

      if (directory == NULL)
        directory = getenv("HOME");

      if (directory == NULL)
        fprintf(stderr, "cd: HOME not set\n");
      else if (chdir(directory) != 0)
        perror("cd");

      continue;
    }

    execute_commands(cmds, num_cmds, background, interactive, shell_pgid);
  }

  free(line);
  return 0;
}
