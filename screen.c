/* screen.c : couleurs, messages, aide, invite et saisie au clavier. */
#include "shell.h"
#ifdef USE_READLINE
#include <readline/history.h>
#include <readline/readline.h>
/* readline doit ignorer les codes couleur pour mesurer l'invite. */
#define HIDE_OPEN  "\001"
#define HIDE_CLOSE "\002"
#else
#define HIDE_OPEN  ""
#define HIDE_CLOSE ""
#endif

static const char *ownWords[] = {
	"go", "path", "say", "past", "osinfo", "info", "quit", "export", "jobs", "fg", "bg",
	"list", "show", "copy", "move", "del", "newdir", "newfile", "if", "while", "for", NULL
};

static const char *systemWords[] = {
	"ls", "cat", "cp", "mv", "rm", "mkdir", "touch", "grep", "sort", "head", "tail", "wc",
	"echo", "sleep", "find", "diff", "pwd", "clear", "man", "nano", "vim", "gcc", "make", NULL
};

/* Pas de couleur dans un fichier ou un pipe. */
const char *tint(const char *code)
{
	return isatty(STDOUT_FILENO) ? code : "";
}

void complain(const char *pattern, ...)
{
	int     shade = isatty(STDERR_FILENO);
	va_list extra;

	fprintf(stderr, "%s✖ ocsh · ", shade ? TINT_ALERT : "");
	va_start(extra, pattern);
	vfprintf(stderr, pattern, extra);
	va_end(extra);
	fprintf(stderr, "%s\n", shade ? TINT_OFF : "");
}

void complainSystem(const char *origin)
{
	complain("%s : %s", origin, strerror(errno));
}

static int smallest(int a, int b)
{
	return a < b ? a : b;
}

/* Distance d'édition (avec inversion de deux lettres), calculée sur trois lignes. */
static int editGap(const char *left, const char *right)
{
	int  grid[3][32];
	int  n = (int)strlen(left);
	int  m = (int)strlen(right);

	if (n > 30 || m > 30)
		return 99;
	for (int col = 0; col <= m; col++)
		grid[0][col] = col;
	for (int row = 1; row <= n; row++)
	{
		int *cur = grid[row % 3];
		int *up = grid[(row + 2) % 3];
		int *older = grid[(row + 1) % 3];

		cur[0] = row;
		for (int col = 1; col <= m; col++)
		{
			int swap = left[row - 1] != right[col - 1];

			cur[col] = smallest(smallest(up[col] + 1, cur[col - 1] + 1), up[col - 1] + swap);
			if (row > 1 && col > 1 && left[row - 1] == right[col - 2] && left[row - 2] == right[col - 1])
				cur[col] = smallest(cur[col], older[col - 2] + 1);
		}
	}
	return grid[n % 3][m];
}

static void closest(const char *typed, const char **pool, const char **winner, int *score)
{
	for (; *pool; pool++)
	{
		int gap = editGap(typed, *pool);

		if (gap < *score)
		{
			*score = gap;
			*winner = *pool;
		}
	}
}

void reportUnknown(const char *typed)
{
	const char *guess = NULL;
	int         score = strlen(typed) <= 3 ? 2 : 3;

	closest(typed, ownWords, &guess, &score);
	closest(typed, systemWords, &guess, &score);
	if (guess)
		complain("« %s » est inconnue. Essayez plutôt « %s »", typed, guess);
	else
		complain("« %s » est inconnue", typed);
}

static void waitMs(long ms)
{
	struct timespec delay = { 0, ms * 1000 * 1000 };

	fflush(stdout);
	nanosleep(&delay, NULL);
}

/* ---------- ouverture façon Tetris ---------- */
#define WELL_HEAD 5                       /* lignes libres au-dessus du logo */
#define LOGO_ROWS 5
#define LOGO_COLS 15
#define WELL_ROWS (WELL_HEAD + LOGO_ROWS)

/* Chaque lettre majuscule désigne une pièce ; le logo final écrit "ocsh". */
static const char *blueprint[LOGO_ROWS] = {
	"AAB DDD GGG J..",
	"A.B E.. G.. J..",
	"A.B E.. HHH KKK",
	"C.B E.. ..I K.L",
	"CCC EFF III K.L"
};

/* Ordre de chute : les pièces du bas d'abord. */
static const char dropOrder[] = "CFIKBEHLADGJ";

static int pieceTint(char piece)
{
	static const int shades[] = { 196, 208, 220, 202, 214, 203 };

	return shades[(piece - 'A') % 6];
}

/* Dessine la zone de chute : pièces déjà posées, plus la pièce qui tombe, décalée de lift lignes. */
static void drawWell(const char *landed, char falling, int lift, int flash, int first)
{
	for (int row = first; row < WELL_ROWS; row++)
	{
		fputs("   ", stdout);
		for (int col = 0; col < LOGO_COLS; col++)
		{
			int  here = row - WELL_HEAD;
			int  above = here + lift;
			char piece = 0;

			if (here >= 0 && isupper((unsigned char)blueprint[here][col])
			    && strchr(landed, blueprint[here][col]))
				piece = blueprint[here][col];
			if (falling && above >= 0 && above < LOGO_ROWS && blueprint[above][col] == falling)
				piece = falling;
			if (!piece)
				fputs("  ", stdout);
			else
				printf("\033[38;5;%dm██%s", flash ? 231 : pieceTint(piece), TINT_OFF);
		}
		putchar('\n');
	}
}

static void redrawWell(const char *landed, char falling, int lift, int flash, long ms)
{
	printf("\033[%dA", WELL_ROWS);         /* remonte en haut de la zone de chute */
	drawWell(landed, falling, lift, flash, 0);
	waitMs(ms);
}

static void playTetris(void)
{
	char landed[sizeof dropOrder] = "";

	fputs("\033[?25l", stdout);            /* curseur caché pendant l'animation */
	drawWell(landed, 0, 0, 0, 0);
	for (size_t n = 0; dropOrder[n]; n++)
	{
		char piece = dropOrder[n];
		int  top = LOGO_ROWS;

		for (int row = LOGO_ROWS - 1; row >= 0; row--)
			if (strchr(blueprint[row], piece))
				top = row;
		for (int lift = WELL_HEAD + top; lift > 0; lift--)
			redrawWell(landed, piece, lift, 0, 22);
		landed[n] = piece;
		redrawWell(landed, 0, 0, 0, 45);
	}
	for (int blink = 0; blink < 2; blink++) /* éclair final */
	{
		redrawWell(landed, 0, 0, 1, 90);
		redrawWell(landed, 0, 0, 0, 90);
	}
	/* on efface la zone de chute : seul le logo reste à l'écran */
	printf("\033[%dA\033[J", WELL_ROWS);
	drawWell(landed, 0, 0, 0, WELL_HEAD);
	fputs("\033[?25h", stdout);
}

void showWelcome(void)
{
	if (!isatty(STDOUT_FILENO))
		return;
	putchar('\n');
	playTetris();
	printf("\n   un shell. écrit en C.\n");
	waitMs(70);
	printf("   %sdirectement sur le noyau.%s\n\n", TINT_ORANGE, TINT_OFF);
	waitMs(70);
	printf("   %sAdam EL ABBASSI%s\n", TINT_GOLD, TINT_OFF);
	printf("   %sProjet 3 · Systèmes d'Exploitation · UIR%s\n\n", TINT_SLATE, TINT_OFF);
	printf("   %s●%s %s●%s %s●%s  tapez %sinfo%s pour l'aide, %squit%s pour sortir\n\n",
	       TINT_ALERT, TINT_OFF, TINT_ORANGE, TINT_OFF, TINT_GOLD, TINT_OFF,
	       TINT_ORANGE, TINT_OFF, TINT_ORANGE, TINT_OFF);
}

void showManual(void)
{
	static const char *sheet[][2] = {
		{ NULL, "Se déplacer et afficher" },
		{ "go <dossier>", "changer de dossier" },
		{ "path", "où suis-je ?" },
		{ "say <texte>", "écrire un texte" },
		{ "past", "revoir les commandes tapées" },
		{ "osinfo / info / quit", "cours / aide / sortie" },
		{ NULL, "Fichiers" },
		{ "list  show", "ls  cat" },
		{ "copy  move  del", "cp  mv  rm" },
		{ "newdir  newfile", "mkdir  touch" },
		{ NULL, "Combiner" },
		{ "a -> b", "relier deux commandes" },
		{ "> f   >> f   < f", "écrire, ajouter, lire" },
		{ "commande &", "lancer en arrière-plan" },
		{ "jobs  fg [n]  bg [n]", "gérer les tâches" },
		{ NULL, "Programmer" },
		{ "x=5  $x  ${x}", "variables" },
		{ "export x", "transmettre aux programmes" },
		{ "$?  $!", "dernier code, dernier pid en fond" },
		{ "$(cmd)  `cmd`", "insérer le résultat de cmd" },
		{ "if  while  for", "structures de contrôle" }
	};
	int section = 0;

	for (size_t n = 0; n < sizeof sheet / sizeof *sheet; n++)
	{
		if (!sheet[n][0])
		{
			printf("%s\n  %s%02d%s  %s%s%s\n", section ? "  ╰─\n" : "", tint(TINT_SLATE), section + 1,
			       tint(TINT_OFF), tint(TINT_RED), sheet[n][1], tint(TINT_OFF));
			printf("  %s╭──────────────────────%s\n", tint(TINT_ORANGE), tint(TINT_OFF));
			section++;
		}
		else
			printf("  %s│%s %s%-22s%s %s%s%s\n", tint(TINT_ORANGE), tint(TINT_OFF), tint(TINT_GOLD),
			       sheet[n][0], tint(TINT_OFF), tint(TINT_SLATE), sheet[n][1], tint(TINT_OFF));
	}
	printf("  ╰─\n\n");
}

static void paintInto(TextBuf *buf, const char *colour, const char *text)
{
	int shade = g_shell.isInteractive && isatty(STDOUT_FILENO);

	if (shade)
	{
		bufAppend(buf, HIDE_OPEN);
		bufAppend(buf, colour);
		bufAppend(buf, HIDE_CLOSE);
	}
	bufAppend(buf, text);
	if (shade)
		bufAppend(buf, HIDE_OPEN TINT_OFF HIDE_CLOSE);
}

/* Invite : [✘ code] [durée] ocsh ◆ dossier » */
void buildPrompt(char *target, size_t size, double elapsed, int showMarks)
{
	TextBuf line;
	char    here[PATH_SIZE] = "?";
	char    note[64];
	int     last = g_shell.lastStatus;
	size_t  base = strlen(g_shell.homeBase);

	bufInit(&line);
	if (showMarks && g_shell.isInteractive && last && last != 128 + SIGTSTP)
	{
		snprintf(note, sizeof note, "✘ %d ", last);
		paintInto(&line, TINT_ALERT, note);
	}
	if (showMarks && g_shell.isInteractive && elapsed >= 1.0)
	{
		snprintf(note, sizeof note, "⧗ %.1fs ", elapsed);
		paintInto(&line, TINT_SLATE, note);
	}
	paintInto(&line, TINT_RED TINT_STRONG, "ocsh");
	if (!getcwd(here, sizeof here))
		strcpy(here, "?");
	if (strcmp(here, g_shell.homeBase))
	{
		paintInto(&line, TINT_SLATE, " ◆ ");
		if (base && !strncmp(here, g_shell.homeBase, base) && here[base] == '/')
		{
			paintInto(&line, TINT_GOLD, ".");
			paintInto(&line, TINT_GOLD, here + base);
		}
		else
			paintInto(&line, TINT_GOLD, here);
	}
	paintInto(&line, last ? TINT_ALERT : TINT_ORANGE, " » ");
	snprintf(target, size, "%s", line.data);
	free(line.data);
}

/* Lit une ligne ; renvoie NULL à la fin de l'entrée. À libérer avec free. */
char *askLine(const char *prompt)
{
#ifdef USE_READLINE
	char *typed = readline(prompt);

	if (typed && *typed)
		add_history(typed);
	return typed;
#else
	char  *typed = NULL;
	size_t room = 0;

	fputs(prompt, stdout);
	fflush(stdout);
	ssize_t got = getline(&typed, &room, stdin);
	if (got < 0)
	{
		free(typed);
		return NULL;
	}
	if (got && typed[got - 1] == '\n')
		typed[got - 1] = '\0';
	return typed;
#endif
}

#ifdef USE_READLINE
static char *proposeWord(const char *stem, int again)
{
	static int    index;
	static size_t length;

	if (!again)
	{
		index = 0;
		length = strlen(stem);
	}
	while (ownWords[index])
	{
		const char *candidate = ownWords[index++];

		if (!strncmp(candidate, stem, length))
			return safeCopy(candidate);
	}
	return NULL;
}

/* Tab complète une commande en début d'instruction, sinon un nom de fichier. */
static char **onTab(const char *stem, int from, int to)
{
	int back = from - 1;

	(void)to;
	while (back >= 0 && rl_line_buffer[back] == ' ')
		back--;
	if (back < 0 || strchr(";(`", rl_line_buffer[back])
	    || (back > 0 && !strncmp(rl_line_buffer + back - 1, "->", 2)))
		return rl_completion_matches(stem, proposeWord);
	return NULL;
}
#endif

void setupCompletion(void)
{
#ifdef USE_READLINE
	rl_attempted_completion_function = onTab;
#endif
}
