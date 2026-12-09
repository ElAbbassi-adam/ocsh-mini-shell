/* tasks.c : suivi des processus lancés (SIGCHLD, jobs, fg, bg). */
#include "shell.h"

/*
 * Table des jobs (32 cases). Une case = un pipeline lancé par le shell :
 * ses pids, l'état de chaque processus, son code de retour, son libellé.
 * Ce tableau est partagé entre le code normal et le gestionnaire de signal,
 * d'où les blocages de SIGCHLD (tasksHold) autour de chaque accès.
 */
static Task board[MAX_TASKS];

/*
 * Transforme le statut brut de waitpid en code de retour à la façon des shells :
 *   - sortie normale        -> le code passé à exit() (0 = succès)
 *   - tué par un signal     -> 128 + numéro du signal (Ctrl+C donne 130)
 */
int decodeStatus(int raw)
{
	if (WIFEXITED(raw))
		return WEXITSTATUS(raw);
	if (WIFSIGNALED(raw))
		return 128 + WTERMSIG(raw);
	return 1;
}

/*
 * Gestionnaire de SIGCHLD : SEUL endroit qui récolte les fils des jobs.
 * Le noyau envoie SIGCHLD quand un fils se termine, s'arrête (Ctrl+Z) ou reprend.
 * Pour chaque processus encore suivi, waitpid(WNOHANG|WUNTRACED|WCONTINUED) :
 *   - WNOHANG    : ne jamais bloquer dans un gestionnaire de signal
 *   - WUNTRACED  : signaler aussi les arrêts, pas seulement les fins
 *   - WCONTINUED : signaler les reprises (SIGCONT)
 * Récolter ici évite les zombies, même pour les jobs lancés avec &.
 * errno est sauvegardé puis restauré : le gestionnaire ne doit pas fausser
 * l'errno du code qu'il a interrompu.
 */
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
				/* Le code du pipeline est celui de sa DERNIÈRE commande (comme bash). */
				if (m == t->members - 1)
					t->exitValue = decodeStatus(raw);
				/* Tué par Ctrl+C : on le retient pour arrêter aussi les boucles de script. */
				if (WIFSIGNALED(raw) && WTERMSIG(raw) == SIGINT)
					t->brokenByUser = 1;
			}
		}
	}
	errno = keptErrno;
}

/*
 * Installe onChildEvent comme gestionnaire de SIGCHLD (appelé au démarrage).
 * sigaction est préféré à signal() : comportement bien défini, et SA_RESTART
 * relance automatiquement les appels système interrompus (read, par exemple).
 */
void tasksInstallWatcher(void)
{
	struct sigaction watch;

	memset(&watch, 0, sizeof watch);
	watch.sa_handler = onChildEvent;
	watch.sa_flags = SA_RESTART;
	sigemptyset(&watch.sa_mask);
	sigaction(SIGCHLD, &watch, NULL);
}

/*
 * Bloque SIGCHLD le temps de toucher au tableau des jobs (ou de lancer un fils).
 * Le signal reste en attente et sera délivré au déblocage : rien n'est perdu.
 * L'ancien masque est rendu dans *saved pour pouvoir le remettre.
 */
void tasksHold(sigset_t *saved)
{
	sigset_t only;

	sigemptyset(&only);
	sigaddset(&only, SIGCHLD);
	sigprocmask(SIG_BLOCK, &only, saved);
}

/* Remet le masque de signaux d'avant tasksHold (débloque SIGCHLD). */
void tasksResume(const sigset_t *saved)
{
	sigprocmask(SIG_SETMASK, saved, NULL);
}

/*
 * État global d'un job à partir de celui de ses processus :
 * actif si l'un tourne encore, sinon en pause si l'un est arrêté, sinon terminé.
 */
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

/* Numéro de job affiché à l'utilisateur : position dans le tableau + 1. */
int taskNumber(const Task *task)
{
	return (int)(task - board) + 1;
}

/* Remet une case à zéro et la marque occupée avec le texte de la commande. */
static Task *prepare(Task *t, const char *label)
{
	memset(t, 0, sizeof *t);
	t->taken = 1;
	snprintf(t->label, sizeof t->label, "%s", label);
	return t;
}

/*
 * Cherche une case libre pour un nouveau job ; NULL si le tableau est plein.
 * En mode script personne n'appelle tasksReport : on recycle alors les jobs finis.
 */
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

/* Affiche une ligne d'état : « ● job N terminé / en pause / relancé  commande ». */
static void announce(const Task *t, const char *colour, const char *what)
{
	printf("%s● job %d %s%s  %s\n", tint(colour), taskNumber(t), what, tint(TINT_OFF), t->label);
}

/*
 * Attend un job au premier plan jusqu'à sa fin ou son arrêt (Ctrl+Z).
 * Principe : SIGCHLD est bloqué, puis sigsuspend(&open) le débloque ET endort
 * le shell en une seule opération atomique. Avec un simple pause(), un SIGCHLD
 * arrivant entre le test et la pause serait manqué et le shell dormirait pour toujours.
 * La boucle while revérifie l'état car sigsuspend peut se réveiller pour un autre signal.
 * À la fin, le shell reprend le terminal (tcsetpgrp) et renvoie le code du job.
 */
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
		/* Le job est fini ou arrêté : le terminal revient au groupe du shell. */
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

/*
 * Appelée avant chaque invite : annonce les jobs d'arrière-plan terminés
 * (puis libère leur case) ou mis en pause (une seule fois).
 */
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

/* Commande « jobs » : liste les jobs vivants avec numéro, groupe, état et commande. */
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

/*
 * Choisit le job visé par fg/bg : « 2 » ou « %2 », ou à défaut le plus récent
 * qui ne soit ni au premier plan ni terminé.
 */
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

/*
 * Relance un job arrêté avec SIGCONT. En interactif, kill(-groupe) atteint tout
 * le pipeline d'un coup ; en script il n'y a pas de groupes, on envoie pid par pid.
 */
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

/*
 * Commande « fg » : ramène un job au premier plan. Il reçoit le terminal
 * (tcsetpgrp), est relancé par SIGCONT, puis on l'attend comme une commande normale.
 */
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

/* Commande « bg » : relance un job arrêté en arrière-plan, sans lui donner le terminal ni l'attendre. */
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
