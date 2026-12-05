/* shell.h : types et prototypes partagés par tous les modules d'ocsh. */
#ifndef SHELL_H
#define SHELL_H

#include <ctype.h>
#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#define MAX_TOKENS  128
#define MAX_STAGES  16
#define MAX_TASKS   32
#define MAX_SYMBOLS 64
#define PAST_DEPTH  100
#define PATH_SIZE   1024
#define TITLE_SIZE  256

/* ---------- état global ---------- */
typedef struct
{
	int   isInteractive;
	int   wantsExit;
	int   lastStatus;                 /* $? */
	pid_t lastAsyncPid;               /* $! */
	volatile sig_atomic_t gotCtrlC;
	char  homeBase[PATH_SIZE];        /* dossier de lancement */
} ShellState;

extern ShellState g_shell;

/* ---------- texte extensible ---------- */
typedef struct
{
	char  *data;
	size_t length;
	size_t room;
} TextBuf;

void bufInit(TextBuf *buf);
void bufPush(TextBuf *buf, char letter);
void bufAppend(TextBuf *buf, const char *text);
void *safeAlloc(void *old, size_t size);
char *safeCopy(const char *text);

/* ---------- variables ---------- */
const char *symbolGet(const char *key);
int  symbolSet(const char *key, const char *content);
int  symbolExport(const char *key);
int  isIdentifier(const char *text, size_t length);
int  looksLikeAssignment(const char *text);

/* ---------- analyse lexicale ---------- */
typedef enum
{
	TK_WORD,
	TK_CHAIN,          /* ->  */
	TK_FROM,           /* <   */
	TK_INTO,           /* >   */
	TK_EXTEND,         /* >>  */
	TK_DETACH          /* &   */
} TokenType;

typedef struct
{
	TokenType type;
	char     *value;
} Token;

typedef struct
{
	Token items[MAX_TOKENS];
	int   total;
} TokenSet;

int  scanLine(const char *source, TokenSet *out);
void tokensRelease(TokenSet *set);

/* ---------- exécution ---------- */
typedef struct
{
	char *argv[MAX_TOKENS + 2];
	int   argc;
	char *inputPath;
	char *outputPath;
	int   keepContent;                /* 1 pour >> */
} Segment;

typedef struct
{
	Segment parts[MAX_STAGES];
	int     size;
	int     detached;
} Plan;

int runCommand(const char *source);

/* ---------- tâches (jobs) ---------- */
typedef enum
{
	PROC_ACTIVE,
	PROC_PAUSED,
	PROC_OVER
} ProcState;

typedef struct
{
	int       taken;
	int       inFront;
	int       pauseShown;
	pid_t     group;
	int       members;
	pid_t     pids[MAX_STAGES];
	volatile ProcState states[MAX_STAGES];
	volatile int exitValue;
	volatile int pauseSignal;
	volatile int brokenByUser;
	char      label[TITLE_SIZE];
} Task;

void  tasksInstallWatcher(void);
void  tasksHold(sigset_t *saved);
void  tasksResume(const sigset_t *saved);
Task *taskReserve(const char *label);
int   taskNumber(const Task *task);
int   taskWaitFront(Task *task);
void  tasksReport(void);
void  tasksPrint(void);
int   taskForeground(const char *selector);
int   taskBackground(const char *selector);
int   decodeStatus(int raw);

/* ---------- commandes internes ---------- */
typedef int (*Handler)(int argc, char **argv);

Handler findInternal(int argc, char **argv);
void    pastRecord(const char *entry);

/* ---------- scripts ---------- */
int runSource(const char *text);
int runFile(const char *path);
int blockBalance(const char *text);

/* ---------- affichage ---------- */
#define TINT_OFF    "\033[0m"
#define TINT_STRONG "\033[1m"
#define TINT_RED "\033[38;5;203m"
#define TINT_ORANGE  "\033[38;5;208m"
#define TINT_GOLD   "\033[38;5;214m"
#define TINT_ALERT   "\033[38;5;196m"
#define TINT_SAND   "\033[38;5;222m"
#define TINT_SLATE  "\033[38;5;244m"

const char *tint(const char *code);
void  complain(const char *pattern, ...);
void  complainSystem(const char *origin);
void  reportUnknown(const char *typed);
void  showWelcome(void);
void  showManual(void);
void  buildPrompt(char *target, size_t size, double elapsed, int showMarks);
char *askLine(const char *prompt);
void  setupCompletion(void);

#endif
