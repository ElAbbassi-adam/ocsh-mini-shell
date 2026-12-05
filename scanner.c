/* scanner.c : transforme une ligne en jetons (guillemets, variables, substitutions). */
#include "shell.h"

typedef struct
{
	TextBuf   word;
	int       open;          /* un mot est en cours */
	int       disguised;     /* guillemet, \ ou $ : ce ne peut plus être un opérateur */
	int       failed;
	TokenSet *out;
} Scanner;

static TokenType classify(const char *word)
{
	static const struct { const char *mark; TokenType type; } operators[] = {
		{ "->", TK_CHAIN }, { "<", TK_FROM }, { ">", TK_INTO },
		{ ">>", TK_EXTEND }, { "&", TK_DETACH }
	};

	for (size_t n = 0; n < sizeof operators / sizeof *operators; n++)
		if (!strcmp(word, operators[n].mark))
			return operators[n].type;
	return TK_WORD;
}

static void closeWord(Scanner *sc)
{
	if (!sc->open)
		return;
	if (sc->out->total >= MAX_TOKENS)
	{
		if (!sc->failed)
			complain("analyse : trop de mots sur la ligne");
		sc->failed = 1;
	}
	else
	{
		Token *slot = &sc->out->items[sc->out->total++];
		slot->type = sc->disguised ? TK_WORD : classify(sc->word.data);
		slot->value = safeCopy(sc->word.data);
	}
	sc->word.length = 0;
	sc->word.data[0] = '\0';
	sc->open = 0;
	sc->disguised = 0;
}

static void feed(Scanner *sc, char letter)
{
	sc->open = 1;
	bufPush(&sc->word, letter);
}

/* Exécute inner dans un sous-shell et récupère tout ce qu'il écrit. */
static void captureOutput(const char *inner, TextBuf *result)
{
	int channel[2];

	if (pipe(channel) == -1)
	{
		complainSystem("pipe");
		return;
	}
	fflush(stdout);
	pid_t child = fork();
	if (child == 0)
	{
		close(channel[0]);
		dup2(channel[1], STDOUT_FILENO);
		close(channel[1]);
		g_shell.isInteractive = 0;
		signal(SIGINT, SIG_DFL);
		int status = runSource(inner);
		fflush(stdout);
		_exit(status);
	}
	close(channel[1]);
	if (child < 0)
		complainSystem("fork");
	else
	{
		char    chunk[512];
		ssize_t got;

		while ((got = read(channel[0], chunk, sizeof chunk)) != 0)
		{
			if (got < 0 && errno != EINTR)
				break;
			for (ssize_t n = 0; n < got; n++)
				bufPush(result, chunk[n]);
		}
		while (waitpid(child, NULL, 0) == -1 && errno == EINTR)
			;
	}
	close(channel[0]);
	while (result->length && result->data[result->length - 1] == '\n')
		result->data[--result->length] = '\0';
}

/* Remplace $(...) ou `...` ; renvoie la position du caractère fermant. */
static const char *expandCommand(Scanner *sc, const char *at, int quoted)
{
	const char *begin;
	const char *end;

	if (*at == '`')
	{
		begin = at + 1;
		end = strchr(begin, '`');
	}
	else
	{
		int  depth = 1;
		char quote = 0;

		begin = at + 2;
		for (end = begin; *end; end++)
		{
			if (quote)
				quote = (*end == quote) ? 0 : quote;
			else if (*end == '\'' || *end == '"')
				quote = *end;
			else if (*end == '(')
				depth++;
			else if (*end == ')' && --depth == 0)
				break;
		}
		if (!*end)
			end = NULL;
	}
	if (!end)
	{
		complain("analyse : substitution jamais refermée");
		sc->failed = 1;
		return NULL;
	}

	char *inner = safeCopy(begin);
	inner[end - begin] = '\0';
	TextBuf produced;
	bufInit(&produced);
	captureOutput(inner, &produced);

	/* Hors guillemets, le résultat est découpé en mots (sauf dans nom=valeur). */
	int keepWhole = quoted || looksLikeAssignment(sc->word.data);
	for (const char *p = produced.data; *p; p++)
	{
		if (!keepWhole && isspace((unsigned char)*p))
			closeWord(sc);
		else
		{
			sc->disguised = 1;
			feed(sc, *p);
		}
	}
	free(produced.data);
	free(inner);
	return end;
}

/* Remplace $nom, ${nom}, $? et $! ; renvoie la position du dernier caractère lu. */
static const char *expandVariable(Scanner *sc, const char *at)
{
	char        name[128];
	char        number[24];
	const char *value = NULL;
	const char *begin = at + 1;
	const char *last;
	size_t      length = 0;

	if (*begin == '?' || *begin == '!')
	{
		long figure = (*begin == '?') ? g_shell.lastStatus : (long)g_shell.lastAsyncPid;

		snprintf(number, sizeof number, "%ld", figure);
		if (*begin == '?' || figure)
			value = number;
		last = begin;
	}
	else
	{
		if (*begin == '{')
		{
			const char *brace = strchr(++begin, '}');

			if (!brace)
			{
				complain("analyse : il manque une accolade }");
				sc->failed = 1;
				return NULL;
			}
			length = (size_t)(brace - begin);
			last = brace;
		}
		else
		{
			while (isalnum((unsigned char)begin[length]) || begin[length] == '_')
				length++;
			if (!length)                  /* un $ isolé reste un $ */
			{
				feed(sc, '$');
				return at;
			}
			last = begin + length - 1;
		}
		if (length >= sizeof name)
			length = sizeof name - 1;
		memcpy(name, begin, length);
		name[length] = '\0';
		value = symbolGet(name);
	}
	sc->disguised = 1;
	if (value && *value)
	{
		sc->open = 1;
		bufAppend(&sc->word, value);
	}
	return last;
}

int scanLine(const char *source, TokenSet *out)
{
	Scanner sc = { .out = out };
	char    quote = 0;

	out->total = 0;
	bufInit(&sc.word);
	for (const char *at = source; *at && !sc.failed; at++)
	{
		char now = *at;

		if (quote == '\'')
		{
			if (now == '\'')
				quote = 0;
			else
				feed(&sc, now);
		}
		else if (now == '"' || (now == '\'' && !quote))
		{
			quote = quote ? 0 : now;
			sc.open = sc.disguised = 1;
		}
		else if (now == '\\' && at[1] && (!quote || strchr("\"\\$`", at[1])))
		{
			sc.disguised = 1;
			feed(&sc, *++at);
		}
		else if (now == '`' || (now == '$' && at[1] == '('))
		{
			at = expandCommand(&sc, at, quote != 0);
			if (!at)
				break;
		}
		else if (now == '$')
		{
			at = expandVariable(&sc, at);
			if (!at)
				break;
		}
		else if (!quote && isspace((unsigned char)now))
			closeWord(&sc);
		else
			feed(&sc, now);
	}
	if (quote && !sc.failed)
	{
		complain("analyse : guillemet jamais refermé");
		sc.failed = 1;
	}
	if (!sc.failed)
		closeWord(&sc);
	free(sc.word.data);
	if (sc.failed)
	{
		tokensRelease(out);
		return -1;
	}
	return 0;
}

void tokensRelease(TokenSet *set)
{
	while (set->total > 0)
		free(set->items[--set->total].value);
}
