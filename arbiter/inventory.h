#pragma once
#include "shared.h"
#include <string.h>

// clear all slots belonging to weapon starting at start
static void inv_clear(Entity *e, int start) {
    int n = WPN_SLOTS[e->inv[start].wid];
    for (int i = start; i < start+n && i < INV_SLOTS; i++) {
        e->inv[i].wid = 0; e->inv[i].start = -1;
    }
}

// find contiguous free run of length n, return start or -1
static int inv_find(Entity *e, int n) {
    int run = 0;
    for (int i = 0; i < INV_SLOTS; i++) {
        run = (e->inv[i].wid == 0) ? run+1 : 0;
        if (run >= n) return i-n+1;
    }
    return -1;
}

// list distinct weapons: fills starts[], returns count
static int inv_list(Entity *e, int starts[], int max) {
    int c = 0;
    char seen[INV_SLOTS] = {0};
    for (int i = 0; i < INV_SLOTS && c < max; i++) {
        if (e->inv[i].wid && !seen[i]) {
            starts[c++] = e->inv[i].start;
            int s = e->inv[i].start, n = WPN_SLOTS[e->inv[i].wid];
            for (int j = s; j < s+n && j < INV_SLOTS; j++) seen[j]=1;
        }
    }
    return c;
}

// update solar/lunar flags
static void inv_flags(Entity *e) {
    e->has_solar = e->has_lunar = 0;
    for (int i = 0; i < INV_SLOTS; i++) {
        if (e->inv[i].wid==WPN_SOLAR && e->inv[i].start==i) e->has_solar=1;
        if (e->inv[i].wid==WPN_LUNAR && e->inv[i].start==i) e->has_lunar=1;
    }
}

// swap weapon at start -> long term
static int inv_swap_out(Entity *e, int start) {
    if (e->lt_count >= LT_SIZE) return 0;
    e->lt[e->lt_count++] = e->inv[start].wid;
    inv_clear(e, start);
    return 1;
}

// place weapon wid into inventory, swapping out minimally
static int inv_place(Entity *e, int wid) {
    int n = WPN_SLOTS[wid];
    int s = inv_find(e, n);
    if (s >= 0) goto place;
    // swap out weapons one by one until enough contiguous space
    {
        int starts[10]; int wc = inv_list(e, starts, 10);
        for (int i = 0; i < wc; i++) {
            if (!inv_swap_out(e, starts[i])) break;
            s = inv_find(e, n);
            if (s >= 0) goto place;
        }
    }
    return 0;
place:
    for (int i = s; i < s+n; i++) { e->inv[i].wid=wid; e->inv[i].start=s; }
    inv_flags(e);
    return 1;
}

// swap in from long term by index
static int inv_swapin(Entity *e, int lt_idx) {
    if (lt_idx < 0 || lt_idx >= e->lt_count) return 0;
    int wid = e->lt[lt_idx];
    for (int i = lt_idx; i < e->lt_count-1; i++) e->lt[i]=e->lt[i+1];
    e->lt_count--;
    return inv_place(e, wid);
}
