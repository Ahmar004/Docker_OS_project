#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <signal.h>
#include <pthread.h>
#include <sys/mman.h>
#include <fcntl.h>
#include <semaphore.h>
#include <time.h>
#include "shared.h"

static State *gs = NULL;
static int    shm_fd = -1;
static volatile int asp_quit   = 0;
static volatile int asp_paused = 0;

// SIGUSR1 = stun: pause this process 3 seconds
static void on_sigusr1(int s){ (void)s; sleep(STUN_SECS); }

// SIGUSR2 = ultimate: suspend until SIGCONT
static void on_sigusr2(int s){ (void)s; asp_paused=1; pause(); asp_paused=0; }

static void on_sigcont(int s){ (void)s; asp_paused=0; }
static void on_sigterm(int s){ (void)s; asp_quit=1; }

typedef struct { int enemy_id; } NCtx;

// NPC AI: attack lowest HP player or skip
static void decide(int enemy_idx){
    Entity *me = &gs->enemies[enemy_idx];
    if(!me->alive) return;

    // find lowest hp player
    int tid=-1; int lo=999999;
    for(int i=0;i<gs->nplayers;i++)
        if(gs->players[i].alive && gs->players[i].hp<lo){ lo=gs->players[i].hp; tid=gs->players[i].id; }

    NpcAction a; memset(&a,0,sizeof(a));
    a.actor_id=me->id;
    if(tid>=0){ a.type=ACT_STRIKE; a.target_id=tid; }
    else { a.type=ACT_SKIP; a.target_id=-1; }

    gs->nact=a;
    gs->nact.ready=1;
    sem_post(&gs->npc_sem);
}

static void *npc_thread(void *arg){
    NCtx *ctx=(NCtx*)arg;
    int my_id=ctx->enemy_id;
    free(ctx);

    while(!asp_quit){
        if(asp_paused){ usleep(100000); continue; }

        // find my current index
        int idx=-1;
        sem_wait(&gs->mu);
        for(int i=0;i<gs->nenemies;i++)
            if(gs->enemies[i].id==my_id){ idx=i; break; }
        int alive=(idx>=0 && gs->enemies[idx].alive);
        sem_post(&gs->mu);

        if(!alive){ usleep(200000); continue; }

        // wait for arbiter to signal an enemy turn
        struct timespec ts; clock_gettime(CLOCK_REALTIME,&ts); ts.tv_sec+=1;
        int r=sem_timedwait(&gs->asp_turn,&ts);
        if(r!=0) continue;

        // check if it's my turn
        sem_wait(&gs->mu);
        int my_turn=(gs->turn_is_enemy && gs->turn_idx==idx && !gs->enemies[idx].stunned);
        sem_post(&gs->mu);

        if(!my_turn){
            sem_post(&gs->asp_turn); // give back for correct thread
            usleep(30000);
            continue;
        }

        if(asp_paused){ sem_post(&gs->asp_turn); continue; }

        sem_wait(&gs->mu);
        decide(idx);
        sem_post(&gs->mu);
    }
    return NULL;
}

#define MAX_THREADS MAX_ENEMIES
static pthread_t threads[MAX_THREADS];
static int       tids[MAX_THREADS];   // enemy ids
static int       tlive[MAX_THREADS];

static void spawn_threads(){
    for(int i=0;i<gs->nenemies && i<MAX_THREADS;i++){
        int eid=gs->enemies[i].id;
        // check if thread already exists for this id
        int found=0;
        for(int j=0;j<MAX_THREADS;j++) if(tlive[j]&&tids[j]==eid){found=1;break;}
        if(found) continue;
        // find free slot
        for(int j=0;j<MAX_THREADS;j++){
            if(!tlive[j]){
                NCtx *ctx=(NCtx*)malloc(sizeof(NCtx));
                ctx->enemy_id=eid;
                tids[j]=eid; tlive[j]=1;
                pthread_create(&threads[j],NULL,npc_thread,ctx);
                break;
            }
        }
    }
}

static void reap_dead(){
    for(int j=0;j<MAX_THREADS;j++){
        if(!tlive[j]) continue;
        int alive=0;
        sem_wait(&gs->mu);
        for(int i=0;i<gs->nenemies;i++)
            if(gs->enemies[i].id==tids[j]&&gs->enemies[i].alive){alive=1;break;}
        sem_post(&gs->mu);
        if(!alive){
            pthread_cancel(threads[j]);
            pthread_join(threads[j],NULL);
            tlive[j]=0;
        }
    }
}

int main(){
    signal(SIGUSR1,on_sigusr1);
    signal(SIGUSR2,on_sigusr2);
    signal(SIGCONT,on_sigcont);
    signal(SIGTERM,on_sigterm);
    signal(SIGPIPE,SIG_IGN);

    int retries=15;
    while(retries-->0){
        shm_fd=shm_open(SHM_NAME,O_RDWR,0666);
        if(shm_fd>=0) break;
        usleep(400000);
    }
    if(shm_fd<0){ perror("asp shm_open"); exit(1); }
    gs=(State*)mmap(NULL,sizeof(State),PROT_READ|PROT_WRITE,MAP_SHARED,shm_fd,0);
    if(gs==MAP_FAILED){ perror("asp mmap"); exit(1); }

    gs->asp_pid=getpid();

    while(gs->nplayers==0) usleep(100000);

    memset(tlive,0,sizeof(tlive));

    spawn_threads();

    while(!asp_quit && gs->running){
        if(!asp_paused){
            spawn_threads();
            reap_dead();
        }
        usleep(300000);
    }

    asp_quit=1;
    for(int j=0;j<MAX_THREADS;j++){
        if(tlive[j]){ pthread_cancel(threads[j]); pthread_join(threads[j],NULL); }
    }
    munmap(gs,sizeof(State)); close(shm_fd);
    return 0;
}
