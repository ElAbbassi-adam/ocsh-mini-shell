/*
 * ocsh : mini-shell en C (module Systèmes d'Exploitation, UIR).
 *
 *   main.c       démarrage, .ocshrc et boucle de lecture
 *   scanner.c    découpage en jetons, variables, substitutions
 *   runner.c     alias, redirections, pipes, fork/exec
 *   tasks.c      SIGCHLD, jobs, fg, bg
 *   internals.c  commandes internes
 *   script.c     if, while, for
 *   screen.c     couleurs, aide, invite, complétion
 *   memory.c     variables et texte extensible
 */
#include "shell.h"

ShellState g_shell;

static void onInterrupt(int signo)
{
	(void)signo;
	g_shell.gotCtrlC = 1;
}

/* .ocshrc du dossier courant, sinon celui du dossier personnel. */
static void loadStartupFile(void)
{
	char        path[PATH_SIZE + 16] = ".ocshrc";
	const char *home = getenv("HOME");

	if (access(path, R_OK))
	{
		if (!home)
			return;
		snprintf(path, sizeof path, "%s/.ocshrc", home);
		if (access(path, R_OK))
			return;
	}
	runFile(path);
	g_shell.wantsExit = 0;
}

/* Si un if/while/for reste ouvert, lit les lignes suivantes. */
static int completeBlock(TextBuf *source)
{
	while (blockBalance(source->data) > 0)
	{
		char *more = askLine("  ┆ ");

		if (!more)
			return -1;
		bufPush(source, '\n');
		bufAppend(source, more);
		free(more);
	}
	return 0;
}

static double secondsSince(const struct timespec *start)
{
	struct timespec now;

	clock_gettime(CLOCK_MONOTONIC, &now);
	return (double)(now.tv_sec - start->tv_sec) + (double)(now.tv_nsec - start->tv_nsec) / 1e9;
}

static void converse(void)
{
	double elapsed = 0;
	int    showMarks = 0;

	while (!g_shell.wantsExit)
	{
		char prompt[PATH_SIZE * 2];

		tasksReport();
		buildPrompt(prompt, sizeof prompt, elapsed, showMarks);
		char *typed = askLine(prompt);
		if (!typed)
		{
			putchar('\n');
			break;
		}
		if (typed[strspn(typed, " \t")])
		{
			TextBuf         source;
			struct timespec start;

			pastRecord(typed);
			bufInit(&source);
			bufAppend(&source, typed);
			if (completeBlock(&source))
				complain("script : bloc resté ouvert");
			else
			{
				g_shell.gotCtrlC = 0;
				signal(SIGINT, onInterrupt);
				clock_gettime(CLOCK_MONOTONIC, &start);
				runSource(source.data);
				elapsed = secondsSince(&start);
				showMarks = 1;
				signal(SIGINT, SIG_IGN);
			}
			free(source.data);
		}
		free(typed);
	}
}

int main(int argc, char **argv)
{
	tasksInstallWatcher();
	if (argc > 1)
		return runFile(argv[1]);

	g_shell.isInteractive = isatty(STDIN_FILENO);
	if (!getcwd(g_shell.homeBase, sizeof g_shell.homeBase))
		g_shell.homeBase[0] = '\0';
	signal(SIGINT, SIG_IGN);
	if (g_shell.isInteractive)
	{
		signal(SIGTSTP, SIG_IGN);
		signal(SIGTTIN, SIG_IGN);
		signal(SIGTTOU, SIG_IGN);
	}
	setupCompletion();
	showWelcome();
	loadStartupFile();
	converse();
	return 0;
}
