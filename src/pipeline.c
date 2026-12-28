#include "pipeline.h"

#include <errno.h>
#include <signal.h>
#include <stdlib.h>
#include <sys/wait.h>
#include <unistd.h>

static int wait_stage(pid_t pid)
{
    int status;

    while (waitpid(pid, &status, 0) < 0) {
        if (errno != EINTR) {
            perror("42sh: waitpid");
            return 1;
        }
    }
    if (WIFSIGNALED(status))
        return 128 + WTERMSIG(status);
    if (WIFEXITED(status))
        return WEXITSTATUS(status);
    return 1;
}

static pid_t start_stage(struct sh_state *state, const struct sh_node *stage,
                         const int ends[2], bool left)
{
    pid_t pid = fork();
    int source = ends[left ? 1 : 0];
    int target = left ? STDOUT_FILENO : STDIN_FILENO;
    int status;

    if (pid != 0)
        return pid;
    if (source != target && dup2(source, target) < 0) {
        perror("42sh: dup2");
        _exit(1);
    }
    if (ends[0] != target)
        close(ends[0]);
    if (ends[1] != target)
        close(ends[1]);
    status = sh_execute(state, stage);
    if (fflush(NULL) == EOF && !status)
        status = 1;
    _exit(status);
}

int sh_run_pipeline(struct sh_state *state, const struct sh_node *node)
{
    int ends[2];
    pid_t left;
    pid_t right = -1;

    if (fflush(NULL) == EOF)
        return 1;
    if (pipe(ends) < 0) {
        perror("42sh: pipe");
        return 1;
    }
    left = start_stage(state, node->left, ends, true);
    if (left >= 0)
        right = start_stage(state, node->right, ends, false);
    if (left < 0 || right < 0)
        perror("42sh: fork");
    close(ends[0]);
    close(ends[1]);
    if (left < 0)
        return 1;
    if (right < 0)
        kill(left, SIGTERM);
    wait_stage(left);
    return right < 0 ? 1 : wait_stage(right);
}
