/* internals.c : commandes exécutées par le shell lui-même, sans exec. */
#include "shell.h"

/*
 * Historique : tampon CIRCULAIRE de PAST_DEPTH (100) lignes.
 * journalCount compte toutes les lignes jamais saisies ; la case utilisée est
 * journalCount % PAST_DEPTH, donc la 101e ligne remplace la 1re.
 */
static char *journal[PAST_DEPTH];
static long  journalCount = 0;

/* Enregistre une ligne tapée (appelée par converse) en libérant l'ancienne de la case. */
void pastRecord(const char *entry)
{
	char **slot = &journal[journalCount % PAST_DEPTH];

	free(*slot);
	*slot = safeCopy(entry);
	journalCount++;
}

/* Commande « past » : affiche les 100 dernières lignes, numérotées depuis la plus ancienne conservée. */
static int doPast(int argc, char **argv)
{
	long first = journalCount > PAST_DEPTH ? journalCount - PAST_DEPTH : 0;

	(void)argc;
	(void)argv;
	for (long n = first; n < journalCount; n++)
		printf("%s%4ld │%s %s\n", tint(TINT_SLATE), n + 1, tint(TINT_OFF), journal[n % PAST_DEPTH]);
	return 0;
}

/* Commande « quit » : demande simplement à la boucle principale de s'arrêter. */
static int doQuit(int argc, char **argv)
{
	(void)argc;
	(void)argv;
	g_shell.wantsExit = 1;
	return 0;
}

/* Commande « path » : affiche le dossier courant (getcwd), équivalent de pwd. */
static int doPath(int argc, char **argv)
{
	char here[PATH_SIZE];

	(void)argc;
	(void)argv;
	if (!getcwd(here, sizeof here))
	{
		complainSystem("path");
		return 1;
	}
	printf("%s%s%s\n", tint(TINT_GOLD), here, tint(TINT_OFF));
	return 0;
}

/*
 * Commande « go » : change de dossier avec chdir (équivalent de cd).
 * Elle DOIT s'exécuter dans le shell lui-même : le dossier courant est une
 * propriété du processus, un fils qui ferait chdir mourrait sans rien changer.
 */
static int doGo(int argc, char **argv)
{
	if (argc < 2)
	{
		complain("go : indiquez un dossier (go <dossier>)");
		return 1;
	}
	if (chdir(argv[1]) == -1)
	{
		complainSystem(argv[1]);
		return 1;
	}
	return 0;
}

/* Commande « say » : affiche ses arguments séparés par un espace (équivalent de echo). */
static int doSay(int argc, char **argv)
{
	for (int n = 1; n < argc; n++)
		printf("%s%s", n > 1 ? " " : "", argv[n]);
	putchar('\n');
	return 0;
}

/* Commande « osinfo » : affiche l'intitulé du module demandé par le sujet. */
static int doOsInfo(int argc, char **argv)
{
	(void)argc;
	(void)argv;
	printf("%sSystèmes d'Exploitation -- UIR/ESIN%s\n", tint(TINT_RED), tint(TINT_OFF));
	return 0;
}

/* Commande « info » : affiche l'aide (voir showManual dans screen.c). */
static int doInfo(int argc, char **argv)
{
	(void)argc;
	(void)argv;
	showManual();
	return 0;
}

/*
 * Affectation « nom=valeur » : crée ou modifie une variable du shell.
 * Reconnue par findInternal quand le mot ressemble à nom=valeur.
 */
static int doAssign(int argc, char **argv)
{
	char *pair = safeCopy(argv[0]);
	char *sign = strchr(pair, '=');

	(void)argc;
	*sign = '\0';
	int status = symbolSet(pair, sign + 1);
	free(pair);
	return status;
}

/*
 * Commande « export NOM » ou « export NOM=valeur » : fait passer la variable dans
 * l'ENVIRONNEMENT (setenv), donc visible des programmes lancés par le shell.
 * Une variable non exportée reste privée à ocsh.
 */
static int doExport(int argc, char **argv)
{
	int status = 0;

	for (int n = 1; n < argc; n++)
	{
		char *item = safeCopy(argv[n]);
		char *sign = strchr(item, '=');

		if (sign)
			*sign = '\0';
		if (!isIdentifier(item, strlen(item)))
		{
			complain("export : nom refusé « %s »", argv[n]);
			status = 1;
		}
		else if ((sign && symbolSet(item, sign + 1)) || symbolExport(item))
			status = 1;
		free(item);
	}
	return status;
}

/* Commande « jobs » : liste les tâches en cours (voir tasksPrint). */
static int doJobs(int argc, char **argv)
{
	(void)argc;
	(void)argv;
	tasksPrint();
	return 0;
}

/* Commande « fg [n] » : ramène un job au premier plan. */
static int doFg(int argc, char **argv)
{
	return taskForeground(argc > 1 ? argv[1] : NULL);
}

/* Commande « bg [n] » : relance un job arrêté en arrière-plan. */
static int doBg(int argc, char **argv)
{
	return taskBackground(argc > 1 ? argv[1] : NULL);
}

/*
 * Registre des commandes internes : tableau « nom -> fonction ».
 * Toutes ont la même signature (type Handler : int f(int argc, char **argv)),
 * ce qui permet de les appeler par pointeur de fonction. Pour ajouter une
 * commande : écrire doXxx puis ajouter une ligne ici.
 */
static const struct
{
	const char *word;
	Handler     action;
} registry[] = {
	{ "go", doGo },         { "path", doPath },     { "say", doSay },
	{ "past", doPast },     { "info", doInfo },     { "osinfo", doOsInfo },
	{ "export", doExport }, { "jobs", doJobs },     { "fg", doFg },
	{ "bg", doBg },         { "quit", doQuit }
};

/*
 * Cherche si argv[0] est une commande interne ; renvoie sa fonction, sinon NULL.
 * Cas particulier : un mot unique de la forme nom=valeur est une affectation.
 */
Handler findInternal(int argc, char **argv)
{
	for (size_t n = 0; n < sizeof registry / sizeof *registry; n++)
		if (!strcmp(argv[0], registry[n].word))
			return registry[n].action;
	if (argc == 1 && looksLikeAssignment(argv[0]))
		return doAssign;
	return NULL;
}
