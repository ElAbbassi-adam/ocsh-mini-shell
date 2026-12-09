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

/* État global du shell (défini ici, déclaré extern dans shell.h) : mode interactif, dernier code, Ctrl+C reçu, etc. */
ShellState g_shell;

/*
 * Gestionnaire de SIGINT (Ctrl+C), installé SEULEMENT pendant l'exécution d'une ligne.
 * Il se contente de lever un drapeau : les boucles de script le testent (halted)
 * pour s'arrêter. Au prompt, SIGINT est ignoré : Ctrl+C ne tue jamais le shell.
 */
static void onInterrupt(int signo)
{
	(void)signo;
	g_shell.gotCtrlC = 1;
}

/*
 * Exécute .ocshrc au démarrage (alias, variables, export...) : celui du dossier
 * courant s'il existe, sinon celui du dossier personnel $HOME. Un « quit » dedans
 * ne doit pas fermer le shell, d'où la remise de wantsExit à 0.
 */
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

/*
 * Si la ligne tapée ouvre un bloc (if / while / for) non refermé, lit les lignes
 * suivantes avec l'invite « ┆ » jusqu'à ce que blockBalance retombe à 0.
 * Renvoie -1 si l'entrée se termine avant la fin du bloc.
 */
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

/* Durée écoulée depuis « start » en secondes (horloge monotone), affichée dans l'invite. */
static double secondsSince(const struct timespec *start)
{
	struct timespec now;

	clock_gettime(CLOCK_MONOTONIC, &now);
	return (double)(now.tv_sec - start->tv_sec) + (double)(now.tv_nsec - start->tv_nsec) / 1e9;
}

/*
 * Boucle principale du shell (REPL), répétée jusqu'à quit ou Ctrl+D :
 *   1. tasksReport    annonce les jobs terminés pendant qu'on tapait
 *   2. buildPrompt    construit l'invite
 *   3. askLine        lit une ligne (NULL = Ctrl+D = fin)
 *   4. pastRecord     l'ajoute à l'historique
 *   5. completeBlock  complète un bloc if/for/while si besoin
 *   6. runSource      exécute (avec onInterrupt actif pendant ce temps)
 * Le chronomètre sert à afficher la durée dans l'invite.
 */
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

/*
 * Point d'entrée.
 *   - ./ocsh script.ocsh : mode script, on exécute le fichier et on sort.
 *   - sinon mode interactif : on repère si l'entrée est un terminal (isatty), on
 *     ignore SIGINT / SIGTSTP / SIGTTIN / SIGTTOU (le shell ne doit pas être arrêté
 *     par le terminal), on prépare la complétion, on affiche l'accueil, on lit
 *     .ocshrc, puis on entre dans converse().
 * SIGCHLD est surveillé dès le début (tasksInstallWatcher) pour ne laisser aucun zombie.
 */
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
