/* script.c : découpe un texte en instructions, construit un arbre, puis l'exécute. */
#include "shell.h"

typedef struct
{
	char **lines;
	int    count;
	int    room;
} Listing;

typedef enum
{
	ND_PLAIN,
	ND_IF,
	ND_WHILE,
	ND_FOR
} NodeType;

typedef struct Node
{
	NodeType     type;
	const char  *text;
	struct Node *test;
	struct Node *body;
	struct Node *fallback;
	struct Node *next;
} Node;

typedef struct
{
	const Listing *src;
	int            cursor;
	int            broken;
} Reader;

static int startsWith(const char *line, const char *keyword)
{
	size_t length = strlen(keyword);

	return !strncmp(line, keyword, length) && (!line[length] || isspace((unsigned char)line[length]));
}

static int opensBlock(const char *line)
{
	return startsWith(line, "if") || startsWith(line, "while") || startsWith(line, "for");
}

static void listingAdd(Listing *list, const char *line)
{
	if (list->count == list->room)
	{
		list->room = list->room ? list->room * 2 : 32;
		list->lines = safeAlloc(list->lines, (size_t)list->room * sizeof *list->lines);
	}
	list->lines[list->count++] = safeCopy(line);
}

static void listingFree(Listing *list)
{
	while (list->count)
		free(list->lines[--list->count]);
	free(list->lines);
}

/* Nettoie une instruction ; "then say ok" devient "then" puis "say ok". */
static void keepStatement(Listing *list, char *line)
{
	static const char *leaders[] = { "then", "do", "else" };

	while (isspace((unsigned char)*line))
		line++;
	size_t end = strlen(line);
	while (end && isspace((unsigned char)line[end - 1]))
		line[--end] = '\0';
	if (!end)
		return;
	for (int n = 0; n < 3; n++)
	{
		if (startsWith(line, leaders[n]))
		{
			listingAdd(list, leaders[n]);
			keepStatement(list, line + strlen(leaders[n]));
			return;
		}
	}
	listingAdd(list, line);
}

/* Coupe sur les ; et les fins de ligne, hors guillemets et parenthèses. */
static void splitText(const char *text, Listing *list)
{
	TextBuf piece;
	char    quote = 0;
	int     nesting = 0;
	int     blank = 1;

	bufInit(&piece);
	for (const char *at = text; ; at++)
	{
		char now = *at;

		if (!now || now == '\n' || (now == ';' && !quote && !nesting))
		{
			keepStatement(list, piece.data);
			piece.length = 0;
			piece.data[0] = '\0';
			blank = 1;
			if (!now)
				break;
			if (now == '\n')
				quote = 0, nesting = 0;
			continue;
		}
		if (now == '#' && blank)          /* commentaire : jusqu'au bout de la ligne */
		{
			while (at[1] && at[1] != '\n')
				at++;
			continue;
		}
		if (!isspace((unsigned char)now))
			blank = 0;
		if (now == '\\' && quote != '\'' && at[1] && at[1] != '\n')
		{
			bufPush(&piece, now);
			now = *++at;
		}
		else if (quote)
			quote = (now == quote) ? 0 : quote;
		else if (now == '"' || now == '\'' || now == '`')
			quote = now;
		else if (now == '(')
			nesting++;
		else if (now == ')' && nesting)
			nesting--;
		bufPush(&piece, now);
	}
	free(piece.data);
}

/* Nombre de blocs encore ouverts : sert à demander la suite au clavier. */
int blockBalance(const char *text)
{
	Listing list = { 0 };
	int     open = 0;

	splitText(text, &list);
	for (int n = 0; n < list.count; n++)
	{
		if (opensBlock(list.lines[n]))
			open++;
		else if (startsWith(list.lines[n], "fi") || startsWith(list.lines[n], "done"))
			open--;
	}
	listingFree(&list);
	return open;
}

static int isBoundary(const char *line)
{
	return startsWith(line, "then") || startsWith(line, "else") || startsWith(line, "do")
	       || startsWith(line, "fi") || startsWith(line, "done");
}

static Node *newNode(NodeType type, const char *text)
{
	Node *node = safeAlloc(NULL, sizeof *node);

	memset(node, 0, sizeof *node);
	node->type = type;
	node->text = text;
	return node;
}

static void treeFree(Node *node)
{
	while (node)
	{
		Node *after = node->next;

		treeFree(node->test);
		treeFree(node->body);
		treeFree(node->fallback);
		free(node);
		node = after;
	}
}

static int accept(Reader *rd, const char *keyword)
{
	if (rd->cursor < rd->src->count && startsWith(rd->src->lines[rd->cursor], keyword))
	{
		rd->cursor++;
		return 1;
	}
	return 0;
}

static void expect(Reader *rd, const char *keyword)
{
	if (!rd->broken && !accept(rd, keyword))
	{
		complain("script : mot-clé « %s » attendu", keyword);
		rd->broken = 1;
	}
}

static Node *readSequence(Reader *rd);

static Node *readStatement(Reader *rd)
{
	const char *line = rd->src->lines[rd->cursor++];

	if (startsWith(line, "if") || startsWith(line, "while"))
	{
		int   loop = line[0] == 'w';
		Node *node = newNode(loop ? ND_WHILE : ND_IF, line);
		const char *head = line + (loop ? 5 : 2);

		while (isspace((unsigned char)*head))
			head++;
		Node *first = *head ? newNode(ND_PLAIN, head) : NULL;
		Node *more = readSequence(rd);
		if (first)
			first->next = more;
		node->test = first ? first : more;
		expect(rd, loop ? "do" : "then");
		node->body = readSequence(rd);
		if (!loop && accept(rd, "else"))
			node->fallback = readSequence(rd);
		expect(rd, loop ? "done" : "fi");
		return node;
	}
	if (startsWith(line, "for"))
	{
		Node *node = newNode(ND_FOR, line);

		expect(rd, "do");
		node->body = readSequence(rd);
		expect(rd, "done");
		return node;
	}
	return newNode(ND_PLAIN, line);
}

static Node *readSequence(Reader *rd)
{
	Node  *head = NULL;
	Node **tail = &head;

	while (!rd->broken && rd->cursor < rd->src->count && !isBoundary(rd->src->lines[rd->cursor]))
	{
		*tail = readStatement(rd);
		tail = &(*tail)->next;
	}
	return head;
}

static int halted(void)
{
	return g_shell.wantsExit || g_shell.gotCtrlC;
}

static int walk(const Node *node);

static int walkFor(const Node *node)
{
	TokenSet head;
	int      status = 0;

	if (scanLine(node->text, &head))
		return 2;
	if (head.total < 3 || strcmp(head.items[2].value, "in")
	    || !isIdentifier(head.items[1].value, strlen(head.items[1].value)))
	{
		complain("script : écrire « for nom in a b c »");
		status = 2;
	}
	else
		for (int n = 3; n < head.total && !halted(); n++)
		{
			symbolSet(head.items[1].value, head.items[n].value);
			status = walk(node->body);
		}
	tokensRelease(&head);
	return status;
}

static int walk(const Node *node)
{
	int status = 0;

	for (; node && !halted(); node = node->next)
	{
		switch (node->type)
		{
		case ND_PLAIN:
			status = runCommand(node->text);
			continue;
		case ND_IF:
			if (walk(node->test) == 0)
				status = walk(node->body);
			else
				status = walk(node->fallback);
			break;
		case ND_WHILE:
			status = 0;
			while (!halted() && walk(node->test) == 0 && !halted())
				status = walk(node->body);
			break;
		case ND_FOR:
			status = walkFor(node);
			break;
		}
		g_shell.lastStatus = status;
	}
	return g_shell.gotCtrlC ? (g_shell.lastStatus = 128 + SIGINT) : status;
}

int runSource(const char *text)
{
	Listing list = { 0 };
	int     status = g_shell.lastStatus;

	splitText(text, &list);
	Reader rd = { .src = &list };
	Node  *tree = readSequence(&rd);
	if (!rd.broken && rd.cursor < list.count)
	{
		complain("script : « %s » n'est pas à sa place", list.lines[rd.cursor]);
		rd.broken = 1;
	}
	if (rd.broken)
		status = g_shell.lastStatus = 2;
	else if (tree)
		status = walk(tree);
	treeFree(tree);
	listingFree(&list);
	return status;
}

int runFile(const char *path)
{
	FILE *stream = fopen(path, "r");

	if (!stream)
	{
		complainSystem(path);
		return 127;
	}
	TextBuf content;
	bufInit(&content);
	for (int c = fgetc(stream); c != EOF; c = fgetc(stream))
		if (c != '\r')
			bufPush(&content, (char)c);
	fclose(stream);
	int status = runSource(content.data);
	free(content.data);
	return status;
}
