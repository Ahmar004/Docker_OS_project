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

// HIP's job: maintain one thread per player character.
// Arbiter handles ALL terminal I/O. HIP threads just idle and
// post input_done when the arbiter signals it's a player's turn.
// This eliminates the dual-ncurses conflict entirely.

static State *gs = NULL;
static int    shm_fd = -1;
static volatile int hip_quit = 0;

typedef struct { int idx; } PCtx;

static void on_sigterm(int s){ (void)s; hip_quit=1; }

static void *player_thread(void *arg){
    PCtx *ctx = (PCtx*)arg;
    int idx = ctx->idx;
    free(ctx);

    while(!hip_quit){
        // waiting for arbiter to signal a player turn
        struct timespec ts; clock_gettime(CLOCK_REALTIME,&ts); ts.tv_sec+=1;
        int r = sem_timedwait(&gs->input_ready, &ts);
        if(r!=0) continue;

        // check if it's this player's turn
        if(gs->turn_is_enemy || gs->turn_idx!=idx || !gs->players[idx].alive){
            // not our turn, give semaphore back
            sem_post(&gs->input_ready);
            usleep(20000);
            continue;
        }

        // arbiter is doing the actual input on its own thread
        // we just need to post input_done when pact.ready is set
        while(!hip_quit && !gs->pact.ready) usleep(50000);
        sem_post(&gs->input_done);
    }
    return NULL;
}

int main(){
    signal(SIGTERM, on_sigterm);
    signal(SIGPIPE, SIG_IGN);

    // attach to shared memory
    int retries=15;
    while(retries-->0){
        shm_fd=shm_open(SHM_NAME,O_RDWR,0666);
        if(shm_fd>=0) break;
        usleep(400000);
    }
    if(shm_fd<0){ perror("hip shm_open"); exit(1); }
    gs=(State*)mmap(NULL,sizeof(State),PROT_READ|PROT_WRITE,MAP_SHARED,shm_fd,0);
    if(gs==MAP_FAILED){ perror("hip mmap"); exit(1); }

    gs->hip_pid = getpid();

    // wait for game to be ready
    while(gs->nplayers==0) usleep(100000);

    // spawn one thread per player character
    pthread_t threads[MAX_PLAYERS];
    for(int i=0;i<gs->nplayers;i++){
        PCtx *ctx=(PCtx*)malloc(sizeof(PCtx));
        ctx->idx=i;
        pthread_create(&threads[i],NULL,player_thread,ctx);
    }

    while(!hip_quit && gs->running) usleep(200000);
    hip_quit=1;

    for(int i=0;i<gs->nplayers;i++){
        pthread_cancel(threads[i]);
        pthread_join(threads[i],NULL);
    }

    munmap(gs,sizeof(State)); close(shm_fd);
    return 0;
}
