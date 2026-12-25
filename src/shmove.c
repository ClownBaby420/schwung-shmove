/*
 * SHMOVE 1.0.0 -- presses the next step button for you.
 *
 * Pads go from the hardware straight to Move; this code only listens to them, so
 * it cannot delay a note. When a pad goes down it presses the next step on
 * Move, which writes the pad(s) being held (Move manual 9.5). It keeps no
 * pattern: Move's clip is the only copy.
 *
 * Move starts playing when a step press creates a clip, and only then. So the
 * clip is made before anyone plays ("prep"): a note on a far step, which playback
 * doesn't reach, Play to stop again, and the note is taken out. That leaves an
 * empty clip, which Move doesn't save unless something is played into it.
 *
 * Play is a toggle, so a press too many starts Move in the middle of playing. The
 * rule here: Play is pressed only to stop Move, once for each time it started, and
 * not at all if it isn't running at the moment the press goes out (drain()).
 *
 * On a track with a drum kit a step press writes or removes one note only: that of
 * the selected drum, the one hit last. See "drums" for what follows from that.
 *
 * The 16 step buttons show one page of the clip. Writing goes on past it, up to 256 steps:
 * see "pages".
 *
 * Everything here runs on Schwung's audio callback, once per 2.9 ms frame:
 * no allocation, no I/O, no libc. Times below are in frames.
 *
 * Injected presses reach Move in order, and only after two frames without other
 * input (Schwung's rule), so a step press lands about 25 ms after its pad.
 */
#include "host/plugin_api_v1.h"
#define MOVE_INFO_NO_READER
#include "host/move_info.h"
#ifndef SURFACE                                          /* the tests have their own */
#include <fcntl.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>
#endif

/* Exported by Schwung; weak, so an older Schwung without it still loads us. */
extern int schwung_move_info(move_info_t *out, size_t cap) __attribute__((weak));

#define MS(x)      ((x) * 441 / 1280)
#define STEPS      256        /* written at most, also the limit of Move's 16 bars in sixteenths */
#define BUTTONS    16
#define BARS       16         /* the longest clip */
#define QUEUE      256
#define STEP_NOTE  16
#define PAD_FIRST  68
#define PADS       32
#define CC_PLAY    85
#define CC_TRACK1  43          /* and 42, 41, 40 */
#define CC_SHIFT   49
#define CC_UNDO    56
#define CC_DELETE  119
#define CC_LOOP    58
#define CC_WHEEL   14
#define CC_LEFT    62
#define CC_RIGHT   63

#define QUIET      3          /* frames after a pad/step before Move takes a press */
/* Chord or two notes in a row? The step is pressed as soon as Move takes it, about 12 ms
 * after the pad, and Move adds what is hit while it is down: two pads this close are
 * always a chord. What tells is how close together they are struck, as fast playing
 * overlaps too: up to CHORD (in a run up to half of the time between its notes) they are
 * one if both are held for TOGETHER; the first one let go before that is a run. */
#define JOIN       MS(20)
#define CLOSE      MS(40)     /* at most this in a run */
#define CHORD      MS(60)
#define LAST       MS(75)     /* the late finger of what is a chord already */
#define SPAN       MS(82)     /* a whole chord, from its first pad to its last */
#define DRUMS      MS(35)     /* two drums, no time to look at the fingers */
#define TOGETHER   MS(80)
#define STAB       MS(12)     /* fingers of a short chord leave within this of each other */
#define RUN        MS(150)    /* notes this close make a run */
#define REST       MS(30)     /* a chord is written again this long after its last pad */
#define TAPPED     MS(500)    /* a step held shorter than this was tapped */
#define HOLD_MIN   3          /* shortest press of a step; Schwung itself taps with 1 */
#define GAP        2          /* between presses that depend on each other */
#define WATCH      MS(1500)   /* how long after a write Move may start by itself */
#define SETTLE     MS(1500)   /* the set file may still say "empty" this long */
#define PREP_WAIT  MS(350)    /* no clip in sight this long after the press that makes one: once more */
#define SLOW_START MS(3000)   /* there is a clip, but Move takes its time to start */
#define NOTE_WAIT  MS(1000)   /* ...while a note of the player's is waiting for that */
#define LATE       MS(4000)   /* given up on, it is still stopped if it starts after all */
#define HELD       MS(400)    /* a step held this long: pressing a later one makes its note longer (0.35 s works) */
#define LONGER     MS(340)    /* ...and shorter than this: that is a note of its own */
#define NO_TAP     MS(600)    /* a step held this long isn't turned off when let go */
#define CALM       MS(250)    /* no pads for this long: time to hold a step */
#define SOFT_CALM  MS(60)
#define STOP_WAIT  MS(500)    /* Move got our Play and still runs after this: it was lost, once more */
#define OWN_PLAY   MS(20)     /* before stopping Move: ui.js may still be telling that it was the player */
#define DWELL      MS(30)     /* stay this long on a track before its clip is made */
#define RINGING    MS(400)    /* notes may still ring this long after the last pad */
#define ALIVE      MS(1000)   /* ui.js asks for the state at least this often while it is on screen */
#define TURNED     MS(4000)   /* a page that isn't there this long after an arrow never came */
#define SWITCH     MS(150)
#define SHIFT_LEAD MS(60)     /* Move's pads know of Shift only a while after it goes down... */
#define SHIFT_TAIL MS(60)     /* ...and after it is let go */
#define SLOWEST    MS(2000)   /* pads further apart than this have no beat */
#define NO_BEAT    MS(1000)   /* before there is one: wait this long */
#define SHIFT_REST MS(1000)   /* Move locks Shift when it is tapped twice in a row */
#define WHEEL_CALM MS(120)    /* the wheel is turned when no pad was hit for this long... */
#define WHEEL_SOON MS(40)     /* ...or this, if that doesn't happen */
#define WHEEL_WAIT MS(600)
#define WHEEL_LAST MS(4000)   /* pads too fast for that: even so, after this */
#define WHEEL_REST MS(500)    /* the bar is made whole when no pad was hit for this long */
#define WHEEL_SEEN MS(700)    /* it takes Schwung this long, at most, to tell what the wheel did */
#define WHEEL_HELD MS(220)    /* Loop is down this long before the first click: sooner than about 150 ms Move takes none */
#define WHEEL_SURE MS(60)     /* ...and no more is to come after this */
#define WHEEL_TAIL MS(60)     /* Loop and Shift stay down this long after it, as Move looks at them now and then only */
#define WHEEL_NEWS MS(250)    /* no other length by then: that was it */
#define WHEEL_EACH MS(40)     /* clicks one by one: as fast as a hand */
#define CLICKS     60         /* at once */
#define NO_LOOP_TAP MS(520)   /* Loop let go sooner, with nothing done, opens Move's Loop Mode */
#define PLAY_QUIET MS(80)     /* nothing is sent this long after the player's Play */
#define UNSEEN     60         /* frames without anything until our presses are taken for delivered */
#define SOUNDING   32
#define FINGER     MS(60)     /* a note this soon after a pad is that pad's */
#define LET_GO     MS(100)    /* Move has ended a note this long after it stopped, or the pad was let go */
#define MIDI_IN    2048       /* in Schwung's mailbox: 31 events of 8 bytes */

typedef struct {
    uint8_t p[4];
    uint8_t gap;              /* frames after the one before */
    uint8_t tap, k;           /* a step pressed to turn a note on or off; which one */
    int8_t turn;              /* an arrow: pages forward */
    uint8_t select;           /* the pad that selects a drum, + 1 */
    uint8_t off;              /* not sent after all */
} out_t;

static const host_api_v1_t *host;

static struct {
    uint32_t now, input_at, got_at;
    out_t q[QUEUE];
    unsigned qr, qw;
    unsigned qd;              /* ...and how many of these Move has: see delivered() */
    int idle;                 /* frames in which nothing came in */
    unsigned tap_on, tap_off; /* the last tap on a step: its press and release in q */

    uint8_t down[PADS];       /* pads under a finger */
    uint8_t cut[PADS];        /* ...that Move was already told are up */
    uint16_t steps;           /* step buttons under a finger (bits) */

    int cursor;               /* next step to write, end() = full */
    int act;                  /* step being written, -1 = none */
    uint32_t pads;            /* the pads it is made of */
    uint32_t hit_at;          /* the last pad that went down */
    int act_sent;             /* its press was queued */
    int tie;
    int run;                  /* in the middle of a run */
    uint32_t lead;            /* ...this long after the note before */
    int maybe;                /* a pad that is a chord with S.act or the next step, -1 = none */
    int roll;                 /* and one more after it: a slowly rolled chord, or a run; -1 = none */
    uint32_t maybe_until;
    int split;                /* its step's own pads were let go: the next step, unless it goes too */
    uint32_t split_at, maybe_gap, roll_gap;

    /* A step that has notes is only ever turned off by pressing it, whatever pads are
     * held (seen on the device). So to change one: tap it off, then on again.
     * 1 = to be turned off, 2 = being turned off, 3 = to be written, 4 = being written */
    int fix, fix_step, fix_again;
    uint32_t fix_pads, fix_at;

    int mods, notes, on;      /* from the UI: a modifier is held (2: Shift alone); pads are notes */
    int shortcut;             /* a step was pressed with it */
    int del_alone, empty;
    int empties;              /* tracks whose slot holds no clip (bits), to know it at once on a switch */
    uint32_t wrote_at;
    int wrote;
    uint32_t gone_at;         /* when Delete took the clip: the set file may still show it */

    uint32_t watch_until;     /* stop Move if it starts by itself; 0 = off */
    uint32_t ran_at;          /* last seen stopped */
    int starting;             /* a step waits for the new clip to start Move, so it is already past */
    int stop;                 /* 1 = Play queued to stop Move, 2 = and once more; 0 = not since it started */
    unsigned stop_end;        /* where in q */
    uint32_t stop_at;
    unsigned own_play;

    int prep;                 /* 1 waiting for Move to start, 2 to stop */
    int prep_try, prep_step, far;     /* prep_try: 1 = second try, 2 = begin() did it */
    int prep_pad;             /* the only pad in the far note, if known, else -1 */
    uint32_t prep_at, prep_ok_at, pad_at;
    int extra;                /* the far note still has to be taken out */
    int taking;               /* ...is being taken out */
    int last_pad;
    int soft;                 /* Move doesn't write the last pad by itself: press it again */
    uint32_t ui_at;           /* when ui.js last asked: without its screen, nothing is written */

    int arrow_passed[2];
    uint8_t mark[4][STEPS];   /* steps known to have notes: written since opening */
    int known;                /* ...and there are no others: the clip was empty */
    uint16_t edited;          /* step buttons under a finger that got pads */
    int tapped;               /* the step under a finger that may turn out to be tapped, -1 = none */
    uint32_t tapped_at;
    int playing, track;       /* -1 = unknown */
    uint32_t stopped_at;
    struct { uint8_t ch, n; uint32_t at, pads, free_at; double beat; } sound[SOUNDING];     /* see "notes left sounding" */
    int sounds, loop;         /* loop: beats in the longest clip that plays, 0 = unknown */
    uint32_t outside[4];      /* notes held on a keyboard on Move's USB port (bits) */
    uint32_t pad_hit[PADS];
    struct { int cursor, known; } place[4];     /* where writing goes on in the other tracks */
    uint32_t want[4][STEPS];  /* pads written to each step since opening */

    int drums;                /* tracks with a drum kit (bits) */
    uint32_t has[4][STEPS];   /* drums: the ones Move has on each step */
    int voice[4];             /* the selected one */
    int chosen[4];            /* ...by the player: selected again when SHMOVE is done with another */
    uint8_t hard[PADS];       /* how hard each pad was hit last */
    int del;                  /* Delete is held */

    int made, late, owed;     /* the new clip was seen; Move may still start; tracks with a far note to take out (bits) */

    /* Longer notes: see "longer notes" */
    uint8_t longer[4][STEPS]; /* length still to be given to a step, 0 = none */
    uint32_t arrow_at;
    int seen_off;             /* an arrow did something else than was counted on */
    int hold;                 /* 1 a step is held to do that, 2 to be let go without, 3 being let go */
    int hold_step, hold_track;
    unsigned hold_on, hold_off;       /* its press and release in q */
    uint32_t hold_at;
    int hold_edit;            /* something was done with it, so it isn't a tap any more */
    int hold_to;              /* the later step, down between these two */
    unsigned to_on, to_off;
    uint32_t stray[4][STEPS]; /* pads hit while a step was down for something else: Move put them on it too */
    int given;                /* ...which happens to be the step it was meant for */
    uint8_t lost[4][STEPS];   /* steps whose own note went that way */
    int healing;              /* S.fix is about one of those */
    uint32_t took;            /* drums: what the last tap on a step takes off when it ends */
    int touched;              /* the pad that just went down did so while a step was down */
    /* See "pages" */
    int bar, triplet;         /* steps in a bar; a grid of triplets */
    int shown[4], seen[4];    /* the page each track shows once Move has all presses; that it shows now */
    int top[4];               /* pages in the clip */
    int stop_page[4];         /* Move didn't go past this one */
    uint32_t turned_at;

    /* See "closing the loop" */
    int paused[4];            /* pads only play */
    int until[4];             /* the step the loop has to end before, 0 = as it is */
    int closed[4];            /* where it ended when writing went on, 0 = it wasn't closed */
    int past[4];              /* the end of the last note written since writing went on */
    int fresh[4];             /* the player wrote, or went to another step, since then */
    int length[4];            /* steps in the loop, 0 = unknown */
    int before[4];            /* ...when SHMOVE first saw the clip: it may have notes that far */
    uint16_t span[4][STEPS];  /* steps a note takes, if more than one */
    int loop_down;            /* Move has Loop held */
    int turned, turns, was;   /* clicks sent, how often, and the length before */
    int turning, turn_track;  /* our Loop is down: 2 = and Shift */
    int again, wheel_sent;    /* how often clicks were sent since; whether any went out */
    uint32_t wheel_at;        /* the last click */
    int singly;               /* one message has to be one click */
    uint32_t until_at, turn_at, length_at;       /* asked for; the last clicks; the last change seen */
    int careful;              /* the last clicks did something else: go on with one */
    int shift_lead, inexact;  /* frames from Shift to the first click; it couldn't be done */
    uint32_t onset, beat;             /* the last pad that began a step's worth of notes, and the time since the one before */
    int picking, shifted;     /* our Shift is down to select a drum: sent, and seen by Move */
    uint32_t pick_at;         /* ...and when that began or ended */
    uint32_t shift_at;        /* the last time Shift moved, by whoever */
    int loop_used, loop_step; /* ...and the wheel was turned, or a step pressed, meanwhile */
    int switching;            /* a Track button was pressed; Schwung will tell in a moment */
    uint32_t switch_at, play_at;

    int maybe_inside;         /* the pad in doubt came while its step was down */

    /* See "the light" */
    struct { uint8_t v, ch, known, back, lit, ours; uint16_t sent; uint32_t at, quiet; } led[BUTTONS];
    uint32_t lights_quiet;
    int lights_now;

    /* See "steps that were there already" */
    struct { uint8_t read, was, from, alone; uint32_t press_at, change_at; } lamp[BUTTONS];
    uint32_t row_at, row_change_at;   /* something made Move paint them all again; the last change of one */
    uint32_t unsure[4][STEPS];        /* written without knowing what was there (drums: a bit each) */
    uint8_t tries[4][STEPS];
    uint32_t paint, row_paint;        /* the longest it took until a light changed; all of them */
    int sure, strange;                /* a press was seen to light its step; the lights mean something else here */
    uint32_t strange_at;
    int tapped_read;                  /* what the light of S.tapped showed before */
    int menu;                         /* a step was pressed with a modifier: Move may show a choice there */
} S;

/* ---------- presses sent to Move ---------- */
static void push(uint8_t cin, uint8_t st, uint8_t d1, uint8_t d2, int gap)
{
    if (S.qw - S.qr >= QUEUE) return;
    out_t *o = &S.q[S.qw++ % QUEUE];
    o->p[0] = cin; o->p[1] = st; o->p[2] = d1; o->p[3] = d2;
    o->gap = (uint8_t)gap; o->tap = o->k = o->select = o->off = 0; o->turn = 0;
}
static void cc(int n, int v, int gap)    { push(0x0B, 0xB0, (uint8_t)n, (uint8_t)v, gap); }
static int here(void) { return S.track < 0 ? 0 : S.track; }
static int drum(void) { return S.drums >> here() & 1; }

/* ---------- pages ---------- */
/* Steps are counted from the start of the clip, in the grid that is set on Move. A page is
 * what the buttons show of them: a bar, or 16 steps of it if it has more (1/32: two pages
 * a bar). With triplets every fourth button is off. Left and Right on Move turn the page,
 * and on the page after the last bar a step press makes the clip a bar longer. So the page
 * is turned right before a step is pressed that isn't on it. The arrows are kept from
 * Move, so it can be counted along; ui.js compares it with Move's own (see "page"). */
#define NO_STOP 127
static int per_page(void) { return S.triplet ? 12 : BUTTONS; }
static int bar_pages(void) { return (S.bar + per_page() - 1) / per_page(); }
static int page(int k)    { return k / S.bar * bar_pages() + k % S.bar / per_page(); }
static int first(int p)   { return p / bar_pages() * S.bar + p % bar_pages() * per_page(); }
static int count(int p)   { int n = S.bar - p % bar_pages() * per_page(); return n < per_page() ? n : per_page(); }
static int button(int k)  { int i = k % S.bar % per_page(); return S.triplet ? i + i / 3 : i; }
static int step_at(int b)                                /* the step on a button now, or -1 */
{
    int p = S.seen[here()], i = S.triplet ? b - b / 4 : b;
    if ((S.triplet && b % 4 == 3) || i >= count(p) || first(p) + i >= STEPS) return -1;
    return first(p) + i;
}
static int end(void)      { return S.bar * BARS < STEPS ? S.bar * BARS : STEPS; }
static int bar_after(int k) { return (k / S.bar + 1) * bar_pages(); }
static int full(void)     { return S.cursor >= end() || page(S.cursor) > S.stop_page[here()]; }
/* Move goes one page past the clip, not further: a rest can't go past that one either. */
static int reach(int k)
{
    int top = S.top[here()], last;
    if (S.act >= 0 && bar_after(S.act) > top) top = bar_after(S.act);
    last = first(top) + count(top) - 1;
    if (last >= end()) last = end();
    return k < last ? k : last;
}

/* Loop, and Shift if it's down, are let go before anything else is pressed: see turning(). */
static void let_go(void)
{
    if (!S.turning) return;
    int gap = S.qd != S.qw || S.now - S.wheel_at < WHEEL_TAIL ? WHEEL_TAIL : 1;      /* Move may not have looked yet */
    if (S.turning == 2) cc(CC_SHIFT, 0, gap);
    cc(CC_LOOP, 0, S.turning == 2 ? GAP : gap);
    S.turning = 0;
    S.turn_at = S.wheel_at;
}
static void step(int k, int on, int gap)
{
    let_go();
    push(on ? 0x09 : 0x08, on ? 0x90 : 0x80, (uint8_t)(STEP_NOTE + button(k)), on ? 127 : 0, gap);
    S.q[(S.qw - 1) % QUEUE].k = (uint8_t)k;
}
static void hold_end(void) { step(S.hold_step, 0, GAP); S.hold = 3; S.hold_off = S.qw; }
/* The page Move will show, with the arrows that are still on their way. */
static int no_clip(void) { return S.empty && !S.wrote; }      /* Move shows just the one page */
static void show_again(void)
{
    int p = S.seen[here()];
    for (unsigned i = S.qd; i != S.qw; i++) if (!S.q[i % QUEUE].off && (p += S.q[i % QUEUE].turn) < 0) p = 0;
    S.shown[here()] = p;
}
static void show(int p)
{
    int *shown = &S.shown[here()];
    if (p == *shown) return;
    let_go();
    if (S.hold == 1 || S.hold == 2) {                    /* an arrow would move the held step's notes: let go of it */
        int pad = PADS - 1;                              /* adding a pad and taking it off again: so it isn't a tap */
        if (drum()) pad = S.voice[here()];
        else while (pad && (S.down[pad] || S.want[here()][S.hold_step] >> pad & 1)) pad--;
        for (int i = 0; i < 4; i++) push(i & 1 ? 0x08 : 0x09, i & 1 ? 0x80 : 0x90, (uint8_t)(PAD_FIRST + pad), !(i & 1), GAP);
        hold_end();
    }
    for (int by = p > *shown ? 1 : -1; *shown != p; *shown += by) {
        cc(by > 0 ? CC_RIGHT : CC_LEFT, 127, GAP);
        S.q[(S.qw - 1) % QUEUE].turn = (int8_t)by;
        cc(by > 0 ? CC_RIGHT : CC_LEFT, 0, GAP);
    }
}
static void tap(int k)
{
    show(page(k));
    if (bar_after(k) > S.top[here()]) S.top[here()] = bar_after(k);
    step(k, 1, GAP); S.tap_on = S.qw;
    S.q[(S.qw - 1) % QUEUE].tap = 1;
    step(k, 0, HOLD_MIN); S.tap_off = S.qw;
}

static void stop_move(void)
{
    if (S.playing != 1 || S.stop) return;
    let_go();
    cc(CC_PLAY, 127, GAP); cc(CC_PLAY, 0, GAP);
    S.stop = 1; S.stop_end = S.qw; S.stop_at = S.now;
}
static uint32_t pads_down(void) { uint32_t m = 0; for (int i = 0; i < PADS; i++) if (S.down[i]) m |= 1u << i; return m; }
/* Any news of Move starting or stopping, or the player's own Play. */
static void stop_over(void) { S.stop = 0; }

static int shift_rested(void);
static void skip(int n) { while (n--) S.q[S.qr++ % QUEUE].off = 1; }
static void drain(void)
{
    if (S.switching && S.now - S.switch_at < SWITCH) return;      /* a press now would be for the other track */
    S.switching = 0;
    if (S.now - S.play_at < PLAY_QUIET) return;          /* Move is busy starting or stopping */
    while (S.qr != S.qw) {
        out_t *o = &S.q[S.qr % QUEUE];
        if (S.now - S.input_at < QUIET) return;
        if (o->gap && (S.qd != S.qr || S.now - S.got_at + 1 < o->gap)) return;       /* Move doesn't have the one before yet */
        if (o->p[1] == 0xB0 && o->p[2] == CC_PLAY && o->p[3] && (S.playing != 1 || (int)(S.own_play - S.qr) > 0)) {
            skip(2);                                     /* stopped already, or the player's turn */
            continue;
        }
        if (o->turn && (S.steps || S.mods)) return;      /* it would be a shortcut of Move's */
        int pick = o->p[2] == CC_SHIFT && o->k;
        if (o->p[1] == 0x90 && o->p[2] < PAD_FIRST && S.now - S.pick_at <= SHIFT_TAIL) return;       /* Move may not take pads for it yet */
        if (pick && o->p[3] && (S.steps || S.mods || pads_down())) {      /* not now after all */
            skip(4);
            continue;
        }
        if (o->p[2] == CC_SHIFT && o->p[3] && !pick && !o->select) {      /* for the wheel */
            if (!shift_rested()) return;                 /* the player just used it: twice would lock it */
            if (S.paused[here()] && S.now - S.until_at < WHEEL_LAST && (pads_down() || S.now - S.pad_at < WHEEL_SOON)) return;       /* a pad would be silent */
        }
        if (o->select && (S.steps || S.mods || (int32_t)(S.hit_at - S.pick_at) >= 0)) {      /* only let go of Shift, at once */
            skip(2);
            S.shift_at = S.now;                          /* that is a tap of Shift */
            continue;
        }
        if (!host || !host->midi_inject_to_move) { skip(1); continue; }
        if (!host->midi_inject_to_move(o->p, 4)) return;        /* full: retry */
        if (o->p[2] == CC_SHIFT && !o->k) S.shift_at = S.now;
        if (o->p[1] == 0xB0 && o->p[2] == CC_WHEEL) { S.wheel_at = S.now; S.wheel_sent = 1; }
        if (pick) S.picking = o->p[3] != 0;
        if (o->p[2] == CC_SHIFT || o->p[2] == CC_LOOP) S.pick_at = S.now;
        S.qr++;
    }
}

/* Move may be changing its lights now: that of one step button, or (-1) all of them. */
static void lights_wait(int b)
{
    if (b < 0) S.lights_quiet = S.now + MS(200);
    else S.led[b].quiet = S.now + MS(250);
}
#define NOTE_LIT  122
#define HELD_LIT  127
#define CHOICE_LIT 124                                  /* a choice, such as of a loop length: tells nothing */
#define PAINTED   MS(30)                                 /* after a change: that was it */
#define UNCHANGED MS(250)                                /* no change by then: there is none */
/* ...and what they showed (one or all) may not be so any more: see old_frame(). */
static void lamps_new(int b)
{
    if (b >= 0) { S.lamp[b].read = 0; S.lamp[b].alone = S.now - S.row_at > UNCHANGED && S.now - S.lamp[b].press_at > UNCHANGED; S.lamp[b].press_at = S.now; S.lamp[b].from = S.lamp[b].was; return; }
    for (int i = 0; i < BUTTONS; i++) S.lamp[i].read = 0;
    S.row_at = S.now;
}
static void lamps_cc(int n, int v)
{
    if (v || n == CC_SHIFT || n == CC_LOOP || n == CC_DELETE) lamps_new(-1);
    if (v && n == CC_UNDO) for (int k = 0; k < STEPS; k++) S.unsure[here()][k] = 0;
}

/* Could step k have had notes before SHMOVE was opened? Past the end of the clip, and in a clip that was
 * made here, there are none, whatever the lights look like: Move may not paint such a page at all. */
static int was_there(int k) { return !S.known && k < S.before[here()]; }

/* Schwung hands our presses to Move at the start of a frame, only after two frames without
 * any input: a finger's pressure on a pad counts, too, so that can take a while. When it
 * does they are in its mailbox, just like the player's. That tells whether a pad came
 * before or after one of our presses, and keeps them apart as they were meant to be. */
static void got(const out_t *o)
{
    uint32_t v = 1u << S.voice[here()];
    S.got_at = S.now;
    if (o->p[1] == 0xB0) lights_wait(-1); else if (o->p[2] < PAD_FIRST) lights_wait(o->p[2] - STEP_NOTE);
    /* The player had just pressed an earlier step: with a later one added, that is no tap to Move. */
    if (o->p[1] == 0x90 && o->p[2] < PAD_FIRST && S.tapped >= 0 && S.steps && step_at(o->p[2] - 16) > S.tapped) {
        if (drum()) { S.want[here()][S.tapped] |= v; S.has[here()][S.tapped] |= v; }      /* the press wrote it, or it stays */
        S.tapped = -1;
    }
    if (o->p[1] == 0xB0) lamps_cc(o->p[2], o->p[3]);
    else if (o->p[2] < PAD_FIRST) {
        int b = o->p[2] - STEP_NOTE;
        if (o->tap && was_there(o->k)) {
            if (!drum()) S.unsure[here()][o->k] = S.fix != 2;       /* 2: the one that takes the old notes off */
            else if (!(S.has[here()][o->k] & v)) S.unsure[here()][o->k] |= v;
        }
        int slow = S.fix == 4 || S.lamp[b].read == 1;    /* seen to be empty, or its light may still go out for the press before */
        lamps_new(b);
        if (slow) S.lamp[b].from = 0;
    }
    if (o->p[2] == CC_SHIFT && o->k) { S.shifted = o->p[3] != 0; S.pick_at = S.now; }
    /* What an arrow does depends on whether a step is held when it gets there, not when it was sent. */
    int turn = o->turn;
    if (o->p[1] == 0xB0 && (o->p[2] == CC_LEFT || o->p[2] == CC_RIGHT) && o->p[3] && S.notes && !turn == !S.steps) {
        turn = turn || S.mods ? 0 : o->p[2] == CC_RIGHT ? 1 : -1;
        if (S.seen[here()] + turn > S.top[here()]) turn = 0;
        S.seen_off = 1;
    }
    if (turn) { int *seen = &S.seen[here()]; *seen = *seen + turn < 0 ? 0 : *seen + turn; S.turned_at = S.now; }
    else if (o->select) { S.voice[here()] = o->select - 1; lamps_new(-1); }
    else if (o->tap && drum()) {
        uint32_t *has = &S.has[here()][o->k];
        S.took = *has & v;
        *has ^= v;
    } else if (S.hold && S.qd == S.hold_on - 1 && drum()) {       /* held for a longer note, but another drum was just hit: written */
        uint32_t *has = &S.has[here()][S.hold_step];
        if (!(*has & v)) { *has |= v; S.hold = 2; S.hold_edit = 1; }
    }
}
/* Is this event from the mailbox the next of ours? */
static int is_ours(const uint8_t *e)
{
    while (S.qd != S.qr && S.q[S.qd % QUEUE].off) S.qd++;
    if (S.qd == S.qr) return 0;
    const out_t *o = &S.q[S.qd % QUEUE];
    for (int i = 0; i < 4; i++) if (e[i] != o->p[i] || e[4 + i]) return 0;       /* the player's have a time */
    got(o);
    S.qd++;
    if (S.seen_off) { S.seen_off = 0; show_again(); }
    return 1;
}
/* Should they never be seen there. */
static void delivered(int quiet)
{
    S.idle = quiet ? S.idle + 1 : 0;
    while (S.qd != S.qr && (S.q[S.qd % QUEUE].off || S.idle > UNSEEN)) {
        if (!S.q[S.qd % QUEUE].off) got(&S.q[S.qd % QUEUE]);
        S.qd++;
        if (S.seen_off) { S.seen_off = 0; show_again(); }
    }
}
static int tap_inside(void) { return S.qd >= S.tap_on && S.qd < S.tap_off; }     /* Move has the step down */
static int tap_done(void)   { return S.qd >= S.tap_off; }

static int tap_step(void)   { return S.q[(S.tap_on - 1) % QUEUE].k; }
static int held_inside(void) { return S.hold && S.qd >= S.hold_on && (S.hold < 3 || S.qd < S.hold_off); }
static int to_inside(void)   { return S.hold == 3 && S.qd >= S.to_on && S.qd < S.to_off; }

/* ---------- drums ---------- */
/* On a drum track a step press turns the note of the selected drum on or off, and
 * leaves the other drums on that step alone. Hitting a pad selects it. So each drum is
 * written while it is the selected one, and what Move has on each step is counted
 * along. Two drums hit within about 15 ms: only the later one is still selected when
 * the step is pressed. The other is selected again with Shift + pad, which makes no
 * sound (tried on a Move), and the step is pressed once more. The same goes for a note
 * that has to be taken out.
 * Shift has to be down for a while before that: with both in one frame the drum is
 * heard once more (seen on a real Move). A pad hit by the player meanwhile, or right
 * after, would be silent, so this waits for a gap: see pad_due(). */
#define NO_VOICE 31                                      /* not known yet: none was hit */
static uint32_t drum_bit(int p) { return 1u << (p % 8 < 4 ? p : S.voice[here()]); }     /* right half: the selected drum */
static int drum_step(uint32_t drums)                     /* a step where one of these is not as it should be, or -1 */
{
    uint32_t *want = S.want[here()], *has = S.has[here()];
    if (!drum() || S.prep == 1) return -1;
    if (S.act >= 0 && (want[S.act] ^ has[S.act]) & drums) return S.act;
    for (int k = 0; k < STEPS; k++) if ((want[k] ^ has[k]) & drums) {
        int away = page(k) - S.shown[here()];            /* far back: not while playing */
        if ((away >= -1 && away <= 1) || S.now - S.hit_at > CALM) return k;
    }
    return -1;
}
/* A step to be looked at again: its drum was no longer selected when its light could have told, or -1. */
static int drum_check(void)
{
    if (!drum() || !S.sure || S.prep || S.act >= 0 || S.now - S.hit_at < CALM || S.now - S.arrow_at < CALM) return -1;
    for (int k = 0; k < STEPS; k++) if (S.unsure[here()][k] & ~(1u << NO_VOICE)) return k;
    return -1;
}
static int drum_due(void) { return drum_step(1u << S.voice[here()]); }      /* a step to press for the selected drum */
static int drum_other(void)                              /* a drum to select, or -1 */
{
    int t = here(), k = drum_step(~(1u << NO_VOICE)), v = S.chosen[t], c = k < 0 ? drum_check() : -1;
    if (!drum()) return -1;
    if (c >= 0 && !(S.unsure[t][c] >> S.voice[t] & 1)) for (v = 0; !(S.unsure[t][c] >> v & 1); v++) {}
    else if (c >= 0) return -1;
    if (k >= 0) {
        uint32_t due = (S.want[t][k] ^ S.has[t][k]) & ~(1u << NO_VOICE);
        for (v = 0; !(due >> v & 1); v++) {}
    }
    return v == S.voice[t] || v == NO_VOICE ? -1 : v;
}
/* Tapped twice in a row Shift locks on Move, and stays so after SHMOVE is closed. Shift
 * with a pad doesn't count as a tap, however fast (both tried on a Move, 2026-12). */
static int shift_rested(void) { return S.now - S.shift_at > SHIFT_REST; }
/* A pad may come before that is over, by the time between the last two. There is no hurry,
 * as nothing is heard of it: better a little later than in the way of a pad. */
static int pad_due(void)
{
    uint32_t e = S.now - S.onset, b = S.beat;
    if (!S.on) return 0;
    if (!b) return e < NO_BEAT;
    if (e >= b * 4 || e >= SLOWEST) return 0;
    return e % b + SHIFT_LEAD + SHIFT_TAIL > b - b / 5 || (e >= b && e % b < b / 5);
}
static void drum_frame(void)
{
    int k = drum_due(), v, t = here();
    if (S.qd != S.qw || S.steps || S.mods || !S.notes || S.starting) return;
    if (k >= 0) {
        if (!S.hold || (S.hold == 2 && page(k) == S.shown[t] && S.now - S.hold_at < CALM)) tap(k);
        return;
    }
    if ((k = drum_check()) >= 0 && S.unsure[t][k] >> S.voice[t] & 1) {
        if (page(k) != S.shown[t]) { if (!S.hold) show(page(k)); }
        else if (S.now - S.row_at > UNCHANGED * 2) S.unsure[t][k] &= ~(1u << S.voice[t]);        /* it doesn't tell */
        return;
    }
    /* Not while the pads are down: letting go of one for the player would end its sound. */
    if (S.hold || S.loop_down || !shift_rested() || pad_due() || (v = drum_other()) < 0 || pads_down()) return;
    if (S.on && drum_step(~(1u << NO_VOICE)) < 0 && drum_check() < 0 && S.now - S.hit_at < SLOWEST) return;      /* only the player's own choice again: no hurry */
    let_go();
    cc(CC_SHIFT, 127, GAP);
    S.q[(S.qw - 1) % QUEUE].k = 1;                       /* not a tap of Shift */
    push(0x09, 0x90, (uint8_t)(PAD_FIRST + v), S.hard[v] ? S.hard[v] : 100, SHIFT_LEAD);
    S.q[(S.qw - 1) % QUEUE].select = (uint8_t)(v + 1);
    push(0x08, 0x80, (uint8_t)(PAD_FIRST + v), 0, 0);
    cc(CC_SHIFT, 0, 0);
    S.q[(S.qw - 1) % QUEUE].k = 1;
}
static void drum_hit(int p)
{
    uint32_t *want = S.want[here()], *has = S.has[here()], b = drum_bit(p);
    if (S.del) { for (int k = 0; k < STEPS; k++) { want[k] &= ~b; has[k] &= ~b; } return; }     /* Move's own */
    if (p % 8 < 4 && p != S.voice[here()]) lamps_new(-1);
    if (S.mods == 2 && p % 8 < 4) S.voice[here()] = S.chosen[here()] = p;       /* the player's own Shift + pad */
    if (S.mods) return;
    if (p % 8 < 4) S.voice[here()] = S.chosen[here()] = p;
    for (int i = 0; i < BUTTONS; i++) if (S.steps >> i & 1 && step_at(i) >= 0) { int k = step_at(i); want[k] = has[k] ^= b; }     /* Move's own */
    if (tap_inside()) { has[tap_step()] ^= S.took ^ b; S.took = 0; }       /* with a pad added, nothing is taken off */
    if (to_inside()) has[S.hold_to] ^= b;
    if (held_inside()) has[S.hold_step] ^= b;
}
static int missing(int k) { return drum() && S.want[here()][k] & ~S.has[here()][k]; }      /* waits for a drum to be written */
static int marked(int k)  { return drum() ? S.want[here()][k] != 0 : S.mark[here()][k]; }
static int bits(int p, int (*is)(int))                   /* of the steps on a page */
{
    int m = 0;
    for (int i = 0; i < count(p) && first(p) + i < STEPS; i++) if (is(first(p) + i)) m |= 1 << i;
    return m;
}

/* ---------- notes left sounding ---------- */
/* Schwung's sound modules play the notes that Move sends out for its tracks. If a step is
 * changed while it sounds, the end of its note can go missing there, and the module
 * holds it for good. So keep count of what Move's sequencer has started, and send the
 * module the end of a note that can't be meant to sound any more: Move has stopped, or
 * the note is older than the longest clip. Notes under a finger, on a pad or on a
 * keyboard, are left alone. */
static int in_beats(double *b) { return host && host->get_beat_position && (*b = host->get_beat_position()) >= 0; }

static void sound_end(int i) { S.sound[i] = S.sound[--S.sounds]; }
static void sound(int ch, int n, int on)                 /* a note Move sends out */
{
    int i = 0;
    uint32_t pads = 0;
    while (i < S.sounds && (S.sound[i].ch != ch || S.sound[i].n != n)) i++;
    if (i < S.sounds) { pads = S.sound[i].pads; sound_end(i); }      /* the same note again */
    for (int p = 0; p < PADS; p++) if (S.down[p] && S.now - S.pad_hit[p] <= FINGER) pads |= 1u << p;
    if (!on || (S.playing != 1 && !pads) || S.sounds >= SOUNDING || (S.outside[n >> 5] >> (n & 31) & 1)) return;
    i = S.sounds++;
    S.sound[i].ch = (uint8_t)ch; S.sound[i].n = (uint8_t)n;
    S.sound[i].at = S.sound[i].free_at = S.now;
    S.sound[i].pads = pads;
    if (!in_beats(&S.sound[i].beat)) S.sound[i].beat = 0;
}
static void sound_let_go(int p)
{
    for (int i = 0; i < S.sounds; i++)
        if (S.sound[i].pads >> p & 1) { S.sound[i].pads &= ~(1u << p); S.sound[i].free_at = S.now; }
}

static void sound_frame(void)
{
    double beat;
    int timed = S.playing == 1 && S.loop && in_beats(&beat);
    for (int i = S.sounds - 1; i >= 0; i--) {
        if (S.sound[i].pads || S.now - S.sound[i].free_at <= LET_GO || S.now - S.stopped_at <= LET_GO) continue;
        if (S.playing == 1 && (int32_t)(S.stopped_at - S.sound[i].at) < 0 &&
            !(timed && beat - S.sound[i].beat > S.loop + 0.5)) continue;
        uint8_t off[4] = { 0x08, (uint8_t)(0x80 | S.sound[i].ch), S.sound[i].n, 0 };
        if (host->midi_send_internal) host->midi_send_internal(off, 4);
        sound_end(i);
    }
}

/* ---------- writing ---------- */
static int sounding(void)     /* pads Move believes are held */
{
    int n = 0;
    for (int i = 0; i < PADS; i++) n += S.down[i] && !S.cut[i];
    return n;
}

static int whole(uint32_t pads)                          /* exactly these are held on Move */
{
    for (int i = 0; i < PADS; i++) if ((pads >> i & 1) != (S.down[i] && !S.cut[i])) return 0;
    return 1;
}

static void press_act(void)
{
    if (S.act_sent) return;
    S.act_sent = 1;
    S.starting = 0;
    if (drum() || S.given) {}                            /* see drum_frame() */
    else if (S.mark[here()][S.act]) {                    /* it has notes: replace them */
        S.fix = 1; S.fix_step = S.act; S.fix_pads = S.pads; S.fix_again = 0; S.fix_at = S.now;
    } else tap(S.act);
    S.given = 0;
    S.wrote = S.fresh[here()] = 1;
    if (S.act >= S.past[here()]) S.past[here()] = S.act + 1;
    S.wrote_at = S.now;
    S.empty = 0;
    S.mark[here()][S.act] = 1;
}
/* One more pad for the step that is being written. */
static void join(int p)
{
    S.pads |= 1u << p;
    if (drum()) { S.want[here()][S.act] |= drum_bit(p); return; }
    if (!S.act_sent) return;                             /* the press will take it along */
    S.fix_pads = S.pads;
    if (S.fix == 1) { S.fix_at = S.now + REST; return; }
    if (S.fix == 2) { if (tap_inside()) S.fix_again = 1; return; }
    if (S.fix == 3 || !tap_done()) return;               /* same, or added by Move: the step is down */
    S.fix = 1; S.fix_step = S.act; S.fix_again = 0;
    S.fix_at = S.hit_at + REST;
}
static void fix_frame(void)
{
    if (!S.fix || S.qr != S.qw) return;
    if (S.fix == 1 || S.fix == 3) {
        /* Move writes the pads being held, or if there are none the ones played last. */
        if ((int32_t)(S.now - S.fix_at) < 0 || S.steps || S.mods) return;
        if (!whole(S.fix_pads) && pads_down()) return;
        tap(S.fix_step);
        if (S.healing && S.lost[here()][S.fix_step] == 2) S.lost[here()][S.fix_step] = 0;      /* the light will tell */
        S.fix++;
    } else if (tap_done()) {
        S.fix = S.fix == 4 ? 0 : S.fix_again ? 1 : 3;
        if (!S.fix && S.healing) {                       /* it got all pads just played: off with the others */
            if (S.act != S.fix_step) S.stray[here()][S.fix_step] = S.pads & ~S.want[here()][S.fix_step];
            S.healing = 0; S.lost[here()][S.fix_step] = 0;
        }
        S.fix_again = 0;
    }
}
static void finish_act(void)
{
    if (S.act < 0) return;
    press_act();
    S.maybe = S.roll = -1; S.split = 0;
    if (!drum()) S.want[here()][S.act] = S.pads;
    S.cursor = S.act + 1 + S.tie;
    S.act = -1;
}

/* ---------- making the clip beforehand ---------- */
/* 0 = not now, 1 = now, 2 = now, and nothing played can still be ringing */
static int prep_ready(void)
{
    if (S.prep || S.extra || S.fix || S.hold || drum_due() >= 0 || drum_other() >= 0 || S.act >= 0 || S.playing != 0 || !S.notes || S.mods || S.steps ||
        S.qr != S.qw || pads_down() || (int32_t)(S.now - S.prep_ok_at) < 0 ||
        (S.wrote && S.now - S.wrote_at < MS(300))) return 0;
    return S.now - S.pad_at > RINGING ? 2 : 1;
}
/* A step press writes the last pad played; if there was none, press one softly. */
static void prep_tap(int with_pad)
{
    if (with_pad && S.last_pad < 0) S.last_pad = 0;
    S.prep_pad = with_pad || !(S.pads & (S.pads - 1)) ? S.last_pad : -1;
    if (with_pad) push(0x09, 0x90, (uint8_t)(PAD_FIRST + S.last_pad), 1, GAP);
    tap(S.prep_step);
    if (with_pad) push(0x08, 0x80, (uint8_t)(PAD_FIRST + S.last_pad), 0, GAP);
    S.prep_at = S.now;
}
static void forget(int t)
{
    for (int k = 0; k < STEPS; k++) S.want[t][k] = S.has[t][k] = S.stray[t][k] = S.longer[t][k] = S.lost[t][k] = S.unsure[t][k] = S.tries[t][k] = S.mark[t][k] = S.span[t][k] = 0;
    S.length[t] = S.before[t] = S.past[t] = S.fresh[t] = S.closed[t] = S.until[t] = 0;
    S.top[t] = bar_pages();
    S.stop_page[t] = NO_STOP;
}
static void new_clip(void)                               /* nothing written yet, and nothing owed */
{
    int t = here();
    S.cursor = 0; S.known = 1;
    forget(t);
    S.seen[t] = 0;
    show_again();
    S.paused[t] = 0;
    S.owed &= ~(1 << t);
}
static void prep_start(int k)
{
    if (!prep_ready() || k <= 0 || k >= count(0)) return;
    if (!S.wrote || S.now - S.wrote_at > SETTLE) new_clip();     /* it starts at step 1 */
    S.known = 1;
    S.prep = 1;
    S.made = S.late = 0;
    S.prep_try = 0;
    S.prep_step = S.far = k;
    S.wrote = 1; S.wrote_at = S.now; S.empty = 0;
    prep_tap(S.soft && !drum());
}
static void prep_drop(void)                              /* the clip is no longer in view */
{
    if (S.prep == 1) S.watch_until = S.now + WATCH;
    S.prep = 0;
    S.extra = 0;
    S.prep_ok_at = S.now + DWELL;
}
static void prep_frame(void)
{
    if (S.prep == 1) {
        if (!tap_done()) S.prep_at = S.now;              /* fast playing holds it up */
        uint32_t waited = S.now - S.prep_at;
        /* A step press on a drum track always writes something, so there is no need to see it. */
        uint32_t wait = S.prep_try == 2 ? (S.made ? NOTE_WAIT : PREP_WAIT) : S.made || drum() ? SLOW_START : PREP_WAIT;
        if (S.playing == 1) {
            if (S.prep_try == 1) S.soft = 1;
            S.extra = !drum();
            S.prep = 2;
            S.watch_until = 0;
            stop_move();
        } else if (waited > wait) {
            if (!S.prep_try && !S.made && !drum() && !pads_down()) { S.prep_try = 1; prep_tap(1); }
            else {
                S.prep = 0;
                S.watch_until = S.now + LATE;            /* in case it does start */
                S.ran_at = S.now;
                if (S.prep_try == 2 || S.made || drum()) S.extra = !drum();       /* there is a clip, so there is a note */
                else {                                   /* no luck: leave it to pad_down() */
                    S.empty = 1; S.wrote = 0; S.late = 1;
                    S.prep_ok_at = S.now + MS(5000);
                }
            }
        }
    } else if (S.prep && S.playing == 0) { S.prep = 0; S.prep_ok_at = S.now + MS(500); }
    if (S.stop && S.qd < S.stop_end) S.stop_at = S.now;
    else if (S.stop && S.now - S.stop_at > STOP_WAIT) {
        if (S.stop == 1) { S.stop = 0; stop_move(); S.stop = 2; }
        else S.prep = 0;
    }
    if (S.taking && tap_done()) S.taking = 0;
    if (S.extra && !S.fix && S.act < 0 && !pads_down() && !S.steps && !S.mods && S.qr == S.qw && S.now - S.pad_at > QUIET) {
        S.extra = 0;
        S.taking = 1;
        S.mark[here()][S.prep_step] = 0;
        tap(S.prep_step);
    }
}

static int stopped(void) { return S.playing == 0; }

static void begin(int p)                                 /* start writing the next step */
{
    if (full()) return;
    if (S.fix) {                                         /* no time left for the step before */
        if (S.healing) S.healing = 0;
        else if (S.fix == 2 || S.fix == 3) {
            S.cursor = S.fix_step;
            if (!S.touched) S.mark[here()][S.fix_step] = 0;       /* it's empty now */
        }
        S.fix = 0;
    }
    S.act = S.cursor;
    S.pads = 1u << p;
    S.act_sent = S.tie = 0;
    S.maybe = S.roll = -1; S.split = 0;
    S.longer[here()][S.act] = S.span[here()][S.act] = 0; S.stray[here()][S.act] = 0;
    S.lost[here()][S.act] = S.tries[here()][S.act] = 0;
    if (!drum()) S.unsure[here()][S.act] = 0;
    if (drum()) S.want[here()][S.act] |= drum_bit(p);
    if (stopped() && S.now + WATCH > S.watch_until) S.watch_until = S.now + WATCH;
    if (stopped() && S.empty && S.act < S.bar / 4 && !S.prep && !S.extra) {
        /* Only when the clip couldn't be made beforehand, for the first beat (the stop comes before the second): made with this note on the
         * far step. Written on its own step right away, Move would play it again from
         * the top; once Move is past that step it stays silent. */
        S.prep = 1; S.prep_try = 2;
        S.prep_step = S.far;
        S.prep_pad = p;
        S.made = S.late = 0;
        S.empty = 0; S.known = 1;
        tap(S.prep_step);
        S.prep_at = S.now;
    }
    S.starting = S.prep == 1;                            /* Move is about to start: wait for that */
}
/* Move put this pad on step k as well: it has to come off again. */
static void spill(int k, int p)
{
    uint32_t *stray = &S.stray[here()][k];
    if ((k == S.act ? S.pads : S.want[here()][k]) >> p & 1 && !(*stray >> p & 1)) S.lost[here()][k] = 1;      /* or was on it */
    else *stray ^= 1u << p;
}
/* The pad in doubt was the next step, and the one after it the step after that. */
static void next_pad(int p, uint32_t gap);
static void split(void)
{
    int q = S.maybe, l = S.roll;
    if (S.maybe_inside) spill(S.act, q);
    finish_act();
    S.run = 1; S.lead = S.maybe_gap;
    begin(q);
    if (l >= 0) {
        if (S.act >= 0 && S.down[l] && !S.cut[l]) spill(S.act, l);       /* Move hears it with q, too */
        next_pad(l, S.roll_gap);
    }
}
/* They were a chord. */
static void together(void)
{
    int q = S.maybe, l = S.roll;
    S.maybe = S.roll = -1; S.split = 0;
    if (q >= 0) join(q);
    if (l >= 0) join(l);
}

/* ---------- longer notes ---------- */
/* As by hand: hold a step and press a later one. Move takes that only once the first
 * has been down for a while (0.35 s works, a short press gives two notes). Until
 * then it adds any pad that is hit to the held step, so this waits for a pause. If a
 * pad does come in between, it sounds as always, the step is let go, the pad goes to
 * its own step, and what Move did to the held one is put right afterwards. */
static void hold_hit(int p)                              /* a pad while a step is held, or about to be */
{
    if (!S.hold) return;
    if (held_inside()) {
        if (!drum()) {
            int same = S.hold_track == here();
            if (!same && S.act < 0 && S.cursor == S.hold_step && !S.mark[here()][S.cursor]) S.given = 1;
            else spill(S.hold_step, p);
            if (to_inside()) spill(S.hold_to, p);
        }
        if (S.hold < 3) hold_end();
    } else if (S.hold == 1 && S.qr < S.hold_on) { S.qw = S.hold_on - 1; S.hold = 0; }    /* not sent yet */
    else if (S.hold == 1) S.hold = 2;
}

static int stray_step(int *k)
{
    for (*k = 0; *k < STEPS; ++*k) if (S.stray[here()][*k]) return 1;
    return 0;
}
static int longer_due(void)                              /* a step to be held, or -1 */
{
    int t = here();
    for (int k = 0; k < STEPS; k++)
        if (S.longer[t][k] && !S.lost[t][k] &&
            (!drum() || S.has[t][k] >> S.voice[t] & 1)) return k;        /* another drum: holding the step would write it */
    return -1;
}

static void longer_frame(void)
{
    int t = here(), k;
    if (S.hold) {
        if (S.qd < S.hold_on) { S.hold_at = S.now; return; }
        uint32_t held = S.now - S.hold_at;
        if (S.hold == 1) {
            int to = S.hold_step + S.longer[t][S.hold_step] - 1;
            if (S.hold_track != t || S.mods || S.steps || !S.notes || to <= S.hold_step) S.hold = 2;
            else if (held >= HELD && S.qr == S.qw) {
                S.longer[t][S.hold_step] = 0;
                step(to, 1, GAP); S.hold_to = to; S.to_on = S.qw;
                step(to, 0, HOLD_MIN); S.to_off = S.qw;
                hold_end();
            }
        }
        /* let go at once it would count as a tap, unless something was done with it */
        if (S.hold == 2 && (held >= NO_TAP || S.hold_edit || (S.tap_on > S.hold_on && tap_done()))) hold_end();
        if (S.hold == 3 && S.qd >= S.hold_off) S.hold = 0;
        return;
    }
    if (S.qd != S.qw || S.steps || S.mods || !S.notes || S.prep || S.extra || S.fix || S.starting || S.maybe >= 0 ||
        (S.act >= 0 && !S.act_sent) || drum_due() >= 0 || drum_other() >= 0) return;
    if (S.act < 0 && !pads_down() && !stray_step(&k))
        for (k = 0; k < STEPS; k++) {
            uint32_t want = S.want[t][k];
            if (!S.lost[t][k] || !want || want & ~S.pads) continue;
            S.fix = want & (want - 1) && S.lost[t][k] == 1 ? 1 : 3;           /* its pads were just played: Move writes them again */
            S.fix_step = k; S.fix_pads = S.pads; S.fix_again = 0; S.fix_at = S.now;
            S.healing = 1;
            return;
        }
    if (stray_step(&k) && !pads_down() && S.now - S.pad_at > SOFT_CALM) {
        show(page(k));
        S.hold_step = k;                                 /* pads pressed with the step held: off again */
        step(k, 1, GAP); S.hold_on = S.qw;
        for (int p = 0; p < PADS; p++) if (S.stray[t][k] >> p & 1) {
            push(0x09, 0x90, (uint8_t)(PAD_FIRST + p), 1, GAP);
            push(0x08, 0x80, (uint8_t)(PAD_FIRST + p), 0, GAP);
        }
        S.stray[t][k] = S.pads = 0;
        S.hold_track = t;
        hold_end();
        return;
    }
    if (S.on && (S.now - S.pad_at < CALM || S.now - S.arrow_at < CALM)) return;
    k = longer_due();
    if (k < 0) return;
    show(page(k));
    step(k, 1, GAP);
    S.hold = 1; S.hold_step = k; S.hold_track = t; S.hold_on = S.qw; S.hold_at = S.now; S.hold_edit = 0;
}
static void pad_down(int p)
{
    S.menu = 0;
    if (S.act < 0 && S.cursor < end()) lights_wait(button(S.cursor));
    uint32_t gap = S.now - S.hit_at;
    if (drum()) drum_hit(p);
    if (gap > DRUMS) { if (S.now - S.onset < SLOWEST) S.beat = S.now - S.onset; S.onset = S.now; }
    hold_hit(p);
    S.pad_at = S.hit_at = S.pad_hit[p] = S.now;
    S.tapped = -1;
    S.edited |= S.steps;
    if (S.taking && tap_inside()) { S.taking = 0; S.extra = p != S.prep_pad; }     /* Move added the pad, or took it out */
    S.last_pad = p;
    if (S.split || S.roll >= 0 || (S.maybe >= 0 && S.maybe_gap > CLOSE && gap > LAST && gap < S.maybe_gap * 2)) split();
    S.touched = tap_inside();
    int behind = S.act >= 0 && !drum() && !S.steps && !S.mods && !S.fix && !S.prep && (!S.act_sent || S.qd < S.tap_on);
    if (S.act >= 0 && !S.steps && !S.mods) {
        int held = whole(S.pads | (S.maybe >= 0 ? 1u << S.maybe : 0));
        int early = !S.act_sent || S.qd < S.tap_on;      /* the step isn't down yet: Move takes both */
        uint32_t close = S.run ? (S.lead < CLOSE * 2 ? S.lead / 2 : CLOSE) : CHORD;
        if (close < JOIN) close = JOIN;
        if (!S.run && S.pads & (S.pads - 1)) close = LAST;
        if (drum() && close > DRUMS) close = DRUMS;
        int chord = (early && gap <= close) || (held && (gap <= JOIN ||
                    (gap <= close && !S.run && (S.maybe >= 0 || (S.pads & (S.pads - 1))))));
        if (chord || (held && gap <= close)) {
            S.down[p] = 1; S.cut[p] = 0;
            if (S.maybe >= 0 && gap > CLOSE && S.maybe_gap + gap > SPAN) {       /* slow for a chord: the first finger to go tells */
                S.roll = p; S.roll_gap = gap;
                S.maybe_until = S.now + gap * 2;
            } else if (chord || drum()) {                /* drums: no time for doubt, it is selected now */
                together();
                join(p);
            } else {
                S.maybe = p; S.maybe_inside = S.touched && !S.fix;
                S.maybe_gap = gap;
                S.maybe_until = S.now + (gap * 2 > TOGETHER ? gap * 2 : TOGETHER);
            }
            return;
        }
    }
    if (S.touched && !drum() && !S.steps && S.fix != 2 && tap_step() == (S.fix ? S.fix_step : S.act)) spill(tap_step(), p);
    else if (behind) spill(S.act, p);                 /* that step is still to be pressed */
    next_pad(p, gap);
}
static void next_pad(int p, uint32_t gap)
{
    finish_act();
    S.run = gap <= RUN; S.lead = gap;
    int writes = S.on && S.now - S.ui_at < ALIVE && S.notes && !S.mods && !S.steps && !full() && !S.paused[here()];
    if (writes)                                          /* still held, but not this step's */
        for (int i = 0; i < PADS; i++)
            if (S.down[i] && !S.cut[i] && i != p) {
                S.cut[i] = 1;
                if (drum()) continue;                    /* only the selected one counts there */
                sound_let_go(i);
                push(0x08, 0x80, (uint8_t)(PAD_FIRST + i), 0, 0);
            }
    S.down[p] = 1; S.cut[p] = 0;
    if (writes) begin(p);
}

static void pad_up(int p)
{
    S.down[p] = S.cut[p] = 0;
    S.pad_at = S.now;
    sound_let_go(p);
    if (S.roll >= 0 || (S.maybe == p && S.maybe_gap > CLOSE)) { if (!S.split) { S.split = 1; S.split_at = S.now + STAB; } }      /* fingers of a chord go at once */
    else if (S.maybe == p) together();      /* only chords let go in that order */
    else if (S.maybe >= 0 && !S.split) {                 /* a run, unless the other one goes at once too */
        if (S.run || S.maybe_gap > CLOSE) split();
        else { S.split = 1; S.split_at = S.now + STAB; }
    }
    if (S.act >= 0 && !S.starting && !sounding()) finish_act();
}

static void go_on(int k)  { S.cursor = reach(k); S.fresh[here()] = 1; }

static void step_button(int b, int on)                   /* Move has it already */
{
    int k = step_at(b);
    int read = S.lamp[b].read;
    lights_wait(b);
    lamps_new(b);
    if (k < 0) return;
    uint16_t bit = (uint16_t)(1u << b);
    uint8_t *mark = &S.mark[here()][k];
    int ours = S.on && !S.paused[here()] && S.notes && !S.mods && S.act < 0;
    uint32_t *want = &S.want[here()][k], *has = &S.has[here()][k], v = 1u << S.voice[here()];
    if (on && S.loop_down) S.loop_step = 1;
    if (on && S.shifted) return;                         /* a shortcut to Move, just like with the player's Shift */
    if (on) {
        int later = (S.steps & (bit - 1)) != 0;          /* an earlier one is held: that makes its note longer */
        if (!S.mods) { S.longer[here()][k] = 0; S.stray[here()][k] = 0; S.lost[here()][k] = 0; }
        if (S.mods) S.shortcut = 1;
        if (S.mods & 2) S.menu = 1;                     /* with Shift */
        S.unsure[here()][k] = 0;
        S.tapped_read = read;
        S.tapped = S.steps || S.mods ? -1 : k;
        if (held_inside() && !S.mods) {                  /* SHMOVE was holding one */
            if (S.now - S.hold_at >= LONGER && k > S.hold_step) { later = 1; S.tapped = -1; S.longer[here()][S.hold_step] = 0; }
            if (S.hold == 1) S.hold = 2;
        }
        if (S.hold && S.hold < 3 && k == S.hold_step) {  /* this very one: the player lets go of it */
            if (S.qr < S.hold_on) S.qw = S.hold_on - 1;
            S.hold = 0;
        }
        S.tapped_at = S.now;
        S.steps |= bit;
        S.edited &= (uint16_t)~bit;
        if (k == S.prep_step) S.extra = 0;               /* the player's own now */
        if (S.fix_step == k) S.fix = 0;
        if (ours) go_on(k + later);
        return;
    }
    if (!(S.steps & bit)) return;
    S.steps &= (uint16_t)~bit;
    if (!S.steps) S.row_at = S.now;
    int known = S.known || S.tapped_read == 1;           /* its light told that it was empty */
    if (S.edited & bit) *mark = 1;                  /* held, and pads were added */
    else if (S.tapped == k && S.now - S.tapped_at < TAPPED) {
        if (drum()) {                                    /* the selected drum's note, on or off */
            if (*has & v || !known) { *want = *has &= ~v; return; }
            *want = *has |= v;
        } else if (*mark || !known) { *mark = 0; return; }        /* turned off */
        *mark = 1;                                       /* Move put the last pad there */
    } else return;
    if (bar_after(k) > S.top[here()]) S.top[here()] = bar_after(k);
    if (ours) go_on(k + 1);
}

static void arrow(int n, int on)                         /* on: 2 = with Shift, by a page */
{
    int i = n == CC_RIGHT, k = S.cursor, p = page(k);
    if (S.arrow_passed[i] || (on && (S.steps || !S.notes || (S.mods && on < 2)))) {
        S.arrow_passed[i] = on;                          /* nudge or scroll: Move's own */
        cc(n, on ? 127 : 0, GAP);
        return;
    }
    if (!on) return;
    S.arrow_at = S.now;
    if (S.paused[here()]) {                              /* he moves in the loop; writing will go on there */
        int t = here(), len = S.until[t] ? S.until[t] : S.length[t];
        if (S.loop_down || !len) return;
        if (len > end()) len = end();
        /* At the end he is seen on the last step, but writing would go on after it: these are one place. */
        if (k >= len) k = len;
        p = page(k == len ? k - 1 : k);
        if (on == 2) k = i ? first(p + 1) : (k == len ? k - 1 : k) > first(p) ? first(p) : first(p ? p - 1 : 0);
        else k += i ? 1 : k == len ? -2 : -1;
        if (k < 0) return;
        if (k >= len - 1) k = len;
        S.cursor = k;
        S.fresh[t] = 1;
        p = page(k == len ? k - 1 : k);
        if (p <= S.top[t] && !(p && no_clip())) show(p);
        return;
    }
    if (S.act < 0) {
        if (on == 2) k = i ? first(p + 1) : k > first(p) ? first(p) : first(p ? p - 1 : 0);
        else k += i ? 1 : -1;
        if (k < 0 || (i && full()) || (page(k) && no_clip())) return;
        S.cursor = i ? reach(k) : k;
        S.fresh[here()] = 1;
        return;
    }
    if (!i || on == 2 || reach(S.act + S.tie + 1) <= S.act + S.tie) return;
    together();                                          /* tie */
    S.tie++;
    S.span[here()][S.act] = (uint16_t)(S.tie + 1);
    if (page(S.act + S.tie) == page(S.act)) S.longer[here()][S.act] = (uint8_t)(S.tie + 1);        /* as far as the buttons go */
    if (!drum()) S.want[here()][S.act] = S.pads;
}

/* The page with the next step on it: turned to as soon as the one before is full. Until a
 * note is written there Move only shows the new bar, and the loop stays as it is. */
static int last_page(void) { return page(S.cursor ? S.cursor - 1 : 0); }
static int home_page(void)
{
    if (S.act >= 0) return page(S.act);
    if (S.paused[here()]) return S.shown[here()];        /* the one being looked at */
    return full() ? last_page() : page(S.cursor);
}
static void page_frame(void)
{
    int k = longer_due();
    if (!S.on || !S.notes || S.mods || S.steps || S.paused[here()] || S.act >= 0 || S.fix || S.hold || S.prep || S.extra || S.starting || S.qd != S.qw) return;
    if (k >= 0 && page(k) == S.shown[here()] && S.now - S.arrow_at > CALM) return;       /* more to do here */
    if (S.now - S.hit_at < CALM && (k = drum_step(~(1u << NO_VOICE))) >= 0 && page(k) == S.shown[here()]) return;
    if (drum_check() >= 0 || (home_page() && no_clip())) return;
    show(home_page());
}
/* Move shows another page than was counted. */
static void page_is(int t, int p)
{
    int mine = t == here(), *cursor = mine ? &S.cursor : &S.place[t].cursor;
    if (p == S.seen[t] || (mine && (S.qd != S.qw || (S.act >= 0 && !S.act_sent)))) return;
    if (S.on && p < S.seen[t] && S.now - S.turned_at < TURNED) {       /* it wouldn't turn: no more bars */
        S.stop_page[t] = p;
        *cursor = first(p) + count(p);
    } else if (page(*cursor) != p && !S.paused[t] && !(mine && (S.act >= 0 || S.now - S.pad_at < CALM))) *cursor = first(p);
    S.shown[t] = S.seen[t] = p;
    if (mine) lamps_new(-1);
}
static void new_grid(int bar, int triplet)
{
    if (bar < 1 || bar > 1024 || (bar == S.bar && triplet == S.triplet)) return;
    finish_act();
    S.bar = bar; S.triplet = triplet;
    S.fix = S.healing = 0;
    for (int t = 0; t < 4; t++) {                        /* other steps now: what is on them isn't known */
        int mine = t == here(), any = 0;
        for (int k = 0; k < STEPS; k++) any |= S.mark[t][k] || S.want[t][k];
        if (any) { if (mine) S.known = 0; else S.place[t].known = 0; }
        forget(t);
        S.shown[t] = S.seen[t] = S.place[t].cursor = 0;
    }
    S.cursor = 0;
    show_again();
    lamps_new(-1);
}

/* ---------- closing the loop ---------- */
/* A tap of Loop: writing pauses, and the loop is to end where the little guy stands. Nothing
 * is lost by that: Move keeps the notes after the end. Another tap: writing goes on at once.
 * The steps between the end of a loop and the end of its bar aren't part of the clip, so the
 * bar is made whole once a note is written past the end: never before, and never more, or there
 * would be empty steps. */
static int stands_at(void)                               /* back at the start: the end of the last note then */
{
    int t = here(), last = S.cursor;
    if (last) return last;
    if (was_there(0)) return 0;                          /* there may be more than is known */
    for (int k = 0; k < STEPS; k++) if (marked(k) && k + (S.span[t][k] ? S.span[t][k] : 1) > last) last = k + (S.span[t][k] ? S.span[t][k] : 1);
    return last < end() ? last : end();
}
static void ends_at(int t, int k)
{
    if (S.until[t] == k) return;
    S.until[t] = k;
    S.until_at = S.now;
    S.turns = 0;                                         /* what the last clicks did may still be to come */
}
static void pause_writing(int on)
{
    int t = here();
    if (on == S.paused[t]) return;
    finish_act();
    S.paused[t] = on;
    S.past[t] = 0;
    if (on) {
        ends_at(t, S.fresh[t] ? stands_at() : S.closed[t]);
        show(last_page());
    } else {
        S.closed[t] = S.until[t] ? S.until[t] : S.length[t];
        ends_at(t, 0);
    }
    if (on) S.fresh[t] = 0;                              /* he may have been moved since */
}
static void loop_key(int on)                             /* 2 = let go again soon */
{
    int down = on == 1;
    if (down == S.loop_down) return;
    S.loop_down = down;
    if (down) { S.loop_used = 0; S.loop_step = S.now - S.tapped_at < MS(300); }
    cc(CC_LOOP, down ? 127 : 0, down || S.loop_used ? GAP : NO_LOOP_TAP);
    if (on == 2 && !S.loop_used && !S.loop_step) pause_writing(!S.paused[here()]);       /* nothing was done with it: a slow tap */
}
/* The length is set as by hand: with Loop held a click of the wheel is a bar, with Shift a step.
 * Loop has to be down for a while first, or Move doesn't take the clicks at all. Move knows of Shift only a while after it goes down (as with drums), so clicks that come
 * sooner are bars. Shift is down for as short as possible, as pads can be silent meanwhile. Then it is looked at what came of it, and put right if need be. */
static void wheel(int n, int gap)                       /* n clicks in one message: Move takes only one or two of many that come at once */
{
    int one = n < 0 ? -1 : 1;
    if (!S.singly) { cc(CC_WHEEL, n & 127, gap); return; }
    for (int i = 0; i != n; i += one) cc(CC_WHEEL, one & 127, i ? WHEEL_EACH : gap);
}
static void turn(int bars, int n)                        /* so many bars shorter (the steps follow then: see turning()), or n steps */
{
    S.turned = bars ? -bars * S.bar : n;
    cc(CC_LOOP, 127, GAP);
    if (bars) wheel(-bars, WHEEL_HELD);
    else {
        cc(CC_SHIFT, 127, WHEEL_HELD - SHIFT_LEAD);
        wheel(n, S.shift_lead);
    }
    S.turning = bars ? 1 : 2;
}
/* Loop and Shift stay down until Move shows the right length, as a hand would do it: if fewer clicks
 * were taken than sent, the rest follows. A pad ends it, as it could be silent: the rest comes later. */
static int turning(int t, int len)
{
    int left = S.until[t] - len, moved = len - S.was, alive = S.on && S.now - S.ui_at < ALIVE;
    int pad = (int32_t)(S.pad_at - S.wheel_at) > 0 && S.wheel_sent;
    int over = !alive || !S.until[t] || t != S.turn_track || S.switching || S.mods || S.steps || S.loop_down || !S.notes;
    uint32_t news = (int32_t)(S.length_at - S.wheel_at) > 0 ? S.length_at : S.wheel_at;
    if (!pad && !(over && S.wheel_sent)) {
        if (S.qd != S.qw) return 1;                      /* still on their way */
        if (!over && left) {
            int bars = -left / S.bar, less = !moved || (moved * S.turned > 0 && moved / S.turned == 0);
            if (S.now - news < (moved == S.turned ? WHEEL_TAIL : moved ? WHEEL_NEWS : WHEEL_SEEN)) return 1;
            if (S.turning == 1 && moved == S.turned) {   /* that were the bars: now the steps */
                S.turning = 2;
                S.was = len;
                S.turned = left;
                cc(CC_SHIFT, 127, GAP);
                wheel(left, S.shift_lead);
                return 1;
            }
            if (less && S.again < (moved ? 6 : 2) && (S.turning == 1 ? bars > 0 : left < S.bar && -left < S.bar)) {
                S.singly = 1;                            /* a message was one click, or none */
                S.again++;
                S.was = len;
                S.turned = S.turning == 1 ? -bars * S.bar : left;
                wheel(S.turning == 1 ? -bars : left, GAP);
                return 1;
            }
            if (!moved && S.again) S.turns = 9;          /* the wheel does nothing */
        }
        if (S.now - S.wheel_at < WHEEL_TAIL) return 1;
    } else while (S.qr != S.qw && (S.q[S.qr % QUEUE].p[2] == CC_WHEEL || S.q[S.qr % QUEUE].p[2] == CC_SHIFT)) skip(1);
    if ((pad || over) && left) S.turned = 0;             /* not all of it */
    let_go();
    return 1;
}
static void loop_frame(void)
{
    int t = here(), len = S.length[t];
    if (S.turning && turning(t, len)) return;
    if (!S.on) { S.until[t] = 0; return; }
    if (!len || S.track < 0 || S.switching) return;
    if (S.act >= 0 && S.act + S.tie >= S.past[t]) S.past[t] = S.act + S.tie + 1;
    if (!S.paused[t] && len % S.bar && S.past[t] > len) ends_at(t, (len / S.bar + 1) * S.bar);
    if (S.qd != S.qw || S.qr != S.qw || S.loop_down || S.mods || S.steps || !S.notes) return;
    int left = S.until[t] - len, seen = (int32_t)(S.length_at - S.turn_at) > 0;
    if (!S.until[t]) return;
    if (S.turned) {                                      /* what did that do? */
        int off = len - S.was - S.turned;
        if (S.now - (seen ? S.length_at : S.turn_at) < (off ? WHEEL_SEEN : WHEEL_SURE)) return;
        if (!seen && S.turns > 1) S.turns = 9;           /* the wheel does nothing */
        if (left && off && S.turns) {                    /* it isn't what was expected */
            int moved = len - S.was, less = moved * S.turned > 0 && (moved < 0 ? -moved : moved) < (S.turned < 0 ? -S.turned : S.turned);
            S.careful = !less && S.shift_lead > SHIFT_LEAD;
            if (less) S.singly = 1;                      /* a message was one click */
            else if (moved) S.shift_lead = SHIFT_LEAD * 3;       /* they were bars: Move learned of Shift too late */
        } else if (!off) S.careful = 0;
    }
    if (!left || S.turns > 6) {
        S.inexact = left != 0 && S.paused[t];
        S.until[t] = S.turned = 0;
        return;
    }
    if (left > 0 && S.paused[t] && !S.turned && S.now - S.wrote_at < WHEEL_SEEN) return;      /* a bar that was just added isn't seen yet */
    if (S.act >= 0 || S.fix || S.maybe >= 0 || S.hold || S.prep || S.extra || S.starting || !shift_rested()) return;
    int moved = len - S.was, n = left, clicks = (left < 0 ? -left : left) % S.bar;
    uint32_t wait = S.now - S.until_at, room = WHEEL_SOON + SHIFT_LEAD + SHIFT_TAIL + (uint32_t)(S.singly ? clicks * WHEEL_EACH : WHEEL_TAIL);
    if (pads_down() || S.now - S.pad_at < (wait < WHEEL_WAIT || (S.beat < room && wait < WHEEL_LAST) ? WHEEL_CALM : WHEEL_SOON)) return;
    if (!S.paused[t] && S.now - S.pad_at < WHEEL_REST) return;        /* no hurry: the notes come first */
    if (S.turns > 2 && S.turned && moved / S.turned > 1) n = left / (moved / S.turned);       /* a click is more than a step here */
    if (!n) { S.turns = 9; return; }                     /* as near as it gets */
    if (S.careful && n > 1) n = 1;                       /* first see that this is a step: many bars would be a long silence */
    int bars = S.careful || len % S.bar || n > 0 ? 0 : -n / S.bar;
    if (bars > len / S.bar - 1) bars = len / S.bar - 1;
    if (bars > 0) n += bars * S.bar; else bars = 0;
    S.was = len;
    S.turns++;
    S.again = S.wheel_sent = 0;
    S.turn_track = t;
    S.wheel_at = S.now;
    turn(bars, n > CLICKS ? CLICKS : n < -CLICKS ? -CLICKS : n);
    S.turn_at = S.now;
}

/* ---------- the light ---------- */
/* The button of the step that is next goes round the colours. All lights are Move's, so
 * what Move wants a button to show has to be put back when it moves on. That is seen in
 * what Schwung keeps of the lights (host/surface_live_shm.h, for its web page): a change
 * that isn't ours is Move's. ui.js sends what light() asks for; what gets lost is asked for
 * again, as it isn't seen there. Without that memory there is no light.
 * Should Move change a light in the very frame that ours goes out, its change is lost. So
 * a button is left alone while Move may be about to: see lights_wait(). */
#define LIVE_SIZE  4096
#define LIVE_NOTE  24                                    /* value and channel of each note's light, 128 each... */
#define LIVE_RGB   (24 + 512)                            /* ...and r, g, b, 1 = that was the last thing it was told */
#define PLAYHEAD   126                                   /* where Move plays: no step looks like that for long */
static const uint8_t *live;
static const uint8_t RAINBOW[] = { 1, 2, 3, 7, 9, 11, 15, 16, 17, 20, 21, 23 };       /* in Move's palette */

static void light_open(void)
{
#ifdef SURFACE
    live = SURFACE;
#else
    if (live) return;
    struct stat st;
    int f = open("/dev/shm/schwung-surface-live", O_RDONLY | O_CLOEXEC);
    if (f < 0) return;
    if (!fstat(f, &st) && st.st_size >= LIVE_RGB + 512) {
        void *m = mmap(0, LIVE_SIZE, PROT_READ, MAP_SHARED, f, 0);
        if (m != MAP_FAILED) live = m;
    }
    close(f);
#endif
    static const char magic[8] = "SURFLV1";
    for (int i = 0; live && i < 8; i++) if (live[i] != magic[i]) live = 0;
    if (live && live[8] != 1) live = 0;                  /* its version */
}
static int light_on(void)                                /* the button to light, or -1 */
{
    int k = S.act >= 0 ? S.act + S.tie + 1 : S.cursor, t = here();
    if (!live || !S.on || !S.notes || S.mods || S.shifted || S.steps || S.paused[t] || S.track < 0 || k >= end() || S.prep) return -1;
    return page(k) == S.seen[t] && S.seen[t] == S.shown[t] ? button(k) : -1;
}
static int sent(int b, int v)                            /* since that light was last Move's */
{
    for (unsigned i = 0; i < sizeof RAINBOW; i++) if (RAINBOW[i] == v) return S.led[b].sent >> i & 1;
    return 0;
}
static void light_frame(void)
{
    if (!live) return;
    for (int b = 0; b < BUTTONS; b++) {
        uint8_t v = live[LIVE_NOTE + STEP_NOTE + b], ch = live[LIVE_NOTE + 128 + STEP_NOTE + b], rgb = live[LIVE_RGB + (STEP_NOTE + b) * 4 + 3];
        S.led[b].ours = S.led[b].at && !ch && !rgb && (sent(b, v) ||
                        (v == S.led[b].back && v != S.led[b].v && S.now - S.led[b].at < MS(100)));
        if (S.led[b].ours) continue;
        if (v != PLAYHEAD || !S.led[b].known) { S.led[b].v = v; S.led[b].ch = ch; }
        S.led[b].known = ch < 16 && !rgb;
        if (S.now - S.led[b].at > MS(200)) S.led[b].at = S.led[b].sent = S.led[b].lit = 0;       /* put back, or painted over: all of it is Move's again */
    }
}
static int put(char *b, int o, int v)
{
    for (int d = 10000; d > 1; d /= 10) if (v >= d) b[o++] = (char)('0' + v / d % 10);
    b[o++] = (char)('0' + v % 10); b[o++] = ' ';
    return o;
}
static int light_left(int b) { return S.led[b].lit || S.led[b].ours; }
static int light_count(void) { int n = 0; for (int b = 0; b < BUTTONS; b++) n += light_left(b); return n; }
static int light(char *buf, int o)                       /* "button channel value" for each light to be changed */
{
    int on = light_on(), n = 0;
    if (!live || (!S.lights_now && (int32_t)(S.now - S.lights_quiet) < 0)) return o;
    for (int b = 0; b < BUTTONS && n < 4; b++) {
        int lit = b == on;
        if (lit ? !S.led[b].known : !light_left(b)) continue;
        if (!S.lights_now && (int32_t)(S.now - S.led[b].quiet) < 0) continue;
        unsigned i = S.now / MS(180) % sizeof RAINBOW;
        uint8_t v = lit ? RAINBOW[i] : S.led[b].v;
        if (lit && S.led[b].ours && live[LIVE_NOTE + STEP_NOTE + b] == v) continue;
        if (lit) S.led[b].sent |= (uint16_t)(1u << i); else S.led[b].back = v;
        S.led[b].at = S.now;
        S.led[b].lit = (uint8_t)lit;
        o = put(buf, o, b);
        o = put(buf, o, lit ? 0 : S.led[b].ch);
        o = put(buf, o, v);
        n++;
    }
    return o;
}

/* ---------- steps that were there already ---------- */
/* Notes that were in the clip before SHMOVE was opened, or recorded meanwhile. Move lights
 * a step that has a note in one colour, on a drum track if that is one of the selected
 * drum. Empty steps have another, by track. So what is seen in the lights is added to what
 * is known: such a step is replaced then, and not turned off by the press.
 * Nothing waits for that. If a pad is faster than the light, the step is pressed as if it
 * was empty; should its light go out by that, it wasn't, and it is pressed once more. */
static uint32_t patience(uint32_t slowest)               /* less, once it was seen how long Move takes */
{
    uint32_t wait = slowest * 3 / 2 + MS(12);
    return slowest && wait < UNCHANGED ? wait : UNCHANGED;
}
static int painted(uint32_t since, uint32_t change, uint32_t wait)
{
    return S.now - since > wait || ((int32_t)(change - since) > 0 && S.now - change > PAINTED);
}
static void lamp_frame(void)
{
    for (int b = 0; b < BUTTONS; b++) {
        uint8_t v = S.led[b].v;                          /* Move's, also while ours is on top of it */
        if (!S.led[b].known || S.led[b].ch || v == PLAYHEAD || v == HELD_LIT) continue;
        if (!S.led[b].ours && live[LIVE_NOTE + STEP_NOTE + b] == PLAYHEAD) continue;
        if (v != S.lamp[b].was) {
            uint32_t took = S.now - S.lamp[b].press_at, row = S.now - S.row_at;
            if (took >= UNCHANGED) {                     /* not by a press, so they are being painted again */
                if ((int32_t)(S.row_change_at - S.row_at) <= 0 && row < UNCHANGED && row > S.row_paint) S.row_paint = row;
                S.row_change_at = S.now;
            } else if (S.lamp[b].alone) { S.lamp[b].alone = 0; if (took > S.paint) S.paint = took; }
            S.lamp[b].was = v; S.lamp[b].change_at = S.now;
        }
        if (!v || v == CHOICE_LIT || !painted(S.row_at, S.row_change_at, patience(S.row_paint ? S.row_paint : S.paint ? S.paint * 3 + MS(20) : 0)) ||
            !painted(S.lamp[b].press_at, S.lamp[b].change_at, patience(S.paint))) continue;
        S.lamp[b].read = v == NOTE_LIT ? 2 : 1;
    }
}
static void old_frame(void)
{
    int t = here(), idle = S.qd == S.qw;
    if (!live) return;
    lamp_frame();
    if (!S.on || !S.notes || S.mods || S.shifted || S.steps || S.menu || S.hold || S.loop_down || S.switching || S.track < 0 ||
        S.prep || S.extra || S.taking || S.starting || S.strange || S.seen[t] != S.shown[t]) return;
    uint32_t v = drum() ? 1u << S.voice[t] : 1;
    int lit = 0;
    for (int b = 0; b < BUTTONS; b++) {
        int k = step_at(b), read = S.lamp[b].read;
        if (k < 0 || !read || (!was_there(k) && !no_clip())) continue;
        uint32_t *unsure = &S.unsure[t][k], *want = &S.want[t][k], *has = &S.has[t][k];
        int mine = drum() ? (*has & *want & v) != 0 : S.mark[t][k];
        int pressed = (int32_t)(S.lamp[b].change_at - S.lamp[b].press_at) > 0;       /* that changed it */
        int late = S.now - S.lamp[b].press_at > MS(400) && S.now - S.row_at > MS(400);
        if (read == 2) {
            lit = 1;
            if (no_clip() || !idle) continue;
            if (mine && pressed && S.lamp[b].from != NOTE_LIT) S.sure = 1;
            *unsure &= ~v;
            if (!drum()) { if (!S.lost[t][k]) S.mark[t][k] = 1; }
            else if (!(*has & v)) { *has |= v; *want |= v; }
            continue;
        }
        if (!mine || !idle || (S.fix && S.fix_step == k)) continue;
        if (*unsure & v) {                               /* the press took a note off that wasn't known of */
            if (!(pressed && S.lamp[b].from == NOTE_LIT) && !(S.sure && late)) continue;
            if (++S.tries[t][k] > 3) { *unsure &= ~v; continue; }
            if (drum()) *has &= ~v;
            else {
                *unsure = 0;
                S.lost[t][k] = 2;
                if (S.act == k && S.act_sent && !S.fix) {
                    S.fix = 3; S.fix_step = k; S.fix_pads = S.pads; S.fix_again = 0; S.fix_at = S.now;
                    S.healing = 1;
                }
            }
        }
    }
    if (!no_clip() || !lit || S.sure) S.strange_at = S.now;
    else if (S.now - S.strange_at > MS(2000)) S.strange = 1;       /* there is nothing that could be lit */
}

/* ---------- once per frame ---------- */
static void read_move(void)
{
    /* Playing or not comes from the clock Move always sends inside the device:
     * Start and Stop in on_midi(), and here the state before the first of those.
     * move_info.h has it too, but only on one Move firmware (2.1.0). */
    int clock = host && host->get_beat_position && host->get_beat_position() >= 0;
    if (S.playing < 0 || !clock) S.playing = clock;
    move_info_t mi;
    if (schwung_move_info && schwung_move_info(&mi, sizeof mi) && mi.valid &&
        mi.selected_track >= 0 && mi.selected_track != S.track) {
        int to = mi.selected_track & 3;
        if (S.track >= 0) {
            finish_act();
            S.place[S.track].cursor = S.cursor; S.place[S.track].known = S.known;
            S.cursor = S.place[to].cursor; S.known = S.place[to].known;
            S.shown[S.track] = S.seen[S.track];          /* arrows still on their way turn the new track's page */
            S.fix = 0;
            if (S.wrote) S.empties &= ~(1 << S.track);
            S.wrote = 0;
            S.empty = S.empties >> to & 1;
            if (S.extra || (S.prep == 1 && S.made && !(S.drums >> S.track & 1))) S.owed |= 1 << S.track;
            prep_drop();
            S.healing = S.late = 0;
            if (S.owed >> to & 1) { S.owed &= ~(1 << to); S.extra = 1; S.prep_step = S.far; }
        }
        S.track = to;
        show_again();
        if (!S.switching) lamps_new(-1);
        S.switching = 0;
    }
}

/* Past the very start of playback? */
static int running(void) { return S.playing == 1 && host->get_beat_position() > 0; }

/* What else comes in from the hardware, in the frame that Move gets it. */
static void read_mail(void)
{
    int quiet = 1;
    if (host && host->mapped_memory) for (const uint8_t *e = host->mapped_memory + MIDI_IN, *end = e + 31 * 8; e < end; e += 8) {
        if (!e[0]) continue;
        quiet = 0;
        if (is_ours(e)) continue;
        int type = e[1] & 0xF0, n = e[2] & 127, cable = e[0] >> 4;
        if (cable == 2 && type == 0x90 && e[3]) S.outside[n >> 5] |= 1u << (n & 31);
        else if (cable == 2 && (type == 0x90 || type == 0x80)) S.outside[n >> 5] &= ~(1u << (n & 31));
        if (cable || e[1] != 0xB0) continue;
        lights_wait(-1);
        lamps_cc(n, e[3]);
        if (n == CC_SHIFT) S.shift_at = S.now;
        if (!e[3]) continue;
        if (n <= CC_TRACK1 && n > CC_TRACK1 - 4 && CC_TRACK1 - n != S.track) { S.switching = 1; S.switch_at = S.now; }
        if (n == CC_PLAY) S.play_at = S.now;
        if (n == CC_WHEEL) S.loop_used = 1;
    }
    delivered(quiet);
}

/* The loop was made shorter on Move: known at once, but only sure once nothing is being written. */
static void length_frame(void)
{
    int t = here(), len = S.length[t];
    if (len && S.now - S.wrote_at > SETTLE && S.top[t] > bar_after(len - 1)) S.top[t] = bar_after(len - 1);
}
static void frame(void)
{
    S.now++;
    read_mail();
    read_move();
    length_frame();
    if (S.starting && (running() || !S.prep)) {
        press_act();
        if (!sounding()) finish_act();
    }
    if (S.act >= 0 && !S.act_sent && !S.starting) press_act();
    if (S.split && (int32_t)(S.now - S.split_at) >= 0) split();
    if (S.maybe >= 0 && !S.split && (int32_t)(S.now - S.maybe_until) >= 0) together();
    fix_frame();
    prep_frame();
    drum_frame();
    longer_frame();
    page_frame();
    loop_frame();
    if (S.watch_until && !S.starting && !S.prep) {
        if (S.playing != 1) { S.ran_at = S.now; if (S.now > S.watch_until) S.watch_until = 0; }
        else if (S.now - S.ran_at > OWN_PLAY) {
            S.watch_until = 0;
            stop_move();
            if (S.late) { S.late = 0; S.empty = 0; S.wrote = 1; S.wrote_at = S.now; S.extra = 1; }       /* so there is a clip */
        }
    }
    if (S.loop_down && S.now - S.ui_at > ALIVE) loop_key(0);
    drain();
    sound_frame();
    light_frame();
    old_frame();
}

/* ---------- Schwung plugin interface ---------- */
static int num(const char *s)
{
    int n = 0;
    while (s && *s >= '0' && *s <= '9' && n < 1000000) n = n * 10 + (*s++ - '0');
    return n;
}
static int is(const char *a, const char *b)
{
    while (*a && *a == *b) { a++; b++; }
    return *a == *b;
}

static void reset(void)
{
    uint32_t now = S.now;
    uint8_t *b = (uint8_t *)&S;
    for (size_t i = 0; i < sizeof S; i++) ((volatile uint8_t *)b)[i] = 0;
    S.now = now + 2000;
    S.input_at = S.got_at = S.now - 100;
    S.act = -1;
    S.track = -1;
    S.playing = -1;
    S.shift_lead = SHIFT_LEAD;
    S.pad_at = S.hit_at = S.onset = S.gone_at = S.stopped_at = S.play_at = S.shift_at = S.pick_at = S.now - 1000;
    S.prep_ok_at = S.now;
    S.prep_step = S.prep_pad = S.last_pad = S.fix_step = S.maybe = S.roll = S.tapped = -1;
    S.bar = BUTTONS;
    for (int t = 0; t < 4; t++) { S.voice[t] = S.chosen[t] = NO_VOICE; forget(t); }
    S.far = BUTTONS - 1;
}

static void *create(const char *dir, const char *json) { (void)dir; (void)json; reset(); light_open(); return &S; }
static void destroy(void *i) { (void)i; }

static void on_midi(void *i, const uint8_t *m, int len, int source)
{
    (void)i;
    if (len == 1) {                                      /* Move's clock: Start, Continue, Stop */
        if (m[0] == 0xFA || m[0] == 0xFB) { S.playing = 1; stop_over(); }
        else if (m[0] == 0xFC) { S.playing = 0; S.stopped_at = S.now; stop_over(); }
        return;
    }
    if (len < 3) return;
    int type = m[0] & 0xF0, n = m[1], on = type == 0x90 && m[2] > 0;
    if (type != 0x90 && type != 0x80) return;
    if (source == MOVE_MIDI_SOURCE_EXTERNAL) sound(m[0] & 15, n & 127, on);
    if (source != MOVE_MIDI_SOURCE_INTERNAL) return;
    S.input_at = S.now;
    if (n >= PAD_FIRST && n < PAD_FIRST + PADS) {
        if (on) S.del_alone = 0;
        if (on) S.hard[n - PAD_FIRST] = m[2];
        if (on) pad_down(n - PAD_FIRST); else pad_up(n - PAD_FIRST);
    } else if (n >= STEP_NOTE && n < STEP_NOTE + BUTTONS) {
        if (on) S.del_alone = 0;
        step_button(n - STEP_NOTE, on);
    }
}

static void set_param(void *i, const char *key, const char *val)
{
    (void)i;
    int v = num(val);
    if (is(key, "on")) {                                 /* 0 = leaving */
        S.on = v;
        if (!v) {
            finish_act();
            if (page(S.cursor) >= S.top[here()]) show(last_page());      /* don't leave Move on a bar that isn't there */
            for (int a = 0; a < 2; a++) if (S.arrow_passed[a]) arrow(a ? CC_RIGHT : CC_LEFT, 0);
        }
    }
    else if (is(key, "lights")) S.lights_now = v;        /* the last chance to put them back */
    else if (is(key, "notes")) { if (v != S.notes) { prep_drop(); lamps_new(-1); } S.notes = v; }
    else if (is(key, "mods")) { if (v && !S.mods) S.shortcut = 0; if (v != S.mods) lamps_new(-1); S.mods = v; }
    else if (is(key, "left")) arrow(CC_LEFT, v);
    else if (is(key, "right")) arrow(CC_RIGHT, v);
    else if (is(key, "play")) {                          /* the player's own Play */
        S.watch_until = S.prep = S.late = 0;
        S.own_play = S.qw;                               /* ours that are still waiting are off */
        stop_over();
    }
    else if (is(key, "track")) { cc(CC_TRACK1 - (v & 3), 127, GAP); cc(CC_TRACK1 - (v & 3), 0, GAP); }
    else if (is(key, "prep")) prep_start(v);             /* the slot holds no clip: make one, using step v */
    else if (is(key, "empty")) {                         /* track * 2 + (1 = slot holds no clip) */
        if ((S.track < 0 || v / 2 == S.track) && 
            (v & 1 ? !S.wrote || S.now - S.wrote_at > SETTLE : S.now - S.gone_at > MS(150))) S.empty = v & 1;
        if (S.empty && S.wrote && v & 1 && v / 2 == S.track && S.now - S.wrote_at > SETTLE && S.act < 0 && S.qd == S.qw && !S.prep && !S.extra && !S.starting) {
            new_clip();                                  /* gone, but not by a Delete that was heard: in Session view, say */
            S.wrote = S.fix = S.healing = 0;
        }
    }
    else if (is(key, "empties")) S.empties = v;
    else if (is(key, "loop")) S.loop = v;
    else if (is(key, "drums")) S.drums = v;
    else if (is(key, "grid")) new_grid(v / 2, v & 1);    /* steps in a bar * 2 + (1 = triplets) */
    else if (is(key, "page")) page_is(v >> 10 & 3, page(v & 1023));      /* track * 1024 + the first step on it */
    else if (is(key, "length")) {                        /* track * 1024 + steps in its clip */
        int t = v >> 10 & 3, top = bar_after((v & 1023) - 1);
        if (t == here() && S.length[t] != (v & 1023)) S.length_at = S.now;
        S.length[t] = v & 1023;
        if (!S.before[t]) S.before[t] = v & 1023;
        if (v & 1023 && (top > S.top[t] || S.now - S.wrote_at > SETTLE)) S.top[t] = top;
    }
    else if (is(key, "pause")) pause_writing(v);
    else if (is(key, "loopkey")) loop_key(v);
    else if (is(key, "made")) { if (v == S.track) S.made = 1; }          /* the slot does hold a clip now */
    else if (is(key, "delete")) {
        S.del = v;
        if (v) S.del_alone = S.notes;
        else if (S.del_alone) {         /* Move deleted the clip */
            prep_drop();
            new_clip();
            S.empty = 1; S.wrote = S.fix = S.healing = 0;
            S.prep_ok_at = S.gone_at = S.now;
        }
    }
}

/* "state": next step, no clip, still busy, step held on Move (or 99), ready for prep, a pad is down,
 * playing, steps written since opening (bits), track (9 = unknown), a step was pressed with a modifier,
 * steps that miss a drum (bits), the first of those in the clip + 1, the page that is being written: its first
 * step and how many it has (the bits are about these), the first step Move shows, full, paused, the step the loop has to end before (0 = fine),
 * whether that couldn't be done, * and then the lights to be changed: see light() */
static int get_param(void *i, const char *key, char *buf, int len)
{
    (void)i;
    if (len < 64 || !is(key, "state")) return -1;
    S.ui_at = S.now;
    int k, p = home_page(), o = put(buf, 0, S.act >= 0 ? S.act + S.tie + 1 : S.cursor);
    o = put(buf, o, S.empty);
    o = put(buf, o, S.qr != S.qw || S.starting || (S.act >= 0 && !S.act_sent) || S.fix || S.maybe >= 0 || S.prep || S.extra ||
            S.hold || stray_step(&k) || (!S.on && light_count()) || (S.notes && (drum_due() >= 0 || drum_other() >= 0)) || (!S.on && longer_due() >= 0) || (S.watch_until && S.now - S.wrote_at < MS(250)));
    o = put(buf, o, S.hold && S.qr >= S.hold_on && (S.hold < 3 || S.qr < S.hold_off) ? button(S.hold_step) : S.qr >= S.tap_on && S.qr < S.tap_off ? S.q[(S.tap_off - 1) % QUEUE].p[2] - STEP_NOTE : 99);
    o = put(buf, o, prep_ready());
    o = put(buf, o, pads_down() > 0);
    o = put(buf, o, S.playing == 1);
    o = put(buf, o, bits(p, marked));
    o = put(buf, o, S.track < 0 ? 9 : S.track);
    o = put(buf, o, S.shortcut);
    o = put(buf, o, bits(p, missing));
    for (k = 0; k < STEPS && !missing(k); k++) {}
    o = put(buf, o, k < STEPS ? k + 1 : 0);
    o = put(buf, o, first(p));
    o = put(buf, o, count(p));
    o = put(buf, o, first(S.seen[here()]));
    o = put(buf, o, S.act < 0 ? full() : S.act + S.tie + 1 >= end());       /* also while its last step is still held */
    o = put(buf, o, S.paused[here()]);
    o = put(buf, o, S.until[here()]);
    o = put(buf, o, S.inexact);
    S.inexact = 0;
    if (len >= 160) o = light(buf, o);
    buf[--o] = 0;
    return o;
}
static int get_error(void *i, char *b, int l) { (void)i; (void)b; (void)l; return 0; }

static void render(void *i, int16_t *out, int frames)
{
    (void)i;
    for (int n = 0; n < frames * 2; n++) ((volatile int16_t *)out)[n] = 0;
    frame();
}

__attribute__((visibility("default")))
plugin_api_v2_t *move_plugin_init_v2(const host_api_v1_t *h)
{
    static plugin_api_v2_t api = {
        MOVE_PLUGIN_API_VERSION_2, create, destroy, on_midi, set_param, get_param, get_error, render
    };
    host = h;
    return &api;
}
