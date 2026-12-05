/* tasks.c : suivi des processus lancés (SIGCHLD, jobs, fg, bg). */
#include "shell.h"

static Task board[MAX_TASKS];

int decodeStatus(int raw)
{
	if (WIFEXITED(raw))
		return WEXITSTATUS(raw);
	if (WIFSIGNALED(raw))
		return 128 + WTERMSIG(raw);
	return 1;
}

/* Gestionnaire de SIGCHLD : seul endroit qui récolte les processus des tâches. */
static void onChildEvent(int signo)
{
	int keptErrno = errno;

	(void)signo;
	for (Task *t = board; t < board + MAX_TASKS; t++)
	{
		if (!t->taken)
			continue;
		for (int m = 0; m < t->members; m++)
		{
			int raw;

			if (t->states[m] == PROC_OVER)
				continue;
			pid_t seen = waitpid(t->pids[m], &raw, WNOHANG | WUNTRACED | WCONTINUED);
			if (seen == -1 && errno == ECHILD)
				t->states[m] = PROC_OVER;
			if (seen != t->pids[m])
				continue;
			if (WIFSTOPPED(raw))
			{
				t->states[m] = PROC_PAUSED;
				t->pauseSignal = WSTOPSIG(raw);
			}
			else if (WIFCONTINUED(raw))
				t->states[m] = PROC_ACTIVE;
			else
			{
				t->states[m] = PROC_OVER;
				if (m == t->members - 1)
					t->exitValue = decodeStatus(raw);
				if (WIFSIGNALED(raw) && WTERMSIG(raw) == SIGINT)
					t->brokenByUser = 1;
			}
		}
	}
	errno = keptErrno;
}

void tasksInstallWatcher(void)
{
	struct sigaction watch;

	memset(&watch, 0, sizeof watch);
	watch.sa_handler = onChildEvent;
	watch.sa_flags = SA_RESTART;
	sigemptyset(&watch.sa_mask);
	sigaction(SIGCHLD, &watch, NULL);
}

/* Bloque SIGCHLD le temps de manipuler le tableau. */
void tasksHold(sigset_t *saved)
{
	sigset_t only;

	sigemptyset(&only);
	sigaddset(&only, SIGCHLD);
	sigprocmask(SIG_BLOCK, &only, saved);
}

void tasksResume(const sigset_t *saved)
{
	sigprocmask(SIG_SETMASK, saved, NULL);
}

static ProcState overallState(const Task *t)
{
	ProcState result = PROC_OVER;

	for (int m = 0; m < t->members; m++)
	{
		if (t->states[m] == PROC_ACTIVE)
			return PROC_ACTIVE;
		if (t->states[m] == PROC_PAUSED)
			result = PROC_PAUSED;
	}
	return result;
}

int taskNumber(const Task *task)
{
	return (int)(task - board) + 1;
}

static Task *prepare(Task *t, const char *label)
{
	memset(t, 0, sizeof *t);
	t->taken = 1;
	snprintf(t->label, sizeof t->label, "%s", label);
	return t;
}

Task *taskReserve(const char *label)
{
	for (Task *t = board; t < board + MAX_TASKS; t++)
		if (!t->taken)
			return prepare(t, label);
	/* Dans un script, personne n'annonce les tâches finies : on les recycle. */
	for (Task *t = board; t < board + MAX_TASKS; t++)
		if (!g_shell.isInteractive && overallState(t) == PROC_OVER)
			return prepare(t, label);
	complain("jobs : le tableau est plein");
	return NULL;
}

static void announce(const Task *t, const char *colour, const char *what)
{
	printf("%s● job %d %s%s  %s\n", tint(colour), taskNumber(t), what, tint(TINT_OFF), t->label);
}

/* Attend la tâche au premier plan, jusqu'à sa fin ou son arrêt (Ctrl+Z). */
int taskWaitFront(Task *task)
{
	sigset_t saved, open;
	int      status;

	tasksHold(&saved);
	open = saved;
	sigdelset(&open, SIGCHLD);
	task->inFront = 1;
	while (overallState(task) == PROC_ACTIVE)
		sigsuspend(&open);
	if (g_shell.isInteractive)
		tcsetpgrp(STDIN_FILENO, getpgrp());
	if (task->brokenByUser)
		g_shell.gotCtrlC = 1;
	if (overallState(task) == PROC_PAUSED)
	{
		task->inFront = 0;
		task->pauseShown = 1;
		putchar('\n');
		announce(task, TINT_ORANGE, "en pause");
		status = 128 + task->pauseSignal;
	}
	else
	{
		status = task->exitValue;
		task->taken = 0;
	}
	tasksResume(&saved);
	return status;
}

/* Avant chaque invite : signale les tâches terminées ou mises en pause. */
void tasksReport(void)
{
	sigset_t saved;

	tasksHold(&saved);
	for (Task *t = board; t < board + MAX_TASKS; t++)
	{
		if (!t->taken || t->inFront)
			continue;
		if (overallState(t) == PROC_OVER)
		{
			announce(t, TINT_SAND, "terminé");
			t->taken = 0;
		}
		else if (overallState(t) == PROC_PAUSED && !t->pauseShown)
		{
			announce(t, TINT_ORANGE, "en pause");
			t->pauseShown = 1;
		}
	}
	tasksResume(&saved);
}

void tasksPrint(void)
{
	for (Task *t = board; t < board + MAX_TASKS; t++)
	{
		if (!t->taken || t->inFront || overallState(t) == PROC_OVER)
			continue;
		int running = overallState(t) == PROC_ACTIVE;
		printf("%s#%-3d%s %-7ld %s%-9s%s %s\n",
		       tint(TINT_RED), taskNumber(t), tint(TINT_OFF), (long)t->group,
		       tint(running ? TINT_GOLD : TINT_ORANGE), running ? "actif" : "en pause",
		       tint(TINT_OFF), t->label);
	}
}

/* selector : "2", "%2" ou NULL (la tâche la plus récente du tableau). */
static Task *pick(const char *selector)
{
	if (selector)
	{
		int wanted = atoi(selector + (*selector == '%')) - 1;

		if (wanted >= 0 && wanted < MAX_TASKS && board[wanted].taken && !board[wanted].inFront)
			return &board[wanted];
		return NULL;
	}
	for (int n = MAX_TASKS - 1; n >= 0; n--)
		if (board[n].taken && !board[n].inFront && overallState(&board[n]) != PROC_OVER)
			return &board[n];
	return NULL;
}

static void wake(Task *t)
{
	for (int m = 0; m < t->members; m++)
		if (t->states[m] == PROC_PAUSED)
			t->states[m] = PROC_ACTIVE;
	t->pauseShown = 0;
	if (g_shell.isInteractive)
		kill(-t->group, SIGCONT);
	else
		for (int m = 0; m < t->members; m++)
			if (t->states[m] != PROC_OVER)
				kill(t->pids[m], SIGCONT);
}

int taskForeground(const char *selector)
{
	sigset_t saved;

	tasksHold(&saved);
	Task *t = pick(selector);
	if (!t)
	{
		tasksResume(&saved);
		complain("fg : aucun job ne correspond");
		return 1;
	}
	printf("%s\n", t->label);
	fflush(stdout);
	t->inFront = 1;
	if (g_shell.isInteractive)
		tcsetpgrp(STDIN_FILENO, t->group);
	wake(t);
	tasksResume(&saved);
	return taskWaitFront(t);
}

int taskBackground(const char *selector)
{
	sigset_t saved;
	int      status = 0;

	tasksHold(&saved);
	Task *t = pick(selector);
	if (t)
	{
		wake(t);
		announce(t, TINT_GOLD, "relancé");
	}
	else
	{
		complain("bg : aucun job ne correspond");
		status = 1;
	}
	tasksResume(&saved);
	return status;
}
