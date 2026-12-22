/*
 * SHMOVE 0.11.1 -- presses the next step button for you.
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
 * Everything here runs on Schwung's audio callback, once per 2.9 ms frame:
 * no allocation, no I/O, no libc. Times below are in frames.
 *
 * Injected presses reach Move in order, and only after two frames without other
 * input (Schwung's rule), so a step press lands about 25 ms after its pad.
 */
#include "host/plugin_api_v1.h"
#define MOVE_INFO_NO_READER
#include "host/move_info.h"

/* Exported by Schwung; weak, so an older Schwung without it still loads us. */
extern int schwung_move_info(move_info_t *out, size_t cap) __attribute__((weak));

#define MS(x)      ((x) * 441 / 1280)
#define STEPS      16
#define STEP_NOTE  16
#define PAD_FIRST  68
#define PADS       32
#define CC_PLAY    85
#define CC_TRACK1  43          /* and 42, 41, 40 */
#define CC_LEFT    62
#define CC_RIGHT   63

#define QUIET      3          /* frames after a pad/step before Move takes a press */
/* Chord or two notes in a row? The step is pressed as soon as Move takes it, about 12 ms
 * after the pad, and Move adds what is hit while it is down: two pads this close are
 * always a chord. Up to CHORD it depends on the fingers: both held for TOGETHER, or for
 * twice the time between them, is a chord; the first one let go before that is a run.
 * After that, or in the middle of a run, a new pad is the next step. (Sixteenths at 180 bpm are 83 ms apart.) */
#define JOIN       MS(20)
#define CLOSE      MS(40)     /* this close even in a run: look at the fingers */
#define CHORD      MS(80)
#define TOGETHER   MS(80)
#define STAB       MS(12)     /* fingers of a short chord leave within this of each other */
#define RUN        MS(150)    /* notes this close make a run */
#define REST       MS(30)     /* a chord is written again this long after its last pad */
#define TAPPED     MS(500)    /* a step held shorter than this was tapped */
#define HOLD_MIN   3          /* shortest press of a step; Schwung itself taps with 1 */
#define GAP        2          /* between presses that depend on each other */
#define WATCH      MS(1500)   /* how long after a write Move may start by itself */
#define SETTLE     MS(1500)   /* the set file may still say "empty" this long */
#define PREP_WAIT  MS(250)    /* how long a new clip may take to start Move */
#define STOP_WAIT  MS(500)    /* Move got our Play and still runs after this: it was lost, once more */
#define OWN_PLAY   MS(20)     /* before stopping Move: ui.js may still be telling that it was the player */
#define DWELL      MS(30)     /* stay this long on a track before its clip is made */
#define RINGING    MS(400)    /* notes may still ring this long after the last pad */
#define ALIVE      MS(1000)   /* ui.js asks for the state at least this often while it is on screen */
#define SOUNDING   32
#define FINGER     MS(60)     /* a note this soon after a pad is that pad's */
#define LET_GO     MS(100)    /* Move has ended a note this long after it stopped, or the pad was let go */
#define MIDI_IN    2048       /* in Schwung's mailbox: 31 events of 8 bytes */
#define FAR        4          /* a note from step 5 on is not reached before the stop */

typedef struct { uint8_t p[4]; uint8_t gap; } out_t;   /* gap: frames after the one before */

static const host_api_v1_t *host;

static struct {
    uint32_t now, input_at, sent_at;
    out_t q[64];
    unsigned qr, qw;
    unsigned qd;              /* ...and how many of these Move has: see delivered() */
    int idle, input;
    unsigned tap_on, tap_off; /* the last tap on a step: its press and release in q */

    uint8_t down[PADS];       /* pads under a finger */
    uint8_t cut[PADS];        /* ...that Move was already told are up */
    uint16_t steps;           /* steps under a finger */

    int cursor;               /* next step to write, STEPS = full */
    int act;                  /* step being written, -1 = none */
    uint32_t pads;            /* the pads it is made of */
    uint32_t hit_at;          /* the last pad that went down */
    int act_sent;             /* its press was queued */
    int tie;
    int run;                  /* in the middle of a run */
    int maybe;                /* a pad that is a chord with S.act or the next step, -1 = none */
    uint32_t maybe_until;
    int split;                /* its step's own pads were let go: the next step, unless it goes too */
    uint32_t split_at, maybe_gap;

    /* A step that has notes is only ever turned off by pressing it, whatever pads are
     * held (seen on the device). So to change one: tap it off, then on again.
     * 1 = to be turned off, 2 = being turned off, 3 = to be written, 4 = being written */
    int fix, fix_step, fix_again;
    uint32_t fix_pads, fix_at;

    int mods, notes, on;      /* from the UI: a modifier is held; pads are notes */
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
    uint16_t marks;           /* steps known to have notes: written since opening */
    int known;                /* ...and there are no others: the clip was empty */
    uint16_t edited;          /* steps under a finger that got pads */
    int tapped;               /* the step under a finger that may turn out to be tapped, -1 = none */
    uint32_t tapped_at;
    int playing, track;       /* -1 = unknown */
    uint32_t stopped_at;
    struct { uint8_t ch, n; uint32_t at, pads, free_at; double beat; } sound[SOUNDING];     /* see "notes left sounding" */
    int sounds, loop;         /* loop: beats in the longest clip that plays, 0 = unknown */
    uint32_t outside[4];      /* notes held on a keyboard on Move's USB port (bits) */
    uint32_t pad_hit[PADS];
    struct { int cursor, known; uint16_t marks; } place[4];     /* where writing goes on in the other tracks */
} S;

/* ---------- presses sent to Move ---------- */
static void push(uint8_t cin, uint8_t st, uint8_t d1, uint8_t d2, int gap)
{
    if (S.qw - S.qr >= 64) return;
    out_t *o = &S.q[S.qw++ % 64];
    o->p[0] = cin; o->p[1] = st; o->p[2] = d1; o->p[3] = d2;
    o->gap = (uint8_t)gap;
}
static void step(int k, int on, int gap) { push(on ? 0x09 : 0x08, on ? 0x90 : 0x80, (uint8_t)(STEP_NOTE + k), on ? 127 : 0, gap); }
static void cc(int n, int v, int gap)    { push(0x0B, 0xB0, (uint8_t)n, (uint8_t)v, gap); }
static void tap(int k)
{
    step(k, 1, GAP); S.tap_on = S.qw;
    step(k, 0, HOLD_MIN); S.tap_off = S.qw;
}

static void stop_move(void)
{
    if (S.playing != 1 || S.stop) return;
    cc(CC_PLAY, 127, GAP); cc(CC_PLAY, 0, GAP);
    S.stop = 1; S.stop_end = S.qw; S.stop_at = S.now;
}
/* Any news of Move starting or stopping, or the player's own Play. */
static void stop_over(void) { S.stop = 0; }

static void drain(void)
{
    while (S.qr != S.qw) {
        out_t *o = &S.q[S.qr % 64];
        if (S.now - S.input_at < QUIET || S.now - S.sent_at < o->gap) return;
        if (o->p[2] == CC_PLAY && o->p[3] && (S.playing != 1 || (int)(S.own_play - S.qr) > 0)) {
            S.qr += 2;                                   /* stopped already, or the player's turn */
            continue;
        }
        if (!host || !host->midi_inject_to_move) { S.qr++; continue; }
        if (!host->midi_inject_to_move(o->p, 4)) return;        /* full: retry */
        S.sent_at = S.now;
        S.qr++;
    }
}

/* Schwung hands our presses to Move at the start of a frame, before we hear of that
 * frame's pads, and only after two frames without any. Keeping count of that tells
 * whether a pad came before or after one of our presses. */
static void delivered(void)
{
    if (S.input) S.input = S.idle = 0;
    else if (S.idle < 2) S.idle++;
    else S.qd = S.qr;
}
static int tap_inside(void) { return S.qd >= S.tap_on && S.qd < S.tap_off; }     /* Move has the step down */
static int tap_done(void)   { return S.qd >= S.tap_off; }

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
    if (host && host->mapped_memory)
        for (const uint8_t *e = host->mapped_memory + MIDI_IN, *end = e + 31 * 8; e < end; e += 8) {
            int type = e[1] & 0xF0, n = e[2] & 127;
            if (e[0] >> 4 != 2 || (type != 0x90 && type != 0x80)) continue;
            if (type == 0x90 && e[3]) S.outside[n >> 5] |= 1u << (n & 31);
            else S.outside[n >> 5] &= ~(1u << (n & 31));
        }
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

static uint32_t pads_down(void) { uint32_t m = 0; for (int i = 0; i < PADS; i++) if (S.down[i]) m |= 1u << i; return m; }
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
    if (S.marks >> S.act & 1) {                          /* it has notes: replace them */
        S.fix = 1; S.fix_step = S.act; S.fix_pads = S.pads; S.fix_again = 0; S.fix_at = S.now;
    } else tap(S.act);
    S.wrote = 1;
    S.wrote_at = S.now;
    S.empty = 0;
    S.marks |= (uint16_t)(1u << S.act);
}
/* One more pad for the step that is being written. */
static void join(int p)
{
    S.pads |= 1u << p;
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
        S.fix++;
    } else if (tap_done()) {
        S.fix = S.fix == 4 ? 0 : S.fix_again ? 1 : 3;
        S.fix_again = 0;
    }
}
static void finish_act(void)
{
    if (S.act < 0) return;
    press_act();
    S.maybe = -1; S.split = 0;
    S.cursor = S.act + 1 + S.tie;
    if (S.cursor > STEPS) S.cursor = STEPS;
    S.act = -1;
}

/* ---------- making the clip beforehand ---------- */
/* 0 = not now, 1 = now, 2 = now, and nothing played can still be ringing */
static int prep_ready(void)
{
    if (S.prep || S.extra || S.fix || S.act >= 0 || S.playing != 0 || !S.notes || S.mods || S.steps ||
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
static void prep_start(int k)
{
    if (!prep_ready() || k <= 0 || k >= STEPS) return;
    if (!S.wrote || S.now - S.wrote_at > SETTLE) S.cursor = S.marks = 0;     /* a new clip starts at step 1 */
    S.known = 1;
    S.prep = 1;
    S.prep_try = 0;
    S.prep_step = S.far = k;
    S.wrote = 1; S.wrote_at = S.now; S.empty = 0;
    prep_tap(S.soft);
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
        if (S.playing == 1) {
            if (S.prep_try == 1) S.soft = 1;
            S.extra = 1;
            S.prep = 2;
            S.watch_until = 0;
            stop_move();
        } else if (S.now - S.prep_at > PREP_WAIT) {
            if (!S.prep_try && !pads_down()) { S.prep_try = 1; prep_tap(1); }
            else if (S.prep_try == 2) { S.prep = 0; S.extra = 1; } /* begin(): there was a clip after all */
            else {                                       /* no luck: leave it to pad_down() */
                S.prep = 0;
                S.empty = 1; S.wrote = 0;
                S.prep_ok_at = S.now + MS(5000);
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
        tap(S.prep_step);
    }
}

static int stopped(void) { return S.playing == 0; }

static void begin(int p)                                 /* start writing the next step */
{
    if (S.cursor >= STEPS) return;
    if (S.fix) {                                         /* no time left for the step before */
        if (S.fix == 2 || S.fix == 3) S.cursor = S.fix_step;
        S.fix = 0;
    }
    S.act = S.cursor;
    S.pads = 1u << p;
    S.act_sent = S.tie = 0;
    S.maybe = -1; S.split = 0;
    if (stopped()) S.watch_until = S.now + WATCH;
    if (stopped() && S.empty && S.act < FAR && !S.prep && !S.extra) {
        /* Only when the clip couldn't be made beforehand: made with this note on the
         * far step. Written on its own step right away, Move would play it again from
         * the top; once Move is past that step it stays silent. */
        S.prep = 1; S.prep_try = 2;
        S.prep_step = S.far;
        S.prep_pad = p;
        S.empty = 0; S.known = 1;
        tap(S.prep_step);
        S.prep_at = S.now;
    }
    S.starting = S.prep == 1;                            /* Move is about to start: wait for that */
}
/* The pad in doubt was the next step. */
static void split(void)
{
    int q = S.maybe;
    finish_act();
    S.run = 1;
    begin(q);
}

static void pad_down(int p)
{
    uint32_t gap = S.now - S.hit_at;
    S.pad_at = S.hit_at = S.pad_hit[p] = S.now;
    S.tapped = -1;
    S.edited |= S.steps;
    if (S.taking && tap_inside()) { S.taking = 0; S.extra = p != S.prep_pad; }     /* Move added the pad, or took it out */
    S.last_pad = p;
    if (S.split) split();
    if (S.act >= 0 && !S.steps && !S.mods) {
        int held = whole(S.pads | (S.maybe >= 0 ? 1u << S.maybe : 0));
        int early = !S.act_sent || S.qd < S.tap_on;      /* the step isn't down yet: Move takes both */
        int chord = (early && (!S.starting || gap <= CHORD)) || (held && (gap <= JOIN ||
                    (gap <= CHORD && !S.run && (S.maybe >= 0 || (S.pads & (S.pads - 1))))));
        if (chord || (held && gap <= (S.run ? CLOSE : CHORD))) {
            S.down[p] = 1; S.cut[p] = 0;
            if (chord) {
                if (S.maybe >= 0) join(S.maybe);
                S.maybe = -1;
                join(p);
            } else {
                S.maybe = p;
                S.maybe_gap = gap;
                S.maybe_until = S.now + (gap * 2 > TOGETHER ? gap * 2 : TOGETHER);
            }
            return;
        }
    }
    finish_act();
    S.run = gap <= RUN;
    int writes = S.on && S.now - S.ui_at < ALIVE && S.notes && !S.mods && !S.steps && S.cursor < STEPS;
    if (writes)                                          /* still held, but not this step's */
        for (int i = 0; i < PADS; i++)
            if (S.down[i] && !S.cut[i] && i != p) {
                S.cut[i] = 1;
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
    if (S.maybe == p) { S.maybe = -1; S.split = 0; join(p); }      /* only chords let go in that order */
    else if (S.maybe >= 0 && !S.split) {                 /* a run, unless the other one goes at once too */
        if (S.run || S.maybe_gap > CLOSE) split();
        else { S.split = 1; S.split_at = S.now + STAB; }
    }
    if (S.act >= 0 && !S.starting && !sounding()) finish_act();
}

static void step_button(int k, int on)                   /* Move has it already */
{
    uint16_t bit = (uint16_t)(1u << k);
    int ours = S.on && S.notes && !S.mods && S.act < 0;
    if (on) {
        if (S.mods) S.shortcut = 1;
        S.tapped = S.steps || S.mods ? -1 : k;
        S.tapped_at = S.now;
        S.steps |= bit;
        S.edited &= (uint16_t)~bit;
        if (k == S.prep_step) S.extra = 0;               /* the player's own now */
        if (S.fix_step == k) S.fix = 0;
        if (ours) S.cursor = k;
        return;
    }
    S.steps &= (uint16_t)~bit;
    if (S.edited & bit) S.marks |= bit;                  /* held, and pads were added */
    else if (S.tapped == k && S.now - S.tapped_at < TAPPED) {
        if (S.marks & bit || !S.known) { S.marks &= (uint16_t)~bit; return; }        /* turned off */
        S.marks |= bit;                                  /* Move put the last pad there */
    } else return;
    if (ours) S.cursor = k + 1;
}

static void arrow(int n, int on)
{
    int i = n == CC_RIGHT;
    if (S.arrow_passed[i] || (on && (S.steps || S.mods || !S.notes))) {
        S.arrow_passed[i] = on;                          /* nudge or scroll: Move's own */
        cc(n, on ? 127 : 0, GAP);
        return;
    }
    if (!on) return;
    if (!i) { if (S.act < 0 && S.cursor > 0) S.cursor--; return; }
    if (S.act < 0) { if (S.cursor < STEPS) S.cursor++; return; }
    int k = S.act + S.tie + 1;                           /* tie: hold a step + press a later one */
    if (k >= STEPS) return;
    if (S.maybe >= 0) { join(S.maybe); S.maybe = -1; }
    press_act();
    if (S.fix) { if (S.fix == 1) S.fix = 0; else return; }
    S.tie++;
    step(S.act, 1, GAP); step(k, 1, GAP); step(k, 0, HOLD_MIN); step(S.act, 0, GAP);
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
            S.place[S.track].cursor = S.cursor; S.place[S.track].marks = S.marks; S.place[S.track].known = S.known;
            S.cursor = S.place[to].cursor; S.marks = S.place[to].marks; S.known = S.place[to].known;
            S.fix = 0;
            if (S.wrote) S.empties &= ~(1 << S.track);
            S.wrote = 0;
            S.empty = S.empties >> to & 1;
            prep_drop();
        }
        S.track = to;
    }
}

/* Past the very start of playback? */
static int running(void) { return S.playing == 1 && host->get_beat_position() > 0; }

static void frame(void)
{
    S.now++;
    delivered();
    read_move();
    if (S.starting && (running() || !S.prep)) {
        press_act();
        if (!sounding()) finish_act();
    }
    if (S.act >= 0 && !S.act_sent && !S.starting) press_act();
    if (S.split && (int32_t)(S.now - S.split_at) >= 0) split();
    if (S.maybe >= 0 && !S.split && (int32_t)(S.now - S.maybe_until) >= 0) { int p = S.maybe; S.maybe = -1; join(p); }
    fix_frame();
    prep_frame();
    if (S.watch_until && !S.starting && !S.prep) {
        if (S.playing != 1) { S.ran_at = S.now; if (S.now > S.watch_until) S.watch_until = 0; }
        else if (S.now - S.ran_at > OWN_PLAY) { S.watch_until = 0; stop_move(); }
    }
    drain();
    sound_frame();
}

/* ---------- Schwung plugin interface ---------- */
static int num(const char *s)
{
    int n = 0;
    while (s && *s >= '0' && *s <= '9') n = n * 10 + (*s++ - '0');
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
    S.input_at = S.sent_at = S.now - 100;
    S.act = -1;
    S.track = -1;
    S.playing = -1;
    S.pad_at = S.hit_at = S.gone_at = S.stopped_at = S.now - 1000;
    S.prep_ok_at = S.now;
    S.prep_step = S.prep_pad = S.last_pad = S.fix_step = S.maybe = S.tapped = -1;
    S.idle = 2;
    S.far = STEPS - 1;
}

static void *create(const char *dir, const char *json) { (void)dir; (void)json; reset(); return &S; }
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
    S.input = 1;
    if (n >= PAD_FIRST && n < PAD_FIRST + PADS) {
        S.del_alone = 0;
        if (on) pad_down(n - PAD_FIRST); else pad_up(n - PAD_FIRST);
    } else if (n >= STEP_NOTE && n < STEP_NOTE + STEPS) {
        S.del_alone = 0;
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
            for (int a = 0; a < 2; a++) if (S.arrow_passed[a]) arrow(a ? CC_RIGHT : CC_LEFT, 0);
        }
    }
    else if (is(key, "notes")) { if (v != S.notes) prep_drop(); S.notes = v; }
    else if (is(key, "mods")) { if (v && !S.mods) S.shortcut = 0; S.mods = v; }
    else if (is(key, "left")) arrow(CC_LEFT, v);
    else if (is(key, "right")) arrow(CC_RIGHT, v);
    else if (is(key, "play")) {                          /* the player's own Play */
        S.watch_until = S.prep = 0;
        S.own_play = S.qw;                               /* ours that are still waiting are off */
        stop_over();
    }
    else if (is(key, "track")) { cc(CC_TRACK1 - (v & 3), 127, GAP); cc(CC_TRACK1 - (v & 3), 0, GAP); }
    else if (is(key, "prep")) prep_start(v);             /* the slot holds no clip: make one, using step v */
    else if (is(key, "empty")) {                         /* track * 2 + (1 = slot holds no clip) */
        if ((S.track < 0 || v / 2 == S.track) && 
            (v & 1 ? !S.wrote || S.now - S.wrote_at > SETTLE : S.now - S.gone_at > MS(150))) S.empty = v & 1;
    }
    else if (is(key, "empties")) S.empties = v;
    else if (is(key, "loop")) S.loop = v;
    else if (is(key, "delete")) {
        if (v) S.del_alone = S.notes;
        else if (S.del_alone) {         /* Move deleted the clip */
            prep_drop();
            S.cursor = 0; S.empty = 1; S.wrote = 0; S.marks = 0; S.known = 1; S.fix = 0;
            S.prep_ok_at = S.gone_at = S.now;
        }
    }
}

/* "state": next step, no clip, still busy, step held on Move (or 99), ready for prep, a pad is down,
 * playing, steps written since opening (bits), track (9 = unknown), a step was pressed with a modifier */
static int put(char *b, int o, int v)
{
    for (int d = 10000; d > 1; d /= 10) if (v >= d) b[o++] = (char)('0' + v / d % 10);
    b[o++] = (char)('0' + v % 10); b[o++] = ' ';
    return o;
}
static int get_param(void *i, const char *key, char *buf, int len)
{
    (void)i;
    if (len < 48 || !is(key, "state")) return -1;
    S.ui_at = S.now;
    int o = put(buf, 0, S.act >= 0 ? (S.act + S.tie + 1 < STEPS ? S.act + S.tie + 1 : STEPS) : S.cursor);
    o = put(buf, o, S.empty);
    o = put(buf, o, S.qr != S.qw || S.starting || (S.act >= 0 && !S.act_sent) || S.fix || S.maybe >= 0 || S.prep || S.extra || (S.watch_until && S.now - S.wrote_at < MS(250)));
    o = put(buf, o, S.qr >= S.tap_on && S.qr < S.tap_off ? S.q[(S.tap_off - 1) % 64].p[2] - STEP_NOTE : 99);
    o = put(buf, o, prep_ready());
    o = put(buf, o, pads_down() > 0);
    o = put(buf, o, S.playing == 1);
    o = put(buf, o, S.marks);
    o = put(buf, o, S.track < 0 ? 9 : S.track);
    o = put(buf, o, S.shortcut);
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
