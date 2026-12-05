/* internals.c : commandes exécutées par le shell lui-même, sans exec. */
#include "shell.h"

static char *journal[PAST_DEPTH];
static long  journalCount = 0;

/* Historique circulaire : on garde les PAST_DEPTH dernières lignes. */
void pastRecord(const char *entry)
{
	char **slot = &journal[journalCount % PAST_DEPTH];

	free(*slot);
	*slot = safeCopy(entry);
	journalCount++;
}

static int doPast(int argc, char **argv)
{
	long first = journalCount > PAST_DEPTH ? journalCount - PAST_DEPTH : 0;

	(void)argc;
	(void)argv;
	for (long n = first; n < journalCount; n++)
		printf("%s%4ld │%s %s\n", tint(TINT_SLATE), n + 1, tint(TINT_OFF), journal[n % PAST_DEPTH]);
	return 0;
}

static int doQuit(int argc, char **argv)
{
	(void)argc;
	(void)argv;
	g_shell.wantsExit = 1;
	return 0;
}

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

static int doSay(int argc, char **argv)
{
	for (int n = 1; n < argc; n++)
		printf("%s%s", n > 1 ? " " : "", argv[n]);
	putchar('\n');
	return 0;
}

static int doOsInfo(int argc, char **argv)
{
	(void)argc;
	(void)argv;
	printf("%sSystèmes d'Exploitation -- UIR/ESIN%s\n", tint(TINT_RED), tint(TINT_OFF));
	return 0;
}

static int doInfo(int argc, char **argv)
{
	(void)argc;
	(void)argv;
	showManual();
	return 0;
}

/* nom=valeur */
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

static int doJobs(int argc, char **argv)
{
	(void)argc;
	(void)argv;
	tasksPrint();
	return 0;
}

static int doFg(int argc, char **argv)
{
	return taskForeground(argc > 1 ? argv[1] : NULL);
}

static int doBg(int argc, char **argv)
{
	return taskBackground(argc > 1 ? argv[1] : NULL);
}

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

Handler findInternal(int argc, char **argv)
{
	for (size_t n = 0; n < sizeof registry / sizeof *registry; n++)
		if (!strcmp(argv[0], registry[n].word))
			return registry[n].action;
	if (argc == 1 && looksLikeAssignment(argv[0]))
		return doAssign;
	return NULL;
}
