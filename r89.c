/* r89 (repeat89) - spaced repetition in the terminal. C89 + POSIX.
 * usage: r89 <stack-dir>      review due cards (pdf viewer)
 *        r89 -t <stack-dir>   review in the terminal, text only, no groff
 * pdf/viewer r89 -b <stack-dir>   only build the pdfs -l  light pdfs (default
 * is dark) -f FAMILY  groff font family: T times, H helvetica, HN helvetica
 * narrow, C courier, P palatino, N new century schoolbook, BM bookman, A avant
 * garde. default: C for .txt cards, T for .r89 cards. also $R89_FONT. card:
 * <stack>/<title>.r89 (roff + eqn) or <title>.txt (plain text), front and back
 * split by a line starting with %% meta:  <stack>/repeat89metadata/state
 * scheduling <stack>/repeat89metadata/build/  cached pdfs, rebuilt when the
 * card is newer view:  $R89_VIEW, a command with %s for the pdf path. default:
 * pdfview %s r89 opens the viewer itself and closes it when you answer in the
 * terminal.
 */
#include <ctype.h>
#include <dirent.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#define MAXC 4096
#define DAY 86400L
#define META ".metadata"

struct card {
        char name[256];
        long due;
        long ivl; /* seconds */
        int ease; /* percent */
};

static struct card c[MAXC];
static int n;
static char dir[900], meta[1000], build[1100], statep[1100];
static int dark = 1;
static const char* font;

static int cmp(const void* a, const void* b) {
        return strcmp(((const struct card*)a)->name,
                      ((const struct card*)b)->name);
}

static int hasext(const char* s, const char* ext) {
        size_t a = strlen(s), b = strlen(ext);

        return a > b && strcmp(s + a - b, ext) == 0;
}

static void scan(void) {
        DIR* d;
        struct dirent* e;

        d = opendir(dir);
        if (!d) {
                perror(dir);
                exit(1);
        }
        while ((e = readdir(d)) != NULL && n < MAXC) {
                if (e->d_name[0] == '.' || strlen(e->d_name) > 200) continue;
                if (!hasext(e->d_name, ".r89") && !hasext(e->d_name, ".txt"))
                        continue;
                strcpy(c[n].name, e->d_name);
                c[n].due  = 0;
                c[n].ivl  = 0;
                c[n].ease = 250;
                n++;
        }
        closedir(d);
        qsort(c, n, sizeof c[0], cmp);
}

static void load(void) {
        char nm[256];
        long due, ivl;
        int ease, i;
        FILE* f;

        f = fopen(statep, "r");
        if (!f) return;
        while (fscanf(f, "%255[^\t]\t%ld\t%ld\t%d\n", nm, &due, &ivl, &ease) ==
               4)
                for (i = 0; i < n; i++)
                        if (strcmp(c[i].name, nm) == 0) {
                                c[i].due  = due;
                                c[i].ivl  = ivl;
                                c[i].ease = ease;
                        }
        fclose(f);
}

static void save(void) {
        int i;
        FILE* f;

        f = fopen(statep, "w");
        if (!f) return;
        for (i = 0; i < n; i++)
                fprintf(f, "%s\t%ld\t%ld\t%d\n", c[i].name, c[i].due, c[i].ivl,
                        c[i].ease);
        fclose(f);
}

/* groff font family for a card: -f, $R89_FONT, else C for txt cards and T for
 * roff cards */
static const char* fontfor(const char* name) {
        static char buf[16];
        const char* f = font ? font : getenv("R89_FONT");
        size_t i;

        if (f && *f && strlen(f) < 8) {
                for (i = 0; f[i]; i++)
                        if (!isalnum((unsigned char)f[i])) break;
                if (!f[i]) {
                        strcpy(buf, f);
                        return buf;
                }
        }
        return hasext(name, ".txt") ? "C" : "T";
}

/* write one half of a card as roff source to the file roff.
 * text: terminal output, so no page layout. returns 1 on success. */
static int mkroff(const char* name, int part, const char* roff, int text) {
        char src[1200], l[1024];
        int sec = 0, txt, i;
        FILE *f, *o;

        sprintf(src, "%s/%s", dir, name);
        f = fopen(src, "r");
        if (!f) return 0;
        o = fopen(roff, "w");
        if (!o) {
                fclose(f);
                return 0;
        }
        txt = hasext(name, ".txt");
        if (!text) {
                fputs(".pl 5.83i\n.po 0.6i\n.ll 7.1i\n.ps 18\n.vs 24\n", o);
                fprintf(o, ".fam %s\n", fontfor(name));
                if (dark)
                        fputs(
                            ".defcolor bg rgb #121212\n.defcolor fg rgb "
                            "#e6e6e6\n"
                            ".fcolor bg\n.pdfbackground Page\n.gcolor fg\n",
                            o);
                fputs(".EQ\ngsize 18\n.EN\n.sp 0.7i\n", o);
        }
        if (txt) fputs(".lg 0\n.nf\n", o);
        while (fgets(l, sizeof l, f)) {
                if (strncmp(l, "%%", 2) == 0) {
                        sec++;
                        continue;
                }
                if (sec != part) continue;
                if (!txt) {
                        fputs(l, o);
                        continue;
                }
                if (l[0] == '.' || l[0] == '\'') fputs("\\&", o);
                for (i = 0; l[i]; i++) {
                        if (l[i] == '\\')
                                fputs("\\e", o);
                        else if (l[i] == '\'')
                                fputs("\\(aq", o);
                        else if (l[i] == '`')
                                fputs("\\(ga", o);
                        else
                                putc(l[i], o);
                }
        }
        fclose(f);
        fclose(o);
        return 1;
}

/* build one half of a card into build/<name>.<part>.pdf, unless cached.
 * returns 1 if the pdf is ready. */
static int render(const char* name, int part, char* pdf) {
        char src[1200], roff[1700], cmd[4600];
        struct stat a, b;

        sprintf(src, "%s/%s", dir, name);
        sprintf(pdf, "%s/%s.%d.%s.%s.pdf", build, name, part,
                dark ? "dark" : "light", fontfor(name));
        if (stat(src, &a) != 0) return 0;
        if (stat(pdf, &b) == 0 && b.st_size > 0 && b.st_mtime >= a.st_mtime)
                return 1;
        sprintf(roff, "%s.roff", pdf);
        if (!mkroff(name, part, roff, 0)) return 0;
        sprintf(cmd,
                "groff -e -t -mpdf -P-pa5l -Tpdf '%s' >'%s.tmp' 2>'%s.err' && "
                "mv '%s.tmp' '%s' && rm -f '%s' '%s.err'",
                roff, pdf, pdf, pdf, pdf, roff, pdf);
        if (system(cmd) != 0) {
                fprintf(stderr, "r89: groff failed for %s (see %s.err)\n", name,
                        pdf);
                return 0;
        }
        return 1;
}

/* -t: print one half of a card in the terminal (math is lossy as text) */
static int showtext(const char* name, int part) {
        char roff[1700], cmd[4000];
        int r;

        sprintf(roff, "%s/%s.%d.txt.roff", build, name, part);
        if (!mkroff(name, part, roff, 1)) return 0;
        sprintf(cmd,
                "groff -e -t -Tutf8 -P-cbou '%s' 2>/dev/null | "
                "awk 'NF{for(i=0;i<b;i++)print \"\";b=0;print;next}{b++}'",
                roff);
        fflush(stdout);
        r = system(cmd);
        remove(roff);
        return r == 0;
}

/* open the pdf in the viewer without blocking. r89 closes it again. */
static pid_t startview(const char* pdf) {
        char q[1700], v2[2200], cmd[2400];
        const char* v = getenv("R89_VIEW");
        pid_t p;

        if (!v) v = "pdfview %s";
        sprintf(q, "'%s'", pdf);
        sprintf(v2, v, q);
        sprintf(cmd, "exec %s </dev/null", v2);
        fflush(stdout);
        p = fork();
        if (p == 0) {
                execl("/bin/sh", "sh", "-c", cmd, (char*)0);
                _exit(127);
        }
        return p;
}

static void stopview(pid_t p) {
        if (p > 0) {
                kill(p, SIGTERM);
                waitpid(p, NULL, 0);
        }
}

static int countdue(long now) {
        int i, k = 0;

        for (i = 0; i < n; i++)
                if (c[i].due <= now) k++;
        return k;
}

static int nextdue(long now) {
        int i, best = -1;

        for (i = 0; i < n; i++)
                if (c[i].due <= now && (best < 0 || c[i].due < c[best].due))
                        best = i;
        return best;
}

static void grade(struct card* k, int g, long now) {
        if (g == 1) { /* again */
                k->ivl = 0;
                k->ease -= 20;
                k->due = now;
        } else if (g == 2) { /* hard */
                k->ivl = k->ivl ? k->ivl * 12 / 10 : DAY;
                k->ease -= 15;
                k->due = now + k->ivl;
        } else if (g == 3) { /* good */
                k->ivl = k->ivl ? k->ivl * k->ease / 100 : DAY;
                k->due = now + k->ivl;
        } else { /* easy */
                k->ivl = k->ivl ? k->ivl * k->ease / 100 * 13 / 10 : 4 * DAY;
                k->ease += 15;
                k->due = now + k->ivl;
        }
        if (k->ease < 130) k->ease = 130;
}

/* ask for a grade. returns 1-4, or -1 for quit. 0 counts as again. */
static int readgrade(const char* pre) {
        char buf[64];

        for (;;) {
                printf("%s1 again  2 hard  3 good  4 easy  q quit  > ", pre);
                fflush(stdout);
                if (!fgets(buf, sizeof buf, stdin) || buf[0] == 'q') return -1;
                if (buf[0] == '0') return 1;
                if (buf[0] >= '1' && buf[0] <= '4') return buf[0] - '0';
                printf("  type 0-4 or q\n");
        }
}

int main(int argc, char** argv) {
        char buf[64], pf[1500], pb[1500];
        int i, g, onlybuild = 0, textmode = 0;
        long now;
        pid_t pid;

        for (i = 1; i < argc - 1; i++) {
                if (strcmp(argv[i], "-b") == 0)
                        onlybuild = 1;
                else if (strcmp(argv[i], "-t") == 0)
                        textmode = 1;
                else if (strcmp(argv[i], "-l") == 0)
                        dark = 0;
                else if (strcmp(argv[i], "-f") == 0 && i + 1 < argc - 1)
                        font = argv[++i];
                else
                        argc = 0;
        }
        if (argc < 2) {
                fprintf(stderr,
                        "usage: r89 [-b] [-t] [-l] [-f font] stack-dir\n");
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
                        if (render(c[i].name, 0, pf) &&
                            render(c[i].name, 1, pb))
                                printf("ok   %s\n", c[i].name);
                        else
                                printf("FAIL %s\n", c[i].name);
                return 0;
        }
        for (;;) {
                now = (long)time(NULL);
                i   = nextdue(now);
                if (i < 0) {
                        printf("nothing due.\n");
                        break;
                }
                if (textmode) {
                        printf("\033[2J\033[H%d due   %s\n\n", countdue(now),
                               c[i].name);
                        showtext(c[i].name, 0);
                        printf("\nenter: show answer   q: quit  > ");
                        fflush(stdout);
                        if (!fgets(buf, sizeof buf, stdin) || buf[0] == 'q')
                                break;
                        printf("\n----\n");
                        showtext(c[i].name, 1);
                        printf("\n");
                        g = readgrade("");
                        if (g < 0) break;
                        grade(&c[i], g, now);
                        save();
                        continue;
                }
                if (!render(c[i].name, 0, pf) || !render(c[i].name, 1, pb))
                        break;
                printf("\033[2J\033[H%d due   %s\n\n", countdue(now),
                       c[i].name);
                pid = startview(pf);
                printf("front is open.  enter: show answer   q: quit  > ");
                fflush(stdout);
                if (!fgets(buf, sizeof buf, stdin) || buf[0] == 'q') {
                        stopview(pid);
                        break;
                }
                stopview(pid);
                pid = startview(pb);
                g   = readgrade("answer is open.  ");
                stopview(pid);
                if (g < 0) break;
                grade(&c[i], g, now);
                save();
        }
        save();
        return 0;
}
