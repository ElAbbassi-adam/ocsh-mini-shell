/* runner.c : construit le plan d'une commande puis la lance (fork, exec, pipe, dup2). */
#include "shell.h"

/* Range les jetons dans des segments séparés par -> et note les redirections. */
static int buildPlan(TokenSet *set, Plan *plan)
{
	Segment *seg = plan->parts;

	memset(plan, 0, sizeof *plan);
	plan->size = 1;
	for (int n = 0; n < set->total; n++)
	{
		Token *tk = &set->items[n];

		switch (tk->type)
		{
		case TK_WORD:
			seg->argv[seg->argc++] = tk->value;
			break;
		case TK_CHAIN:
			if (!seg->argc)
			{
				complain("syntaxe : il manque une commande avant ->");
				return -1;
			}
			if (plan->size == MAX_STAGES)
			{
				complain("syntaxe : %d commandes maximum dans un pipe", MAX_STAGES);
				return -1;
			}
			seg = &plan->parts[plan->size++];
			break;
		case TK_FROM:
		case TK_INTO:
		case TK_EXTEND:
			if (n + 1 >= set->total || set->items[n + 1].type != TK_WORD)
			{
				complain("syntaxe : une redirection attend un nom de fichier");
				return -1;
			}
			if (tk->type == TK_FROM)
				seg->inputPath = set->items[++n].value;
			else
			{
				seg->keepContent = (tk->type == TK_EXTEND);
				seg->outputPath = set->items[++n].value;
			}
			break;
		case TK_DETACH:
			if (n != set->total - 1)
			{
				complain("syntaxe : & se place à la fin");
				return -1;
			}
			plan->detached = 1;
			break;
		}
	}
	if (!seg->argc)
	{
		complain("syntaxe : commande incomplète");
		return -1;
	}
	return 0;
}

/* Remplace le nom ocsh par la vraie commande Unix. */
static void applyAlias(Segment *seg)
{
	static const char *pairs[][2] = {
		{ "list", "ls" },      { "show", "cat" },       { "copy", "cp" },
		{ "move", "mv" },      { "del", "rm" },         { "newdir", "mkdir" },
		{ "newfile", "touch" }
	};

	for (size_t n = 0; n < sizeof pairs / sizeof *pairs; n++)
	{
		if (strcmp(seg->argv[0], pairs[n][0]))
			continue;
		seg->argv[0] = (char *)pairs[n][1];
		if (n == 0)                       /* ls en couleur */
		{
			memmove(seg->argv + 2, seg->argv + 1, (size_t)seg->argc * sizeof *seg->argv);
			seg->argv[1] = "--color=auto";
			seg->argc++;
		}
		return;
	}
}

static int plugFile(const char *path, int flags, int target)
{
	int fd = open(path, flags, 0644);

	if (fd == -1)
	{
		complainSystem(path);
		return -1;
	}
	if (fd != target)
	{
		dup2(fd, target);
		close(fd);
	}
	return 0;
}

static int redirect(const Segment *seg)
{
	if (seg->inputPath && plugFile(seg->inputPath, O_RDONLY, STDIN_FILENO))
		return -1;
	if (seg->outputPath)
	{
		int mode = O_WRONLY | O_CREAT | (seg->keepContent ? O_APPEND : O_TRUNC);

		if (plugFile(seg->outputPath, mode, STDOUT_FILENO))
			return -1;
	}
	return 0;
}

/* Commande interne seule : dans le shell lui-même (indispensable pour go). */
static int runInside(Segment *seg, Handler action)
{
	int keepIn, keepOut, status = 1;

	fflush(stdout);
	keepIn = fcntl(STDIN_FILENO, F_DUPFD_CLOEXEC, 10);
	keepOut = fcntl(STDOUT_FILENO, F_DUPFD_CLOEXEC, 10);
	if (!redirect(seg))
		status = action(seg->argc, seg->argv);
	fflush(stdout);
	dup2(keepIn, STDIN_FILENO);
	dup2(keepOut, STDOUT_FILENO);
	close(keepIn);
	close(keepOut);
	return status;
}

/* Code du processus fils : ne revient jamais. */
static void becomeSegment(Segment *seg, pid_t group, int detached, int source, const int link[2])
{
	signal(SIGINT, SIG_DFL);              /* tout de suite : aucun Ctrl+C perdu */
	if (g_shell.isInteractive)
	{
		setpgid(0, group);
		if (!group && !detached)
			tcsetpgrp(STDIN_FILENO, getpid());
	}
	/* après tcsetpgrp, sinon SIGTTOU arrêterait le fils */
	signal(SIGTSTP, SIG_DFL);
	signal(SIGTTIN, SIG_DFL);
	signal(SIGTTOU, SIG_DFL);

	if (source != -1)
	{
		dup2(source, STDIN_FILENO);
		close(source);
	}
	if (link[1] != -1)
	{
		close(link[0]);
		dup2(link[1], STDOUT_FILENO);
		close(link[1]);
	}
	if (redirect(seg))
		_exit(1);

	Handler action = findInternal(seg->argc, seg->argv);
	if (action)
	{
		g_shell.isInteractive = 0;
		int status = action(seg->argc, seg->argv);
		fflush(stdout);
		_exit(status);
	}
	execvp(seg->argv[0], seg->argv);
	if (errno == ENOENT)
	{
		reportUnknown(seg->argv[0]);
		_exit(127);
	}
	complainSystem(seg->argv[0]);
	_exit(126);
}

/* Lance tous les segments dans un même groupe de processus. */
static int launch(Plan *plan, const char *label)
{
	sigset_t saved;
	pid_t    group = 0;
	int      source = -1;

	fflush(stdout);
	tasksHold(&saved);                    /* aucun SIGCHLD avant l'inscription */
	Task *task = taskReserve(label);
	if (!task)
	{
		tasksResume(&saved);
		return 1;
	}
	task->inFront = !plan->detached;
	for (int n = 0; n < plan->size; n++)
	{
		int link[2] = { -1, -1 };

		if (n + 1 < plan->size && pipe(link) == -1)
		{
			complainSystem("pipe");
			break;
		}
		pid_t child = fork();
		if (child == 0)
		{
			tasksResume(&saved);
			becomeSegment(&plan->parts[n], group, plan->detached, source, link);
		}
		if (source != -1)
			close(source);
		if (link[1] != -1)
			close(link[1]);
		source = link[0];
		if (child < 0)
		{
			complainSystem("fork");
			break;
		}
		if (!group)
			group = child;
		if (g_shell.isInteractive)
			setpgid(child, group);
		task->pids[task->members] = child;
		task->states[task->members] = PROC_ACTIVE;
		task->members++;
	}
	if (source != -1)
		close(source);
	task->group = group;
	if (!task->members)
	{
		task->taken = 0;
		tasksResume(&saved);
		return 1;
	}
	if (plan->detached)
	{
		g_shell.lastAsyncPid = task->pids[task->members - 1];
		printf("%s● job %d lancé%s  pid %ld\n", tint(TINT_GOLD), taskNumber(task),
		       tint(TINT_OFF), (long)group);
		tasksResume(&saved);
		return 0;
	}
	if (g_shell.isInteractive)
		tcsetpgrp(STDIN_FILENO, group);
	tasksResume(&saved);
	return taskWaitFront(task);
}

/* Nom affiché par jobs : la ligne tapée, sans le & final. */
static void makeLabel(const char *source, char *label, size_t size)
{
	snprintf(label, size, "%s", source);
	size_t end = strlen(label);
	while (end && (label[end - 1] == '&' || isspace((unsigned char)label[end - 1])))
		label[--end] = '\0';
}

int runCommand(const char *source)
{
	TokenSet set;
	Plan     plan;
	char     label[TITLE_SIZE];
	int      status;

	if (scanLine(source, &set))
		return g_shell.lastStatus = 2;
	if (!set.total)
	{
		tokensRelease(&set);
		return g_shell.lastStatus = 0;
	}
	if (buildPlan(&set, &plan))
		status = 2;
	else
	{
		for (int n = 0; n < plan.size; n++)
			applyAlias(&plan.parts[n]);
		Handler action = findInternal(plan.parts[0].argc, plan.parts[0].argv);
		if (plan.size == 1 && !plan.detached && action)
			status = runInside(&plan.parts[0], action);
		else
		{
			makeLabel(source, label, sizeof label);
			status = launch(&plan, label);
		}
	}
	tokensRelease(&set);
	return g_shell.lastStatus = status;
}
