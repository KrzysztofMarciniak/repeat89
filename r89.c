/* r89 (repeat89) - spaced repetition in the terminal. C89 + POSIX.
 * usage: r89 <stack-dir>      review due cards
 *        r89 -b <stack-dir>   only build the pdfs
 * card:  <stack>/<title>.r89 (roff + eqn) or <title>.txt (plain text),
 *        front and back split by a line starting with %%
 * meta:  <stack>/repeat89metadata/state   scheduling
 *        <stack>/repeat89metadata/build/  cached pdfs, rebuilt when the card is newer
 * view:  $R89_VIEW, a command with %s for the pdf path. default: pdfview %s
 *        r89 opens the viewer itself and closes it when you answer in the terminal.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <signal.h>
#include <unistd.h>
#include <sys/wait.h>
#include <dirent.h>
#include <sys/types.h>
#include <sys/stat.h>

#define MAXC 4096
#define DAY 86400L
#define META "repeat89metadata"

struct card {
	char name[256];
	long due;
	long ivl;	/* seconds */
	int ease;	/* percent */
};

static struct card c[MAXC];
static int n;
static char dir[900], meta[1000], build[1100], statep[1100];

static int cmp(const void *a, const void *b)
{
	return strcmp(((const struct card *)a)->name, ((const struct card *)b)->name);
}

static int hasext(const char *s, const char *ext)
{
	size_t a = strlen(s), b = strlen(ext);

	return a > b && strcmp(s + a - b, ext) == 0;
}

static void scan(void)
{
	DIR *d;
	struct dirent *e;

	d = opendir(dir);
	if (!d) {
		perror(dir);
		exit(1);
	}
	while ((e = readdir(d)) != NULL && n < MAXC) {
		if (e->d_name[0] == '.' || strlen(e->d_name) > 200)
			continue;
		if (!hasext(e->d_name, ".r89") && !hasext(e->d_name, ".txt"))
			continue;
		strcpy(c[n].name, e->d_name);
		c[n].due = 0;
		c[n].ivl = 0;
		c[n].ease = 250;
		n++;
	}
	closedir(d);
	qsort(c, n, sizeof c[0], cmp);
}

static void load(void)
{
	char nm[256];
	long due, ivl;
	int ease, i;
	FILE *f;

	f = fopen(statep, "r");
	if (!f)
		return;
	while (fscanf(f, "%255[^\t]\t%ld\t%ld\t%d\n", nm, &due, &ivl, &ease) == 4)
		for (i = 0; i < n; i++)
			if (strcmp(c[i].name, nm) == 0) {
				c[i].due = due;
				c[i].ivl = ivl;
				c[i].ease = ease;
			}
	fclose(f);
}

static void save(void)
{
	int i;
	FILE *f;

	f = fopen(statep, "w");
	if (!f)
		return;
	for (i = 0; i < n; i++)
		fprintf(f, "%s\t%ld\t%ld\t%d\n", c[i].name, c[i].due, c[i].ivl, c[i].ease);
	fclose(f);
}

/* build one half of a card into build/<name>.<part>.pdf, unless cached.
 * returns 1 if the pdf is ready. */
static int render(const char *name, int part, char *pdf)
{
	char src[1200], roff[1700], l[1024], cmd[4600];
	struct stat a, b;
	int sec = 0, txt, i;
	FILE *f, *o;

	sprintf(src, "%s/%s", dir, name);
	sprintf(pdf, "%s/%s.%d.pdf", build, name, part);
	if (stat(src, &a) != 0)
		return 0;
	if (stat(pdf, &b) == 0 && b.st_size > 0 && b.st_mtime >= a.st_mtime)
		return 1;
	f = fopen(src, "r");
	if (!f)
		return 0;
	sprintf(roff, "%s.roff", pdf);
	o = fopen(roff, "w");
	if (!o) {
		fclose(f);
		return 0;
	}
	txt = hasext(name, ".txt");
	fputs(".pl 5.83i\n.po 0.6i\n.ll 7.1i\n.ps 18\n.vs 24\n", o);
	fputs(".EQ\ngsize 18\n.EN\n.sp 0.7i\n", o);
	while (fgets(l, sizeof l, f)) {
		if (strncmp(l, "%%", 2) == 0) {
			sec++;
			continue;
		}
		if (sec != part)
			continue;
		if (!txt) {
			fputs(l, o);
			continue;
		}
		if (l[0] == '.' || l[0] == '\'')
			fputs("\\&", o);
		for (i = 0; l[i]; i++) {
			if (l[i] == '\\')
				fputs("\\e", o);
			else
				putc(l[i], o);
		}
	}
	fclose(f);
	fclose(o);
	sprintf(cmd, "groff -e -t -P-pa5l -Tpdf '%s' >'%s.tmp' 2>'%s.err' && "
	    "mv '%s.tmp' '%s' && rm -f '%s' '%s.err'",
	    roff, pdf, pdf, pdf, pdf, roff, pdf);
	if (system(cmd) != 0) {
		fprintf(stderr, "r89: groff failed for %s (see %s.err)\n", name, pdf);
		return 0;
	}
	return 1;
}

/* open the pdf in the viewer without blocking. r89 closes it again. */
static pid_t startview(const char *pdf)
{
	char q[1700], v2[2200], cmd[2400];
	const char *v = getenv("R89_VIEW");
	pid_t p;

	if (!v)
		v = "pdfview %s";
	sprintf(q, "'%s'", pdf);
	sprintf(v2, v, q);
	sprintf(cmd, "exec %s </dev/null", v2);
	fflush(stdout);
	p = fork();
	if (p == 0) {
		execl("/bin/sh", "sh", "-c", cmd, (char *)0);
		_exit(127);
	}
	return p;
}

static void stopview(pid_t p)
{
	if (p > 0) {
		kill(p, SIGTERM);
		waitpid(p, NULL, 0);
	}
}

static int countdue(long now)
{
	int i, k = 0;

	for (i = 0; i < n; i++)
		if (c[i].due <= now)
			k++;
	return k;
}

static int nextdue(long now)
{
	int i, best = -1;

	for (i = 0; i < n; i++)
		if (c[i].due <= now && (best < 0 || c[i].due < c[best].due))
			best = i;
	return best;
}

static void grade(struct card *k, int g, long now)
{
	if (g == 1) {			/* again */
		k->ivl = 0;
		k->ease -= 20;
		k->due = now;
	} else if (g == 2) {		/* hard */
		k->ivl = k->ivl ? k->ivl * 12 / 10 : DAY;
		k->ease -= 15;
		k->due = now + k->ivl;
	} else if (g == 3) {		/* good */
		k->ivl = k->ivl ? k->ivl * k->ease / 100 : DAY;
		k->due = now + k->ivl;
	} else {			/* easy */
		k->ivl = k->ivl ? k->ivl * k->ease / 100 * 13 / 10 : 4 * DAY;
		k->ease += 15;
		k->due = now + k->ivl;
	}
	if (k->ease < 130)
		k->ease = 130;
}

int main(int argc, char **argv)
{
	char buf[64], pf[1500], pb[1500];
	int i, g, onlybuild = 0;
	long now;
	pid_t pid;

	if (argc == 3 && strcmp(argv[1], "-b") == 0)
		onlybuild = 1;
	else if (argc != 2) {
		fprintf(stderr, "usage: r89 [-b] stack-dir\n");
		return 1;
	}
	strncpy(dir, argv[argc - 1], sizeof dir - 1);
	sprintf(meta, "%s/%s", dir, META);
	sprintf(build, "%s/build", meta);
	sprintf(statep, "%s/state", meta);
	scan();
	mkdir(meta, 0777);
	mkdir(build, 0777);
	load();
	if (onlybuild) {
		for (i = 0; i < n; i++)
			if (render(c[i].name, 0, pf) && render(c[i].name, 1, pb))
				printf("ok   %s\n", c[i].name);
			else
				printf("FAIL %s\n", c[i].name);
		return 0;
	}
	for (;;) {
		now = (long)time(NULL);
		i = nextdue(now);
		if (i < 0) {
			printf("nothing due.\n");
			break;
		}
		if (!render(c[i].name, 0, pf) || !render(c[i].name, 1, pb))
			break;
		printf("\033[2J\033[H%d due   %s\n\n", countdue(now), c[i].name);
		pid = startview(pf);
		printf("front is open.  enter: show answer   q: quit  > ");
		fflush(stdout);
		if (!fgets(buf, sizeof buf, stdin) || buf[0] == 'q') {
			stopview(pid);
			break;
		}
		stopview(pid);
		pid = startview(pb);
		g = 0;
		while (g < 1 || g > 4) {
			printf("answer is open.  1 again  2 hard  3 good  4 easy  q quit  > ");
			fflush(stdout);
			if (!fgets(buf, sizeof buf, stdin) || buf[0] == 'q') {
				g = -1;
				break;
			}
			g = buf[0] - '0';
		}
		stopview(pid);
		if (g < 0)
			break;
		grade(&c[i], g, now);
		save();
	}
	save();
	return 0;
}
