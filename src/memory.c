/* memory.c : allocations, texte extensible et variables du shell. */
#include "shell.h"

/* Une variable du shell : un nom et sa valeur (deux chaînes allouées). */
typedef struct
{
	char *key;
	char *content;
} Symbol;

/* Table des variables (64 maximum) ; tableSize = nombre de cases utilisées. */
static Symbol table[MAX_SYMBOLS];
static int    tableSize = 0;

/*
 * realloc avec contrôle : si la mémoire manque, on affiche l'erreur et on quitte
 * proprement au lieu de continuer avec un pointeur NULL.
 * safeAlloc(NULL, n) se comporte comme malloc.
 */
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

/* Copie une chaîne dans un nouveau bloc (équivalent de strdup, avec contrôle). */
char *safeCopy(const char *text)
{
	char *twin = safeAlloc(NULL, strlen(text) + 1);

	return strcpy(twin, text);
}

/* Initialise un tampon de texte extensible (32 octets au départ). */
void bufInit(TextBuf *buf)
{
	buf->room = 32;
	buf->length = 0;
	buf->data = safeAlloc(NULL, buf->room);
	buf->data[0] = '\0';
}

/*
 * Ajoute un caractère ; la capacité double quand elle est pleine.
 * Le texte est toujours terminé par '\0' : on peut l'utiliser comme une chaîne C.
 * Utile car on ignore à l'avance la taille d'un mot ou d'une sortie $(...).
 */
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

/* Ajoute toute une chaîne à la fin du tampon. */
void bufAppend(TextBuf *buf, const char *text)
{
	while (*text)
		bufPush(buf, *text++);
}

/* Vrai si les « length » premiers caractères forment un nom valide de variable. */
int isIdentifier(const char *text, size_t length)
{
	if (length == 0 || !(isalpha((unsigned char)text[0]) || text[0] == '_'))
		return 0;
	for (size_t at = 1; at < length; at++)
		if (!(isalnum((unsigned char)text[at]) || text[at] == '_'))
			return 0;
	return 1;
}

/* Vrai si le mot a la forme nom=valeur (un identifiant valide avant le premier =). */
int looksLikeAssignment(const char *text)
{
	const char *sign = strchr(text, '=');

	return sign && isIdentifier(text, (size_t)(sign - text));
}

/* Cherche une variable par son nom dans la table ; NULL si elle n'existe pas. */
static Symbol *symbolFind(const char *key)
{
	for (Symbol *cell = table; cell < table + tableSize; cell++)
		if (!strcmp(cell->key, key))
			return cell;
	return NULL;
}

/* Valeur d'une variable : d'abord celles du shell, puis l'environnement (HOME, PATH...). */
const char *symbolGet(const char *key)
{
	Symbol *cell = symbolFind(key);

	return cell ? cell->content : getenv(key);
}

/*
 * Crée ou modifie une variable (64 maximum).
 * Si elle est déjà exportée (présente dans l'environnement), on met aussi
 * l'environnement à jour pour que les programmes lancés voient la nouvelle valeur.
 */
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

/* Exporte une variable : setenv la copie dans l'environnement, hérité par les fils. */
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
