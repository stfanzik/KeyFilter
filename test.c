#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "core.h"
static Filter f; static int u[NKEYS], n;
static void reset(void) { memset(&f, 0, sizeof f); for (int i = 0; i < NKEYS; i++) f.delay[i] = 30; f.mod[42] = 1; }

static void fuzz(void) {
    static const int key[6] = {17,30,31,42,44,57};
    for (unsigned seed = 1; seed <= 2000; seed++) {
        int phys[NKEYS] = {0}, game[NKEYS] = {0};
        uint64_t t = 0;
        srand(seed); reset(); f.delay[17] = 0;
        for (int step = 0; step < 400; step++) {
            t += rand() % 50;
            if (rand() % 2) { int c = kf_collect(&f,t,KF_EXPIRED,u);
                for (int i = 0; i < c; i++) { assert(game[u[i]]); game[u[i]] = 0; } }
            int id = key[rand() % 6];
            if (!phys[id] || rand() % 4 == 0) {
                phys[id] = 1;
                int a = kf_down(&f,id,t,u,&n);
                for (int i = 0; i < n; i++) { assert(game[u[i]]); game[u[i]] = 0; }
                if (a != KF_DROP) game[id] = 1;
                assert(game[id]);
            } else {
                phys[id] = 0;
                if (kf_up(&f,id,t) == KF_PASS) { assert(game[id]); game[id] = 0; }
            }
        }
        int c = kf_collect(&f,t,KF_HELD,u);
        for (int i = 0; i < c; i++) { assert(game[u[i]]); game[u[i]] = 0; }
        for (int i = 0; i < NKEYS; i++) assert(!game[i]);
    }
}
int main(void) {
    reset();
    assert(kf_down(&f,17,0,u,&n)==KF_PASS && kf_down(&f,17,500,u,&n)==KF_PASS);
    assert(kf_up(&f,17,1000)==KF_DROP && kf_collect(&f,1029,KF_EXPIRED,u)==0);
    assert(kf_collect(&f,1030,0,u)==1 && u[0]==17);
    reset();
    assert(kf_down(&f,30,0,u,&n)==KF_PASS);
    for (int t = 5; t < 35; t += 10) { assert(kf_up(&f,30,t)==KF_DROP); assert(kf_down(&f,30,t+3,u,&n)==KF_DROP); }
    assert(f.blocked==3 && kf_up(&f,30,100)==KF_DROP && kf_collect(&f,130,0,u)==1);
    reset();
    kf_down(&f,30,0,u,&n); kf_up(&f,30,10);
    assert(kf_down(&f,30,60,u,&n)==KF_REINJECT && n==1 && u[0]==30);
    reset();
    kf_down(&f,42,0,u,&n); kf_up(&f,42,10);
    assert(kf_down(&f,30,15,u,&n)==KF_REINJECT && n==1 && u[0]==42);
    reset();
    int keys[] = {17,30,31,32,57,42};
    for (int i = 0; i < 6; i++) assert(kf_down(&f,keys[i],i,u,&n)==KF_PASS);
    for (int i = 0; i < 6; i++) assert(kf_up(&f,keys[i],100)==KF_DROP);
    assert(kf_collect(&f,101,KF_PENDING,u)==6);
    reset(); f.delay[17]=0;
    kf_down(&f,17,0,u,&n); assert(kf_up(&f,17,1)==KF_PASS);
    reset(); f.delay[17]=0;
    kf_down(&f,42,0,u,&n); kf_up(&f,42,10);
    assert(kf_down(&f,17,15,u,&n)==KF_PASS && n==0 && kf_up(&f,17,16)==KF_PASS);
    reset();
    kf_down(&f,17,0,u,&n); kf_down(&f,30,1,u,&n); kf_up(&f,30,2);
    assert(kf_collect(&f,3,KF_HELD,u)==2 && kf_collect(&f,99,KF_HELD,u)==0);
    reset();
    kf_down(&f,56,0,u,&n); kf_down(&f,15,1,u,&n); kf_up(&f,15,2);
    assert(kf_collect(&f,3,KF_PENDING,u)==1 && u[0]==15 && f.k[56].down);
    reset();
    kf_track(&f,30,0); kf_track(&f,30,1); assert(kf_collect(&f,9,KF_HELD,u)==0);
    fuzz();
    puts("ALL TESTS PASSED");
}
