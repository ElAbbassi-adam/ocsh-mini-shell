/* memory.c : allocations, texte extensible et variables du shell. */
#include "shell.h"

typedef struct
{
	char *key;
	char *content;
} Symbol;

static Symbol table[MAX_SYMBOLS];
static int    tableSize = 0;

void *safeAlloc(void *old, size_t size)
{
	void *fresh = realloc(old, size);

	if (!fresh)
	{
		perror("ocsh");
		exit(EXIT_FAILURE);
	}
	return fresh;
}

char *safeCopy(const char *text)
{
	char *twin = safeAlloc(NULL, strlen(text) + 1);

	return strcpy(twin, text);
}

void bufInit(TextBuf *buf)
{
	buf->room = 32;
	buf->length = 0;
	buf->data = safeAlloc(NULL, buf->room);
	buf->data[0] = '\0';
}

void bufPush(TextBuf *buf, char letter)
{
	if (buf->length + 2 > buf->room)
	{
		buf->room *= 2;
		buf->data = safeAlloc(buf->data, buf->room);
	}
	buf->data[buf->length++] = letter;
	buf->data[buf->length] = '\0';
}

void bufAppend(TextBuf *buf, const char *text)
{
	while (*text)
		bufPush(buf, *text++);
}

/* Un identifiant commence par une lettre ou _, puis lettres, chiffres ou _. */
int isIdentifier(const char *text, size_t length)
{
	if (length == 0 || !(isalpha((unsigned char)text[0]) || text[0] == '_'))
		return 0;
	for (size_t at = 1; at < length; at++)
		if (!(isalnum((unsigned char)text[at]) || text[at] == '_'))
			return 0;
	return 1;
}

int looksLikeAssignment(const char *text)
{
	const char *sign = strchr(text, '=');

	return sign && isIdentifier(text, (size_t)(sign - text));
}

static Symbol *symbolFind(const char *key)
{
	for (Symbol *cell = table; cell < table + tableSize; cell++)
		if (!strcmp(cell->key, key))
			return cell;
	return NULL;
}

/* Variable du shell d'abord, environnement ensuite. */
const char *symbolGet(const char *key)
{
	Symbol *cell = symbolFind(key);

	return cell ? cell->content : getenv(key);
}

int symbolSet(const char *key, const char *content)
{
	Symbol *cell = symbolFind(key);

	if (!cell)
	{
		if (tableSize == MAX_SYMBOLS)
		{
			complain("variables : la table est pleine");
			return 1;
		}
		cell = &table[tableSize++];
		cell->key = safeCopy(key);
		cell->content = NULL;
	}
	char *fresh = safeCopy(content);
	free(cell->content);
	cell->content = fresh;
	if (getenv(key))                      /* déjà exportée : on synchronise */
		setenv(key, content, 1);
	return 0;
}

int symbolExport(const char *key)
{
	const char *content = symbolGet(key);

	if (setenv(key, content ? content : "", 1) == -1)
	{
		complainSystem("export");
		return 1;
	}
	return 0;
}
