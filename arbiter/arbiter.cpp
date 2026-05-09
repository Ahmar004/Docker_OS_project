#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <signal.h>
#include <pthread.h>
#include <sys/mman.h>
#include <sys/wait.h>
#include <fcntl.h>
#include <semaphore.h>
#include <time.h>
#include <errno.h>
#include <ncurses.h>
#include "shared.h"
#include "inventory.h"

static State *gs = NULL;
static int    shm_fd = -1;
static volatile int g_quit = 0;
static volatile int g_ult_done = 0;

// windows
static WINDOW *wparty, *wenemy, *winv, *wlog, *winput;
static int ROWS, GCOLS;

// ---- time helpers ----
static long now_sec() {
    struct timespec ts; clock_gettime(CLOCK_MONOTONIC, &ts); return ts.tv_sec;
}

// ---- log ----
static void log_push(const char *msg) {
    Log *l = &gs->log;
    int idx = (l->head + l->count) % LOG_LINES;
    if (l->count < LOG_LINES) l->count++;
    else { idx = l->head; l->head = (l->head+1) % LOG_LINES; }
    strncpy(l->lines[idx], msg, LOG_WIDTH-1);
    l->lines[idx][LOG_WIDTH-1] = '\0';
}

// ---- draw helpers ----
static void bar(WINDOW *w, int y, int x, float cur, float mx, int width, int pair) {
    int filled = (mx > 0) ? (int)(cur*width/mx) : 0;
    if (filled > width) filled = width;
    wattron(w, COLOR_PAIR(pair));
    for (int i = 0; i < filled; i++) mvwaddch(w, y, x+i, '=');
    wattroff(w, COLOR_PAIR(pair));
    wattron(w, COLOR_PAIR(2));
    for (int i = filled; i < width; i++) mvwaddch(w, y, x+i, '-');
    wattroff(w, COLOR_PAIR(2));
}

// ---- full redraw ----
static void redraw() {
    // party panel
    werase(wparty); box(wparty,0,0);
    wattron(wparty,A_BOLD); mvwprintw(wparty,0,2," PARTY "); wattroff(wparty,A_BOLD);
    for (int i = 0; i < gs->nplayers; i++) {
        Entity *p = &gs->players[i];
        int row = 1 + i*4;
        int active = (!gs->turn_is_enemy && gs->turn_idx==i && gs->running);
        if (!p->alive) { mvwprintw(wparty,row,2,"[DEAD] %s",p->name); continue; }
        if (active) wattron(wparty,A_REVERSE);
        mvwprintw(wparty,row,2,"%s%s  HP:%d/%d",active?">":"",p->name,p->hp,p->max_hp);
        if (active) wattroff(wparty,A_REVERSE);
        bar(wparty,row+1,2,p->hp,p->max_hp,22,1);
        mvwprintw(wparty,row+1,25,"STM:");
        bar(wparty,row+1,29,p->stam,p->max_stam,10,3);
        if (p->stunned) { wattron(wparty,COLOR_PAIR(2)); mvwprintw(wparty,row+2,4,"[STUNNED]"); wattroff(wparty,COLOR_PAIR(2)); }
        if (p->has_solar && p->has_lunar) { wattron(wparty,COLOR_PAIR(4)|A_BOLD); mvwprintw(wparty,row+2,16,"[ULTIMATE READY]"); wattroff(wparty,COLOR_PAIR(4)|A_BOLD); }
    }
    wrefresh(wparty);

    // enemy panel
    werase(wenemy); box(wenemy,0,0);
    wattron(wenemy,A_BOLD); mvwprintw(wenemy,0,2," ENEMIES [Killed:%d/%d] ",gs->kills,WIN_KILLS); wattroff(wenemy,A_BOLD);
    int row = 1;
    for (int i = 0; i < gs->nenemies; i++) {
        Entity *e = &gs->enemies[i];
        if (!e->alive) continue;
        int active = (gs->turn_is_enemy && gs->turn_idx==i && gs->running);
        if (active) wattron(wenemy,A_REVERSE);
        mvwprintw(wenemy,row,2,"%s%s  HP:%d  SPD:%d",active?">":"",e->name,e->hp,e->speed);
        if (active) wattroff(wenemy,A_REVERSE);
        bar(wenemy,row+1,2,e->hp,e->max_hp,16,1);
        mvwprintw(wenemy,row+1,19,"STM:");
        bar(wenemy,row+1,23,e->stam,e->max_stam,8,3);
        if (e->stunned) { wattron(wenemy,COLOR_PAIR(2)); mvwprintw(wenemy,row+2,4,"[STUNNED]"); wattroff(wenemy,COLOR_PAIR(2)); }
        row += 3;
    }
    if (gs->drop_pending && gs->drop_wid)
        mvwprintw(wenemy,row+1,2,"[DROP] %s on field!",WPN_NAME[gs->drop_wid]);
    wrefresh(wenemy);

    // inventory panel (player 0)
    werase(winv); box(winv,0,0);
    wattron(winv,A_BOLD); mvwprintw(winv,0,2," INVENTORY (Hero1) "); wattroff(winv,A_BOLD);
    if (gs->nplayers > 0 && gs->players[0].alive) {
        Entity *p = &gs->players[0];
        mvwprintw(winv,1,2,"Slots: ");
        for (int i = 0; i < INV_SLOTS; i++) {
            int wid = p->inv[i].wid;
            chtype c = (wid==0) ? '.' : (chtype)WPN_NAME[wid][0];
            mvwaddch(winv,1,9+i,c);
        }
        int starts[10]; int wc = inv_list(p,starts,10);
        for (int i = 0; i < wc; i++)
            mvwprintw(winv,2+i,2,"[%d] %s (dmg:%d)",i,WPN_NAME[p->inv[starts[i]].wid],WPN_DMG[p->inv[starts[i]].wid]);
        mvwprintw(winv,2+wc+1,2,"Long-term (%d):",p->lt_count);
        for (int i = 0; i < p->lt_count; i++)
            mvwprintw(winv,3+wc+1+i,2,"[%d] %s",i,WPN_NAME[p->lt[i]]);
    }
    wrefresh(winv);

    // log panel
    werase(wlog); box(wlog,0,0);
    wattron(wlog,A_BOLD); mvwprintw(wlog,0,2," ACTION LOG "); wattroff(wlog,A_BOLD);
    Log *l = &gs->log;
    for (int i = 0; i < l->count; i++) {
        int idx = (l->head + i) % LOG_LINES;
        mvwprintw(wlog,1+i,2,"%s",l->lines[idx]);
    }
    // game over message
    if (gs->result == GS_WIN) {
        wattron(wlog,COLOR_PAIR(4)|A_BOLD);
        mvwprintw(wlog,l->count+1,2,"*** YOU WIN! All 10 enemies defeated! ***");
        wattroff(wlog,COLOR_PAIR(4)|A_BOLD);
    } else if (gs->result == GS_LOSE) {
        wattron(wlog,COLOR_PAIR(2)|A_BOLD);
        mvwprintw(wlog,l->count+1,2,"*** GAME OVER - Party wiped ***");
        wattroff(wlog,COLOR_PAIR(2)|A_BOLD);
    } else if (gs->result == GS_QUIT) {
        mvwprintw(wlog,l->count+1,2,"*** Quit ***");
    }
    wrefresh(wlog);
}

// ---- player input (runs on main thread during player turn) ----
static void do_input(int pidx) {
    Entity *p = &gs->players[pidx];

    // collect live enemies
    int eidxs[MAX_ENEMIES]; int ec = 0;
    for (int i = 0; i < gs->nenemies; i++)
        if (gs->enemies[i].alive) eidxs[ec++] = i;

    // collect inventory weapons
    int starts[10]; int wc = inv_list(p, starts, 10);

    werase(winput); box(winput,0,0);
    wattron(winput,A_BOLD);
    mvwprintw(winput,0,2," %s's TURN (HP:%d  DMG:%d) ",p->name,p->hp,p->damage);
    wattroff(winput,A_BOLD);

    // show enemies
    int r = 1;
    mvwprintw(winput,r++,2,"Enemies:");
    for (int i = 0; i < ec; i++)
        mvwprintw(winput,r++,4,"[%d] %s  HP:%d",i,gs->enemies[eidxs[i]].name,gs->enemies[eidxs[i]].hp);

    // show weapons
    r++;
    mvwprintw(winput,r++,2,"Primary weapons:");
    if (wc == 0) mvwprintw(winput,r++,4,"(none)");
    for (int i = 0; i < wc; i++)
        mvwprintw(winput,r++,4,"[%d] %s  dmg:%d",i,WPN_NAME[p->inv[starts[i]].wid],WPN_DMG[p->inv[starts[i]].wid]);

    mvwprintw(winput,r++,2,"Long-term (%d):",p->lt_count);
    for (int i = 0; i < p->lt_count; i++)
        mvwprintw(winput,r++,4,"[%d] %s",i,WPN_NAME[p->lt[i]]);

    r++;
    mvwprintw(winput,r,2,"[1]Strike [2]Exhaust [3]UseWpn [4]SwapIn [5]Heal [6]Skip [0]Quit");
    wrefresh(winput);

    // get choice - using wgetch on the input window
    echo(); curs_set(1);
    int choice = 0;
    mvwprintw(winput,r+1,2,"Choice: "); wrefresh(winput);
    wscanw(winput,"%d",&choice);

    PlayerAction act; memset(&act,0,sizeof(act));
    act.actor_id = p->id;
    act.target_id = -1;
    act.wslot = -1;
    act.lt_idx = -1;

    if (choice == 0) {
        act.type = ACT_QUIT;
        noecho(); curs_set(0);
        gs->pact = act; gs->pact.ready = 1;
        return;
    }

    if (choice == 1 || choice == 2) {
        int t = 0;
        if (ec > 1) {
            mvwprintw(winput,r+2,2,"Target [0-%d]: ",ec-1); wrefresh(winput);
            wscanw(winput,"%d",&t);
            if (t < 0 || t >= ec) t = 0;
        }
        act.target_id = gs->enemies[eidxs[t]].id;
        act.type = (choice==1) ? ACT_STRIKE : ACT_EXHAUST;
    } else if (choice == 3) {
        if (wc == 0) { act.type = ACT_SKIP; goto done; }
        int wi = 0;
        if (wc > 1) {
            mvwprintw(winput,r+2,2,"Weapon [0-%d]: ",wc-1); wrefresh(winput);
            wscanw(winput,"%d",&wi);
            if (wi < 0 || wi >= wc) wi = 0;
        }
        int t = 0;
        if (ec > 1) {
            mvwprintw(winput,r+3,2,"Target [0-%d]: ",ec-1); wrefresh(winput);
            wscanw(winput,"%d",&t);
            if (t < 0 || t >= ec) t = 0;
        }
        act.type = ACT_USE_WPN;
        act.wslot = starts[wi];
        act.target_id = (ec>0) ? gs->enemies[eidxs[t]].id : -1;
    } else if (choice == 4) {
        if (p->lt_count == 0) { act.type = ACT_SKIP; goto done; }
        int li = 0;
        if (p->lt_count > 1) {
            mvwprintw(winput,r+2,2,"Storage slot [0-%d]: ",p->lt_count-1); wrefresh(winput);
            wscanw(winput,"%d",&li);
            if (li < 0 || li >= p->lt_count) li = 0;
        }
        act.type = ACT_SWAP_IN;
        act.lt_idx = li;
    } else if (choice == 5) {
        act.type = ACT_HEAL;
    } else {
        act.type = ACT_SKIP;
    }

done:
    noecho(); curs_set(0);

    // handle weapon drop prompt before finishing turn
    if (gs->drop_pending && gs->drop_wid) {
        werase(winput); box(winput,0,0);
        mvwprintw(winput,1,2,"Enemy dropped: %s",WPN_NAME[gs->drop_wid]);
        mvwprintw(winput,2,2,"Pick it up? (1=yes 0=no): ");
        wrefresh(winput);
        echo(); curs_set(1);
        int pick=0; wscanw(winput,"%d",&pick); noecho(); curs_set(0);
        if (pick) {
            sem_wait(&gs->mu);
            inv_place(&gs->players[pidx], gs->drop_wid);
            gs->drop_pending = 0; gs->drop_wid = 0;
            sem_post(&gs->mu);
            log_push("Player picked up dropped weapon");
        }
        // if not picked, npc grabs it in process_npc_action
    }

    gs->pact = act;
    gs->pact.ready = 1;
}

// ---- process actions ----
static void process_player(PlayerAction *a) {
    Entity *actor = NULL;
    for (int i = 0; i < gs->nplayers; i++)
        if (gs->players[i].id == a->actor_id) { actor = &gs->players[i]; break; }
    if (!actor) return;

    Entity *tgt = NULL;
    if (a->target_id >= 0) {
        for (int i = 0; i < gs->nenemies; i++)
            if (gs->enemies[i].id == a->target_id) { tgt = &gs->enemies[i]; break; }
    }

    char buf[LOG_WIDTH];
    switch (a->type) {
    case ACT_STRIKE:
        if (!tgt) break;
        tgt->hp -= actor->damage;
        if (tgt->hp < 0) tgt->hp = 0;
        snprintf(buf,LOG_WIDTH,"%s struck %s for %d",actor->name,tgt->name,actor->damage);
        log_push(buf);
        // stun check 20%
        srand(now_sec()); if (rand()%5==0 && tgt->alive) {
            tgt->stunned=1; tgt->stun_until_sec=now_sec()+STUN_SECS;
            snprintf(buf,LOG_WIDTH,"%s is STUNNED for 3s!",tgt->name); log_push(buf);
            if (gs->asp_pid>0) kill(gs->asp_pid,SIGUSR1);
        }
        actor->stam = 0;
        break;
    case ACT_EXHAUST:
        if (!tgt) break;
        tgt->stam -= actor->damage;
        if (tgt->stam < 0) tgt->stam = 0;
        snprintf(buf,LOG_WIDTH,"%s drained %s stamina by %d",actor->name,tgt->name,actor->damage);
        log_push(buf); actor->stam = 0;
        break;
    case ACT_USE_WPN:
        if (!tgt || a->wslot < 0) break;
        {
            int wid = actor->inv[a->wslot].wid;
            int dmg = WPN_DMG[wid];
            tgt->hp -= dmg;
            if (tgt->hp < 0) tgt->hp = 0;
            snprintf(buf,LOG_WIDTH,"%s used %s on %s for %d",actor->name,WPN_NAME[wid],tgt->name,dmg);
            log_push(buf);
            // ultimate ability
            if (actor->has_solar && actor->has_lunar) {
                log_push("ULTIMATE ABILITY triggered! Enemies frozen 10s!");
                sem_post(&gs->mu);
                if (gs->asp_pid>0) kill(gs->asp_pid,SIGUSR2);
                gs->asp_paused=1;
                g_ult_done=0; alarm(ULT_SECS);
                while (!g_ult_done && !g_quit) { usleep(200000); redraw(); }
                if (gs->asp_pid>0) kill(gs->asp_pid,SIGCONT);
                gs->asp_paused=0;
                log_push("Ultimate ability ended");
                sem_wait(&gs->mu);
            }
        }
        actor->stam = 0;
        break;
    case ACT_SWAP_IN:
        inv_swapin(actor, a->lt_idx);
        snprintf(buf,LOG_WIDTH,"%s swapped weapon in from storage",actor->name);
        log_push(buf); actor->stam = 0;
        break;
    case ACT_HEAL:
        { int h = actor->max_hp/10; actor->hp+=h; if(actor->hp>actor->max_hp) actor->hp=actor->max_hp;
          snprintf(buf,LOG_WIDTH,"%s healed %d HP",actor->name,h); log_push(buf); }
        actor->stam = 0;
        break;
    case ACT_SKIP:
        snprintf(buf,LOG_WIDTH,"%s skipped",actor->name); log_push(buf);
        actor->stam = actor->max_stam * 0.5f;
        break;
    default: actor->stam=0; break;
    }

    // check kill
    if (tgt && tgt->hp <= 0 && tgt->alive) {
        tgt->alive=0;
        snprintf(buf,LOG_WIDTH,"%s defeated!",tgt->name); log_push(buf);
        gs->kills++;
        if (tgt->npc_wpn==0 && rand()%2==0) {
            int drops[]={WPN_VENOM,WPN_SPLINTER,WPN_HALBERD,WPN_FROST,WPN_OBSIDIAN};
            gs->drop_wid=drops[rand()%5]; gs->drop_pending=1;
        }
    }
}

static void process_npc(NpcAction *a) {
    Entity *actor=NULL;
    for (int i=0;i<gs->nenemies;i++)
        if (gs->enemies[i].id==a->actor_id){actor=&gs->enemies[i];break;}
    if(!actor) return;

    Entity *tgt=NULL;
    if (a->target_id>=0)
        for(int i=0;i<gs->nplayers;i++)
            if(gs->players[i].id==a->target_id){tgt=&gs->players[i];break;}

    char buf[LOG_WIDTH];
    switch(a->type){
    case ACT_STRIKE:
        if(!tgt||!tgt->alive) break;
        { int dmg=actor->damage+(actor->npc_wpn?WPN_DMG[actor->npc_wpn]/2:0);
          tgt->hp-=dmg; if(tgt->hp<0)tgt->hp=0;
          snprintf(buf,LOG_WIDTH,"%s strikes %s for %d",actor->name,tgt->name,dmg);
          log_push(buf);
          if(tgt->hp<=0&&tgt->alive){tgt->alive=0;snprintf(buf,LOG_WIDTH,"%s has fallen!",tgt->name);log_push(buf);}
        }
        actor->stam=0; break;
    case ACT_SKIP:
        snprintf(buf,LOG_WIDTH,"%s skipped",actor->name); log_push(buf);
        actor->stam=actor->max_stam*0.5f; break;
    default: actor->stam=0; break;
    }

    // npc grabs any pending drop
    if (gs->drop_pending && gs->drop_wid) {
        actor->npc_wpn=gs->drop_wid; gs->drop_pending=0; gs->drop_wid=0;
    }
}

// ---- game checks ----
static int check_over() {
    int alive=0;
    for(int i=0;i<gs->nplayers;i++) if(gs->players[i].alive) alive++;
    if(alive==0){gs->result=GS_LOSE;gs->running=0;return 1;}
    if(gs->kills>=WIN_KILLS){gs->result=GS_WIN;gs->running=0;return 1;}
    return 0;
}

static void spawn_wave() {
    int alive=0;
    for(int i=0;i<gs->nenemies;i++) if(gs->enemies[i].alive) alive++;
    if(alive>0||gs->kills>=WIN_KILLS) return;
    srand(now_sec());
    int n=rand()%8+2;
    gs->nenemies=n;
    for(int i=0;i<n;i++){
        Entity *e=&gs->enemies[i];
        memset(e,0,sizeof(*e));
        e->id=100+gs->kills*10+i;
        e->is_enemy=1;
        snprintf(e->name,MAX_NAME,"Enemy%d",i+1);
        e->max_hp=86+rand()%151+50;
        e->hp=e->max_hp;
        e->damage=8+10;
        e->max_stam=150;
        e->stam=0;
        e->speed=rand()%21+10;
        e->alive=1;
        for(int j=0;j<INV_SLOTS;j++) e->inv[j].start=-1;
    }
    log_push("New wave of enemies!");
    // notify asp about new wave
    if(gs->asp_pid>0) kill(gs->asp_pid,SIGUSR1);
}

// ---- stamina tick ----
static void tick() {
    long now=now_sec();
    for(int i=0;i<gs->nplayers;i++){
        Entity *p=&gs->players[i];
        if(!p->alive) continue;
        if(p->stunned && now>=p->stun_until_sec) p->stunned=0;
        if(!p->stunned){ p->stam+=p->speed; if(p->stam>p->max_stam) p->stam=p->max_stam; }
    }
    for(int i=0;i<gs->nenemies;i++){
        Entity *e=&gs->enemies[i];
        if(!e->alive) continue;
        if(e->stunned && now>=e->stun_until_sec) e->stunned=0;
        if(!e->stunned){ e->stam+=e->speed; if(e->stam>e->max_stam) e->stam=e->max_stam; }
    }
}

// find entity with highest full stamina
static int find_ready(int *is_enemy, int *idx) {
    float best=-1; *is_enemy=-1; *idx=-1;
    for(int i=0;i<gs->nplayers;i++){
        Entity *p=&gs->players[i];
        if(!p->alive||p->stunned) continue;
        if(p->stam>=p->max_stam && p->stam>best){best=p->stam;*is_enemy=0;*idx=i;}
    }
    for(int i=0;i<gs->nenemies;i++){
        Entity *e=&gs->enemies[i];
        if(!e->alive||e->stunned) continue;
        if(e->stam>=e->max_stam && e->stam>best){best=e->stam;*is_enemy=1;*idx=i;}
    }
    return (*idx>=0);
}

// ---- signal handlers ----
static void on_sigterm(int s){(void)s; g_quit=1; gs->result=GS_QUIT; gs->running=0;}
static void on_sigalrm(int s){(void)s; g_ult_done=1;}

// ---- deadlock monitor thread ----
static void *deadlock_thread(void *arg){
    (void)arg;
    while(!g_quit){
        sleep(2);
        sem_wait(&gs->art_mu);
        int sh=gs->artifacts[0].holder_id;
        int lh=gs->artifacts[1].holder_id;
        if(sh>=0 && lh>=0 && sh!=lh){
            gs->artifacts[1].holder_id=-1;
            sem_post(&gs->art_mu);
            sem_wait(&gs->mu);
            log_push("[DEADLOCK RESOLVED] Lunar Blade released");
            sem_post(&gs->mu);
        } else { sem_post(&gs->art_mu); }
    }
    return NULL;
}

// ---- init entities ----
static void init_player(Entity *p, int idx, int nplayers){
    srand(ROLL_SEED+idx*7);
    p->id=idx; p->is_enemy=0;
    snprintf(p->name,MAX_NAME,"Hero%d",idx+1);
    p->max_hp=230686+(rand()%901+100);
    p->hp=p->max_hp;
    p->damage=6+10;   // last digit of 0686 = 6
    p->max_stam=100; p->stam=0;
    p->speed=100/nplayers;
    p->alive=1; p->stunned=0;
    p->npc_wpn=0;
    for(int i=0;i<INV_SLOTS;i++){p->inv[i].wid=0;p->inv[i].start=-1;}
    p->lt_count=0; p->has_solar=p->has_lunar=0;
}

static void init_enemy(Entity *e, int idx){
    srand(ROLL_SEED+idx*13+99);
    e->id=100+idx; e->is_enemy=1;
    snprintf(e->name,MAX_NAME,"Enemy%d",idx+1);
    e->max_hp=86+(rand()%151+50);
    e->hp=e->max_hp;
    e->damage=8+10;   // second last digit of 0686 = 8
    e->max_stam=150; e->stam=0;
    e->speed=rand()%21+10;
    e->alive=1; e->stunned=0; e->npc_wpn=0;
    for(int i=0;i<INV_SLOTS;i++){e->inv[i].wid=0;e->inv[i].start=-1;}
    e->lt_count=0; e->has_solar=e->has_lunar=0;
}

// ---- main ----
int main(){
    srand(ROLL_SEED);

    // shared memory setup
    shm_unlink(SHM_NAME);
    shm_fd=shm_open(SHM_NAME,O_CREAT|O_RDWR,0666);
    if(shm_fd<0){perror("shm_open");exit(1);}
    ftruncate(shm_fd,sizeof(State));
    gs=(State*)mmap(NULL,sizeof(State),PROT_READ|PROT_WRITE,MAP_SHARED,shm_fd,0);
    if(gs==MAP_FAILED){perror("mmap");exit(1);}
    memset(gs,0,sizeof(State));

    // init semaphores (pshared=1 for cross-process)
    sem_init(&gs->mu,1,1);
    sem_init(&gs->art_mu,1,1);
    sem_init(&gs->npc_sem,1,0);
    sem_init(&gs->asp_turn,1,0);
    sem_init(&gs->input_ready,1,0);
    sem_init(&gs->input_done,1,0);

    gs->arbiter_pid=getpid();
    gs->running=1; gs->result=GS_ONGOING;
    gs->artifacts[0].present=1; gs->artifacts[0].holder_id=-1;
    gs->artifacts[1].present=1; gs->artifacts[1].holder_id=-1;
    gs->artifacts[2].present=0; gs->artifacts[2].holder_id=-1;

    // signals
    signal(SIGTERM,on_sigterm);
    signal(SIGALRM,on_sigalrm);
    signal(SIGPIPE,SIG_IGN);

    // ncurses init
    initscr(); cbreak(); noecho(); curs_set(0); keypad(stdscr,TRUE);
    start_color();
    init_pair(1,COLOR_GREEN,COLOR_BLACK);   // hp bar
    init_pair(2,COLOR_RED,COLOR_BLACK);     // empty / dead
    init_pair(3,COLOR_YELLOW,COLOR_BLACK);  // stamina
    init_pair(4,COLOR_CYAN,COLOR_BLACK);    // ultimate

    getmaxyx(stdscr,ROWS,GCOLS);
    int half_r=ROWS/2, half_c=GCOLS/2;

    // layout: top-left=party, top-right=enemy, bottom-left=inv, bottom-right=log
    wparty = newwin(half_r,    half_c,      0,      0);
    wenemy = newwin(half_r,    GCOLS-half_c, 0,      half_c);
    winv   = newwin(half_r,    half_c,      half_r, 0);
    wlog   = newwin(half_r,    GCOLS-half_c, half_r, half_c);
    
    
    // input overlay: centered, 50 wide, 20 tall
    int iw=GCOLS-4, ih=ROWS/4 + 1;

    //winput = newwin(ih, iw, ROWS/4, 2);   //the previous one, was taking input in the center of screen...
    
    // trying to fix the overlapping issue in terminal output here by setting up the input tab so that it does not block anything...
    winput = newwin(ih, iw, ROWS/4 - 1, 2);     // for testing...

    // party size prompt before forking
    clear();
    mvprintw(ROWS/2-1, GCOLS/2-14, "Choose party size (1-4): ");
    refresh(); echo(); curs_set(1);
    int nplayers=0; scanw("%d",&nplayers); noecho(); curs_set(0);
    if(nplayers<1)nplayers=1; if(nplayers>4)nplayers=4;

    gs->nplayers=nplayers;
    for(int i=0;i<nplayers;i++) init_player(&gs->players[i],i,nplayers);

    srand(ROLL_SEED+1);
    gs->nenemies=rand()%8+2;
    for(int i=0;i<gs->nenemies;i++) init_enemy(&gs->enemies[i],i);

    // fork hip
    pid_t hip=fork();
    if(hip==0){ execl("./hip_bin","hip",NULL); perror("execl hip"); exit(1); }
    gs->hip_pid=hip;
    sleep(2);

    // fork asp
    pid_t asp=fork();
    if(asp==0){ execl("./asp_bin","asp",NULL); perror("execl asp"); exit(1); }
    gs->asp_pid=asp;
    sleep(2);

    log_push("Chrono Rift - Battle begins!");
    redraw();

    // deadlock monitor
    pthread_t dtid; pthread_create(&dtid,NULL,deadlock_thread,NULL);

    // main scheduler loop
    while(!g_quit && gs->running){
        sem_wait(&gs->mu);
        tick();
        spawn_wave();

        int is_enemy, idx;
        if(!find_ready(&is_enemy,&idx)){
            sem_post(&gs->mu);
            usleep(500000);
            redraw();
            continue;
        }

        gs->turn_is_enemy=is_enemy;
        gs->turn_idx=idx;
        sem_post(&gs->mu);
        redraw();

        if(!is_enemy){
            // player turn - handle input right here on main thread
            gs->pact.ready=0;
            // signal hip which player is acting (hip just idles, arbiter does input)
            sem_post(&gs->input_ready);
            do_input(idx);
            sem_wait(&gs->input_done); // hip posts this, but we'll auto-post it ourselves
            // since arbiter handles input, just process directly
            if(gs->pact.type==ACT_QUIT){
                g_quit=1; gs->result=GS_QUIT; gs->running=0; break;
            }
            sem_wait(&gs->mu);
            process_player(&gs->pact);
            sem_post(&gs->mu);
        } else {
            // enemy turn - signal asp
            gs->nact.ready=0;
            sem_post(&gs->asp_turn);

            // wait for npc action with timeout
            struct timespec ts; clock_gettime(CLOCK_REALTIME,&ts); ts.tv_sec+=NPC_TIMEOUT;
            int r=sem_timedwait(&gs->npc_sem,&ts);
            sem_wait(&gs->mu);
            if(r==0 && gs->nact.ready){
                process_npc(&gs->nact);
            } else {
                gs->enemies[idx].stam=0;
                log_push("NPC timed out - skip");
            }
            sem_post(&gs->mu);
        }

        sem_wait(&gs->mu);
        check_over();
        sem_post(&gs->mu);
        redraw();
        usleep(300000);
    }

    // game over display
    g_quit=1;
    redraw();
    // show result for 3 seconds
    usleep(3000000);

    // cleanup
    kill(hip,SIGTERM); kill(asp,SIGTERM);
    waitpid(hip,NULL,0); waitpid(asp,NULL,0);
    pthread_cancel(dtid);

    endwin();
    sem_destroy(&gs->mu); sem_destroy(&gs->art_mu);
    sem_destroy(&gs->npc_sem); sem_destroy(&gs->asp_turn);
    sem_destroy(&gs->input_ready); sem_destroy(&gs->input_done);
    munmap(gs,sizeof(State)); shm_unlink(SHM_NAME); close(shm_fd);
    return 0;
}
