/*
 * runner.c : exécute une ligne de commande.
 *
 * Le trajet d'une ligne tapée, dans l'ordre du fichier :
 *   1. runCommand()   reçoit la ligne (point d'entrée, tout en bas)
 *   2. scanLine()     la découpe en jetons (voir scanner.c)
 *   3. buildPlan()    range les jetons en segments séparés par "->"
 *   4. applyAlias()   remplace list, show, copy... par ls, cat, cp...
 *   5. runInside()    commande interne seule (go, path...) : dans le shell
 *      launch()       sinon : un fork par segment, reliés par des pipes
 */
#include "shell.h"

/* ------------------------------------------------------------------
 * Étape 3 : du tableau de jetons au plan d'exécution.
 *
 * Exemple : show f.txt -> wc -l > out.txt
 *   segment 0 : argv = { "show", "f.txt" }
 *   segment 1 : argv = { "wc", "-l" }, outputPath = "out.txt"
 * Renvoie 0 si la ligne est valide, -1 (après un message) sinon.
 * ------------------------------------------------------------------ */
static int buildPlan(TokenSet *set, Plan *plan)
{
	Segment *seg = plan->parts;           /* segment en cours de remplissage */

	memset(plan, 0, sizeof *plan);
	plan->size = 1;
	for (int n = 0; n < set->total; n++)
	{
		Token *tk = &set->items[n];

		switch (tk->type)
		{
		case TK_WORD:                     /* mot normal : un argument de plus */
			seg->argv[seg->argc++] = tk->value;
			break;
		case TK_CHAIN:                    /* "->" : on passe au segment suivant */
			if (!seg->argc)               /* rien avant la flèche : "-> wc" */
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
		case TK_FROM:                     /* <  >  >> : le mot suivant est un nom de fichier */
		case TK_INTO:
		case TK_EXTEND:
			if (n + 1 >= set->total || set->items[n + 1].type != TK_WORD)
			{
				complain("syntaxe : une redirection attend un nom de fichier");
				return -1;
			}
			if (tk->type == TK_FROM)
				seg->inputPath = set->items[++n].value;   /* ++n : on consomme le nom */
			else
			{
				seg->keepContent = (tk->type == TK_EXTEND);   /* >> garde le contenu */
				seg->outputPath = set->items[++n].value;
			}
			break;
		case TK_DETACH:                   /* & : seulement en dernière position */
			if (n != set->total - 1)
			{
				complain("syntaxe : & se place à la fin");
				return -1;
			}
			plan->detached = 1;
			break;
		}
	}
	if (!seg->argc)                       /* ligne finie par "->" : "show f.txt ->" */
	{
		complain("syntaxe : commande incomplète");
		return -1;
	}
	return 0;
}

/* Étape 4 : remplace le nom ocsh par la vraie commande Unix (list -> ls, etc.). */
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
		if (n == 0)                       /* list : on insère --color=auto après "ls" */
		{
			/* on décale les arguments d'une case vers la droite (le +1 copie le NULL final) */
			memmove(seg->argv + 2, seg->argv + 1, (size_t)seg->argc * sizeof *seg->argv);
			seg->argv[1] = "--color=auto";
			seg->argc++;
		}
		return;
	}
}

/* ------------------------------------------------------------------
 * Redirections.
 * plugFile : ouvre un fichier et le branche sur un descripteur standard.
 *   target = 0 (STDIN) ou 1 (STDOUT).
 *   Après dup2(fd, target), le descripteur target pointe vers le fichier :
 *   tout ce que le programme lira ou écrira sur 0 ou 1 ira dans le fichier.
 * ------------------------------------------------------------------ */
static int plugFile(const char *path, int flags, int target)
{
	int fd = open(path, flags, 0644);     /* 0644 : droits si le fichier est créé */

	if (fd == -1)
	{
		complainSystem(path);
		return -1;
	}
	if (fd != target)
	{
		dup2(fd, target);                 /* target devient une copie de fd */
		close(fd);                        /* l'original ne sert plus */
	}
	return 0;
}

/* Applique les redirections < et > / >> d'un segment. Renvoie 0 si tout va bien. */
static int redirect(const Segment *seg)
{
	if (seg->inputPath && plugFile(seg->inputPath, O_RDONLY, STDIN_FILENO))
		return -1;
	if (seg->outputPath)
	{
		/* > vide le fichier (O_TRUNC), >> écrit à la fin (O_APPEND) */
		int mode = O_WRONLY | O_CREAT | (seg->keepContent ? O_APPEND : O_TRUNC);

		if (plugFile(seg->outputPath, mode, STDOUT_FILENO))
			return -1;
	}
	return 0;
}

/* ------------------------------------------------------------------
 * Étape 5a : commande interne seule, exécutée dans le shell lui-même.
 *
 * Pas de fork ici : "go" doit changer le dossier du shell. Dans un fils,
 * le chdir disparaîtrait avec lui.
 * Comme la redirection modifie les descripteurs 0 et 1 du shell, on les
 * sauvegarde d'abord (fcntl) et on les restaure ensuite : sinon le shell
 * continuerait à écrire dans le fichier après "say hi > f.txt".
 * ------------------------------------------------------------------ */
static int runInside(Segment *seg, Handler action)
{
	int keepIn, keepOut, status = 1;

	fflush(stdout);                       /* vide le tampon avant de changer de sortie */
	keepIn = fcntl(STDIN_FILENO, F_DUPFD_CLOEXEC, 10);    /* copie de l'entrée (numéro >= 10) */
	keepOut = fcntl(STDOUT_FILENO, F_DUPFD_CLOEXEC, 10);  /* copie de la sortie */
	if (!redirect(seg))
		status = action(seg->argc, seg->argv);            /* la commande interne s'exécute */
	fflush(stdout);                       /* le texte doit partir AVANT la restauration */
	dup2(keepIn, STDIN_FILENO);           /* on remet l'entrée d'origine */
	dup2(keepOut, STDOUT_FILENO);         /* on remet la sortie d'origine */
	close(keepIn);
	close(keepOut);
	return status;
}

/* ------------------------------------------------------------------
 * Étape 5b : le code du processus fils. Cette fonction ne revient jamais :
 * elle se termine par execvp (le fils devient un autre programme) ou _exit.
 *
 * group    : groupe de processus à rejoindre (0 pour le premier segment,
 *            qui crée le groupe)
 * detached : 1 si la ligne finit par & (le fils ne prend pas le terminal)
 * source   : tube à brancher sur l'entrée (-1 si premier segment)
 * link     : tube vers le segment suivant (link[1] = -1 si dernier)
 * ------------------------------------------------------------------ */
static void becomeSegment(Segment *seg, pid_t group, int detached, int source, const int link[2])
{
	signal(SIGINT, SIG_DFL);              /* tout de suite : aucun Ctrl+C perdu */
	if (g_shell.isInteractive)
	{
		setpgid(0, group);                /* tout le pipeline partage un même groupe */
		if (!group && !detached)
			tcsetpgrp(STDIN_FILENO, getpid());   /* au premier plan : le fils reçoit le clavier */
	}
	/* Le shell ignore ces signaux ; un programme normal doit les recevoir.
	 * On les rétablit APRÈS tcsetpgrp, sinon SIGTTOU arrêterait le fils. */
	signal(SIGTSTP, SIG_DFL);
	signal(SIGTTIN, SIG_DFL);
	signal(SIGTTOU, SIG_DFL);

	if (source != -1)                     /* a -> b : l'entrée de b est le tube de a */
	{
		dup2(source, STDIN_FILENO);
		close(source);
	}
	if (link[1] != -1)                    /* a -> b : la sortie de a va dans le tube */
	{
		close(link[0]);                   /* a n'a pas besoin du côté lecture */
		dup2(link[1], STDOUT_FILENO);
		close(link[1]);
	}
	/* Les redirections viennent en dernier : "a < f" ou "a > f" l'emportent sur le tube. */
	if (redirect(seg))
		_exit(1);

	/* Commande interne dans un pipe ou en arrière-plan : on l'exécute dans ce fils. */
	Handler action = findInternal(seg->argc, seg->argv);
	if (action)
	{
		g_shell.isInteractive = 0;
		int status = action(seg->argc, seg->argv);
		fflush(stdout);
		_exit(status);
	}
	/* Commande externe : execvp remplace ce processus par le programme demandé.
	 * Si on arrive à la ligne suivante, c'est que l'exec a échoué. */
	execvp(seg->argv[0], seg->argv);
	if (errno == ENOENT)                  /* le programme n'existe pas */
	{
		reportUnknown(seg->argv[0]);
		_exit(127);                       /* 127 : convention "commande introuvable" */
	}
	complainSystem(seg->argv[0]);
	_exit(126);                           /* 126 : trouvée mais non exécutable */
}

/* ------------------------------------------------------------------
 * Étape 5b (suite) : lance tous les segments dans un même groupe.
 *
 * Pour chaque segment : (1) créer un tube vers le suivant, (2) fork,
 * (3) le fils appelle becomeSegment, (4) le père note le pid et ferme
 * ses copies des tubes. Ensuite : arrière-plan, ou attente au premier plan.
 * ------------------------------------------------------------------ */
static int launch(Plan *plan, const char *label)
{
	sigset_t saved;
	pid_t    group = 0;                   /* pid du premier fils = identifiant du groupe */
	int      source = -1;                 /* extrémité lecture du tube précédent */

	fflush(stdout);                       /* sinon le fils hériterait du tampon et l'afficherait */
	tasksHold(&saved);                    /* aucun SIGCHLD avant l'inscription */
	Task *task = taskReserve(label);      /* case du tableau des jobs */
	if (!task)
	{
		tasksResume(&saved);
		return 1;
	}
	task->inFront = !plan->detached;
	for (int n = 0; n < plan->size; n++)
	{
		int link[2] = { -1, -1 };         /* link[0] : lecture, link[1] : écriture */

		if (n + 1 < plan->size && pipe(link) == -1)   /* un tube seulement s'il y a un suivant */
		{
			complainSystem("pipe");
			break;
		}
		pid_t child = fork();
		if (child == 0)                   /* ---- on est dans le FILS ---- */
		{
			tasksResume(&saved);          /* le masque de signaux est hérité : on le lève */
			becomeSegment(&plan->parts[n], group, plan->detached, source, link);
		}
		/* ---- on est dans le PÈRE ---- */
		/* On ferme ce qui ne sert plus. Si le père gardait une copie du côté
		 * écriture, le lecteur ne verrait jamais la fin du fichier et bloquerait. */
		if (source != -1)
			close(source);
		if (link[1] != -1)
			close(link[1]);
		source = link[0];                 /* le prochain fils lira ici */
		if (child < 0)
		{
			complainSystem("fork");
			break;
		}
		if (!group)
			group = child;                /* le premier fils devient chef du groupe */
		if (g_shell.isInteractive)
			setpgid(child, group);        /* fait aussi côté père : évite une course avec le fils */
		task->pids[task->members] = child;
		task->states[task->members] = PROC_ACTIVE;
		task->members++;
	}
	if (source != -1)
		close(source);
	task->group = group;
	if (!task->members)                   /* rien n'a pu être lancé */
	{
		task->taken = 0;
		tasksResume(&saved);
		return 1;
	}
	if (plan->detached)                   /* commande & : on n'attend pas */
	{
		g_shell.lastAsyncPid = task->pids[task->members - 1];   /* valeur de $! */
		printf("%s● job %d lancé%s  pid %ld\n", tint(TINT_GOLD), taskNumber(task),
		       tint(TINT_OFF), (long)group);
		tasksResume(&saved);
		return 0;
	}
	if (g_shell.isInteractive)
		tcsetpgrp(STDIN_FILENO, group);   /* le groupe reçoit le clavier (Ctrl+C, Ctrl+Z) */
	tasksResume(&saved);
	return taskWaitFront(task);           /* attend la fin ; le code de retour devient $? */
}

/* Nom affiché par jobs : la ligne tapée, sans le & final. */
static void makeLabel(const char *source, char *label, size_t size)
{
	snprintf(label, size, "%s", source);
	size_t end = strlen(label);
	while (end && (label[end - 1] == '&' || isspace((unsigned char)label[end - 1])))
		label[--end] = '\0';
}

/* ------------------------------------------------------------------
 * Point d'entrée : exécute une ligne et renvoie son code de retour.
 * Ce code est aussi mémorisé dans lastStatus (c'est la valeur de $?).
 * Codes : 0 = succès, 2 = erreur de syntaxe, 127 = commande introuvable,
 *         128 + n = tué par le signal n (130 pour Ctrl+C).
 * ------------------------------------------------------------------ */
int runCommand(const char *source)
{
	TokenSet set;
	Plan     plan;
	char     label[TITLE_SIZE];
	int      status;

	if (scanLine(source, &set))           /* erreur de guillemet, d'accolade... */
		return g_shell.lastStatus = 2;
	if (!set.total)                       /* ligne vide ou seulement des espaces */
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
		/* Une commande interne SEULE (ni pipe ni &) tourne dans le shell, sans fork. */
		if (plan.size == 1 && !plan.detached && action)
			status = runInside(&plan.parts[0], action);
		else
		{
			makeLabel(source, label, sizeof label);
			status = launch(&plan, label);
		}
	}
	tokensRelease(&set);                  /* libère les mots alloués par le scanner */
	return g_shell.lastStatus = status;
}
