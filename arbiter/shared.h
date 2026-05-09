#pragma once
#include <semaphore.h>
#include <sys/types.h>
#include <pthread.h>
#include <stdint.h>

#define SHM_NAME        "/chrono_rift_v2"
#define ROLL_SEED       230686
#define MAX_PLAYERS     4
#define MAX_ENEMIES     9
#define INV_SLOTS       20
#define LT_SIZE         20
#define MAX_NAME        32
#define WIN_KILLS       10
#define STUN_SECS       3
#define ULT_SECS        10
#define NPC_TIMEOUT     3
#define LOG_LINES       18
#define LOG_WIDTH       56

// weapon table
#define WPN_COUNT       9
#define WPN_NONE        0
#define WPN_SOLAR       1
#define WPN_LUNAR       2
#define WPN_HALBERD     3
#define WPN_VENOM       4
#define WPN_THUNDER     5
#define WPN_OBSIDIAN    6
#define WPN_FROST       7
#define WPN_SPLINTER    8

static const char *WPN_NAME[WPN_COUNT] = {
    "None","Solar Core","Lunar Blade","Iron Halberd",
    "Venom Dagger","Thunderstaff","Obsidian Axe","Frostbow","Splinter Stick"
};
static const int WPN_SLOTS[WPN_COUNT] = { 0,10,10,7,4,6,5,6,2 };
static const int WPN_DMG[WPN_COUNT]   = { 0,95,90,55,30,50,45,48,12 };

typedef enum { GS_ONGOING=0, GS_WIN, GS_LOSE, GS_QUIT } GameResult;
typedef enum {
    ACT_NONE=0, ACT_STRIKE, ACT_EXHAUST,
    ACT_USE_WPN, ACT_SWAP_IN, ACT_HEAL, ACT_SKIP, ACT_QUIT
} ActionType;

// inventory slot
typedef struct { int wid; int start; } Slot;

typedef struct {
    int id;
    char name[MAX_NAME];
    int  is_enemy;
    int  hp, max_hp;
    int  damage;
    int  speed;
    int  max_stam;
    float stam;
    int  alive;
    int  stunned;
    long stun_until_sec;   // epoch seconds when stun ends

    // inventory
    Slot inv[INV_SLOTS];
    int  lt[LT_SIZE];
    int  lt_count;
    int  has_solar, has_lunar;

    // npc-held weapon (never dropped)
    int  npc_wpn;
    pid_t  pid;
} Entity;

// action from player (written by arbiter's input handler)
typedef struct {
    ActionType type;
    int actor_id;
    int target_id;
    int wslot;       // inventory slot index of chosen weapon
    int lt_idx;      // long term index for swap-in
    volatile int ready;
} PlayerAction;

// action from npc thread
typedef struct {
    ActionType type;
    int actor_id;
    int target_id;
    volatile int ready;
} NpcAction;

// artifact table
typedef struct {
    int present;
    int holder_id;   // -1 = free
} Artifact;

// action log ring buffer
typedef struct {
    char lines[LOG_LINES][LOG_WIDTH];
    int  head, count;
} Log;

typedef struct {
    // --- semaphores (pshared=1, live in shm) ---
    sem_t mu;           // main state lock
    sem_t art_mu;       // artifact table lock
    sem_t npc_sem;      // arbiter waits for npc action
    sem_t asp_turn;     // arbiter signals asp: enemy N's turn
    sem_t input_ready;  // arbiter signals input thread: player turn
    sem_t input_done;   // input thread signals arbiter: action ready

    // --- game state ---
    GameResult result;
    int        running;   // 0 = game over

    Entity  players[MAX_PLAYERS];
    int     nplayers;
    Entity  enemies[MAX_ENEMIES];
    int     nenemies;
    int     kills;

    // who is acting right now
    int     turn_is_enemy;   // 0=player, 1=enemy
    int     turn_idx;        // index into players[] or enemies[]

    // actions
    PlayerAction pact;
    NpcAction    nact;

    // artifacts: 0=solar,1=lunar,2=eclipse
    Artifact artifacts[3];
    int eclipse_spawned;

    // weapon drop
    int drop_wid;
    int drop_pending;

    // log
    Log log;

    // pids
    pid_t arbiter_pid;
    pid_t hip_pid;
    pid_t asp_pid;

    // flags
    int asp_paused;
    int ult_done;     // SIGALRM sets this
} State;
