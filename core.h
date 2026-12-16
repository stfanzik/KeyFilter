/* KeyFilter
   нажатие пускаем сразу, отпускание чуть держим, так и ловим дребезг */
#include <stdint.h>
#define NKEYS 512
enum { KF_DROP, KF_PASS, KF_REINJECT };
enum { KF_EXPIRED, KF_PENDING, KF_HELD };   /* что забирать */
typedef struct {
    struct { int down, pending; uint64_t due; } k[NKEYS];
    uint32_t delay[NKEYS];      /* мкс, 0 = не трогаем */
    unsigned char mod[NKEYS];   /* шифты и прочие */
    unsigned long blocked;
    int last;
} Filter;

static void kf_release(Filter *f, int i) { f->k[i].down = f->k[i].pending = 0; }

/* в ups то, что надо отпустить перед этим нажатием */
static int kf_down(Filter *f, int id, uint64_t now, int *ups, int *n) {
    *n = 0;
    if (!f->delay[id]) {        /* при нуле вообще не лезем */
        f->k[id].down = 1; f->k[id].pending = 0;
        return KF_PASS;
    }
    if (f->k[id].pending && now < f->k[id].due) {
        f->k[id].pending = 0; f->blocked++; f->last = id;
        return KF_DROP;
    }
    for (int i = 0; i < NKEYS; i++)
        if (f->k[i].pending && (now >= f->k[i].due || f->mod[i])) { ups[(*n)++] = i; kf_release(f, i); }
    f->k[id].down = 1;
    return *n ? KF_REINJECT : KF_PASS;
}
static int kf_up(Filter *f, int id, uint64_t now) {
    if (!f->delay[id] || !f->k[id].down) { kf_release(f, id); return KF_PASS; }
    f->k[id].pending = 1; f->k[id].due = now + f->delay[id];
    return KF_DROP;
}

static int kf_collect(Filter *f, uint64_t now, int mode, int *ups) {
    int n = 0;
    for (int i = 0; i < NKEYS; i++) {
        int due = f->k[i].pending && (mode == KF_PENDING || now >= f->k[i].due);
        if (due || (mode == KF_HELD && f->k[i].down)) { ups[n++] = i; kf_release(f, i); }
    }
    return n;
}
/* фильтр выключен, но клавиши помним */
static void kf_track(Filter *f, int id, int up) { f->k[id].down = !up; f->k[id].pending = 0; }
static void kf_retry(Filter *f, int id, uint64_t due) { f->k[id].down = f->k[id].pending = 1; f->k[id].due = due; }
static int kf_next(const Filter *f, uint64_t *due) {
    int found = 0;
    for (int i = 0; i < NKEYS; i++)
        if (f->k[i].pending && (!found || f->k[i].due < *due)) { *due = f->k[i].due; found = 1; }
    return found;
}
