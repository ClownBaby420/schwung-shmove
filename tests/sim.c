/* A small model of Move and of Schwung's injection rule around the real dsp, one call per
 * 2.9 ms frame. Built to wasm; tests/test.mjs runs the real ui.js against it. */
/* the size check in the plugin header is for 64-bit */
#define _Static_assert(...) extern int sim_no_assert
static unsigned char surface[4096];
#define SURFACE surface
#include "../src/shmove.c"
#undef _Static_assert
#define X __attribute__((visibility("default")))

#define N 512
static uint32_t F, held, clip[N], last, t0;
/* Pages: SB steps in a bar, TRI: triplets. Each track has its bars and the page it shows; there is one more page after
 * the last bar, and a step press there adds the bar. Seen with 11/8 and 1/16t; from Ableton's manual otherwise. */
/* Loop held and the wheel: the length, in tenths of a step. WHEEL 0: a click is a bar, with Shift a step; 1: the same,
 * but a message is one click, whatever it says; 2: a step, Shift or not; 3: nothing; 4: a click of a bar ends at a bar. A tap of Loop goes to Move's
 * Loop Mode. Shift tapped twice within half a second is locked, unless it was used with a pad;
 * the pads follow Shift LAG frames late, so they can sound just after it goes down and stay silent just after it
 * is let go (seen on the device). */
static int cut, WHEEL, loop_modes, loop_used, shift_pads; static uint32_t loop_at, shift_up, wheel_at; static int locks, shift_used, LAG = 17; static uint32_t shift_seen;
static int SB = 16, TRI, bars, scroll, MAXB = 16, arrows_lost;
static int cap(void) { return TRI ? 12 : 16; }
static int bp(void) { return (SB + cap() - 1) / cap(); }
static int cell(int b)
{
    int i = TRI ? b - b / 4 : b, off = scroll % bp() * cap();
    return (TRI && b % 4 == 3) || i >= cap() || off + i >= SB ? -1 : scroll / bp() * SB + off + i;
}
static int len[N], down[16], untouched[16], ccd[128];
static uint32_t down_at[16];
static uint8_t paint[64][16];
static int drums, voice[4], LONG = 120;     /* tracks with a drum kit (bits), the drum each has selected; frames before a second step sets the length */
static int with_mod;     /* step presses from SHMOVE while a modifier was held */
static int exists, playing, start_in, L = 3, D = 8, keeps_last = 1, sel, others, nudges, plays, own;
static uint32_t heard[64]; static int nheard; static int selfstep[64], nself, other_beats;
static int vanish;        /* an empty clip goes when its track is left */
static int known = 0;   /* Move firmware whose play state Schwung can read: only 2.1.0 */
static int deaf;          /* Schwung is hidden: it hands the dsp no pads or steps */
static int blind, muted, starts, max_run, from_dsp, wrong_play;
static struct { int playing, exists, sel; double beats; } pub;
static uint8_t ring[256][4]; static unsigned rr, rw; static int defer;
static uint8_t hw[64][4]; static int nhw, gate;      /* gate: Move gets the hardware's pads and steps */
static char buf[256]; static plugin_api_v2_t *P; static void lights(void); static uint8_t want_led[16]; static int LIGHT_LOST, PAINT = 7, NOTE = 122, STALE;
static uint32_t loop_up;
/* What Move sends out for its track, and a sound module that plays it. forgets: a note whose step is changed while
 * it sounds never gets its end. */
static uint8_t mail[4096], synth[128], meant[128]; static uint32_t seq_end[128]; static int forgets, cuts, wrong_cuts;
static uint8_t late[64][2]; static int nlate;       /* a pad's note goes out a frame after the pad */
static void out(int n, int on)
{
    uint8_t m[3] = { (uint8_t)(on ? 0x90 : 0x80), (uint8_t)n, (uint8_t)(on ? 100 : 0) };
    synth[n] = (uint8_t)on; P->on_midi(0, m, 3, MOVE_MIDI_SOURCE_EXTERNAL);
}
static int cut_note(const uint8_t *m, int l) { (void)l; cuts++; if (meant[m[2]] || seq_end[m[2]]) wrong_cuts++; synth[m[2]] = 0; return 4; }
static void step_gone(uint32_t was, uint32_t is)
{
    for (int p = 0; p < 32; p++) if ((was & ~is) >> p & 1 && seq_end[36 + p]) { seq_end[36 + p] = 0; if (!forgets && !meant[36 + p]) out(36 + p, 0); }
}

int schwung_move_info(move_info_t *o, size_t cap)
{
    (void)cap;
    for (size_t i = 0; i < sizeof *o; i++) ((volatile uint8_t *)o)[i] = 0;
    o->valid = 1; o->playing = known ? (uint8_t)pub.playing : 255; o->song_beats = known ? pub.beats : -1; o->selected_track = (int8_t)pub.sel;
    return 1;
}
static void ins(int s, uint32_t m)
{
    if (scroll / bp() >= bars) { bars = scroll / bp() + 1; cut = bars * SB * 10; }
    /* seen on the device: only a step press that CREATES a clip starts Move */
    if (!exists) { exists = 1; bars = 1; scroll = 0; cut = SB * 10; if (!playing && !start_in) start_in = D; }
    clip[s] |= m; if (!len[s]) len[s] = 1;
}
static struct { uint32_t clip[N]; int len[N], exists, bars, scroll, cut; } T4[4];
static void go(int to)
{
    T4[sel].bars = bars; T4[sel].scroll = scroll; T4[sel].cut = cut; cut = T4[to].cut; bars = T4[to].bars; scroll = T4[to].scroll;
    for (int i = 0; i < N; i++) T4[sel].clip[i] = clip[i], T4[sel].len[i] = len[i], clip[i] = T4[to].clip[i], len[i] = T4[to].len[i];
    int any = 0; for (int i = 0; i < N; i++) any |= T4[sel].clip[i] != 0;
    T4[sel].exists = exists && (any || !vanish); exists = T4[to].exists; sel = to;
}
static int kit(void) { return drums >> sel & 1; }
#define LOOP_HELD 52     /* 150 ms: 12 clicks took 2 steps off, 10 none (seen on the device) */
static int early, wheel_last;            /* Move looks at the wheel every 12 frames, and what came last counts: 6, 8 or 12 clicks in a row are 1 or 2 (seen on the device) */
static void turned_by(int d, uint32_t fine)
{
    int by = WHEEL == 3 ? 0 : WHEEL == 2 || fine ? 10 : SB * 10;
    loop_used = 1;
    if (WHEEL == 4 && by > 10 && cut % by) cut -= d > 0 ? cut % by : cut % by - by;
    cut += d * by;
    if (cut < 10) cut = 10;
    if (cut > MAXB * SB * 10) cut = MAXB * SB * 10;
    bars = (cut + SB * 10 - 1) / (SB * 10);
}
static void mv(const uint8_t *p)
{
    int cc = p[1] == 0xB0, on = p[1] != 0x80 && p[3] > 0, n = p[2];
    if (cc) {
        if (n == 49 && on && from_dsp && !ccd[49] && shift_up && F - shift_up < 172) locks++;
        if (n == 49) { if (on) shift_used = 0; else shift_up = shift_used ? 0 : F; }
        ccd[n] = on && n != 14;
        if (n == 58 && !on) loop_up = F;
        if (n == 58) { if (on) { loop_at = F; loop_used = 0; } else if (!loop_used && F - loop_at < 172) loop_modes++; }
        if (n == 14 && from_dsp && ccd[58] && F - loop_at < LOOP_HELD) early++;        /* Loop isn't held yet, to Move */
        else if (n == 14 && from_dsp && ccd[58] && exists) wheel_last = p[3] < 64 ? p[3] : p[3] - 128;
        else if (n == 14 && ccd[58] && exists) {
            wheel_at = F;
            turned_by(p[3] < 64 ? 1 : -1, from_dsp ? shift_seen >> (LAG - 1) & 1 : (uint32_t)ccd[49]);
        }
        if (n >= 40 && n <= 43 && on) go(43 - n);
        if (n == 85 && on) { plays++; if (from_dsp && !playing) wrong_play++; if (playing || start_in) playing = start_in = 0; else start_in = L; }
        if ((n == 62 || n == 63) && on) {
            int held_step = 0; for (int i = 0; i < 16; i++) held_step |= down[i];
            int most = exists ? bars * bp() - (bars >= MAXB) : 0;
            if (held_step) nudges++;
            else if (n == 62) scroll -= scroll > 0;
            else if (scroll < most) scroll++; else arrows_lost++;
        }
        return;
    }
    if (n >= 68) {
        uint32_t b = 1u << (n - 68);
        if (kit() && on) {
            if ((n - 68) % 8 < 4) voice[sel] = n - 68;
            if (ccd[49] && !from_dsp) shift_pads++;
            if (ccd[49]) shift_used = 1;
            if (shift_seen >> (LAG - 1) & 1) return;     /* Shift + pad: selects the drum, silently */
            if (ccd[49]) { if (p[3] > 1 && nheard < 64) heard[nheard++] = (uint32_t)(n - 68); return; }      /* too soon after Shift: heard */
        }
        if (!on) { held &= ~b; if (meant[n - 32]) { meant[n - 32] = 0; seq_end[n - 32] = 0; if (forgets < 2) { late[nlate][0] = (uint8_t)(n - 32); late[nlate++][1] = 0; } } return; }
        meant[n - 32] = 1; late[nlate][0] = (uint8_t)(n - 32); late[nlate++][1] = 1;
        if (!held) last = 0;
        held |= b; last |= b;
        if (p[3] > 1 && nheard < 64) heard[nheard++] = (uint32_t)(n - 68) | (uint32_t)muted << 8;
        if (kit()) b = 1u << voice[sel];
        for (int d = 0; d < 16; d++) if (down[d]) { int s = cell(d); step_gone(clip[s], clip[s] ^ b); clip[s] ^= b; if (!clip[s]) len[s] = 0; untouched[d] = 0; }
        return;
    }
    int d = n - 16, s = cell(d);
    if (on && from_dsp && (ccd[49] || ccd[58] || ccd[60] || ccd[119])) with_mod++;
    if (ccd[49] && on) return;               /* Shift + step: a page of Move's */
    if (s < 0) return;
    if (on) {
        int base = -1;
        if (!exists) { scroll = 0; s = cell(d); }
        for (int i = 0; i < d; i++) if (down[i] && clip[cell(i)]) { base = i; break; }
        down[d] = 1; untouched[d] = 0;
        down_at[d] = F;
        if (base >= 0) untouched[base] = 0;
        /* seen on the device: a second step makes the note longer only once the first has been down a while */
        if (base >= 0 && F - down_at[base] >= (uint32_t)LONG) { len[cell(base)] = s - cell(base) + 1; }
        else if (kit()) { if (clip[s] >> voice[sel] & 1) untouched[d] = 1; else { ins(s, 1u << voice[sel]); } }
        else if (clip[s]) untouched[d] = 1;     /* seen on the device: turned off, whatever pads are held */
        else if (held) { ins(s, held); }
        else if (keeps_last && last) { ins(s, last); }
    } else {
        if (down[d] && untouched[d] && F - down_at[d] < 172) {
            uint32_t left = kit() ? clip[s] & ~(1u << voice[sel]) : 0;
            step_gone(clip[s], left); clip[s] = left; if (!left) len[s] = 0;
        }
        down[d] = 0;
    }
}
static int PRESS; static uint32_t fingers;
static int inject(const uint8_t *m, int l) { (void)l; for (int i = 0; i < 4; i++) ring[rw % 256][i] = m[i]; rw++; return 4; }
static double beat(void) { return playing ? (double)(F - t0) / 172 : -1; }      /* from Move's MIDI clock */
static host_api_v1_t H = { .midi_inject_to_move = inject, .get_beat_position = beat, .midi_send_internal = cut_note, .mapped_memory = mail };
static int was;
static void clock_out(void)                /* what Move sends on cable 0, handed to the dsp */
{
    uint8_t m[1] = { 0xF8 };
    if (playing != was) { was = playing; m[0] = playing ? 0xFA : 0xFC; P->on_midi(0, m, 1, 2); }
    else if (playing && (F - t0) % 7 == 0) P->on_midi(0, m, 1, 2);
}


X void sim_reset(void)
{
    for (int i = 0; i < N; i++) clip[i] = 0, len[i] = 0;
    for (int i = 0; i < 16; i++) down[i] = untouched[i] = 0;
    LAG = 17; PRESS = 0; fingers = 0; shift_seen = 0; bars = scroll = arrows_lost = cut = locks = shift_up = loop_modes = shift_pads = WHEEL = early = wheel_last = 0; MAXB = 16; SB = 16; TRI = 0;
    for (int i = 0; i < 128; i++) ccd[i] = 0;
    for (int t = 0; t < 4; t++) { T4[t].exists = T4[t].bars = T4[t].scroll = T4[t].cut = 0; for (int i = 0; i < N; i++) T4[t].clip[i] = 0, T4[t].len[i] = 0; }
    held = last = 0; exists = playing = start_in = sel = others = nudges = plays = own = nheard = nself = blind = other_beats = muted = starts = max_run = was = deaf = wrong_play = 0;
    for (int i = 0; i < 128; i++) synth[i] = meant[i] = 0, seq_end[i] = 0;
    for (int i = 0; i < 4096; i++) mail[i] = 0;
    forgets = cuts = wrong_cuts = nlate = 0;
    drums = with_mod = 0; LONG = 120; for (int t = 0; t < 4; t++) voice[t] = 6;
    L = 3; D = 8; keeps_last = 1; rr = rw = 0; defer = nhw = gate = 0;
    LIGHT_LOST = 0; PAINT = 7; NOTE = 122; STALE = 0; loop_up = 0; for (int i = 0; i < 4096; i++) surface[i] = i < 7 ? (unsigned char)"SURFLV1"[i] : i == 8; for (int b = 0; b < 16; b++) want_led[b] = 98, surface[40 + b] = 98; for (int i = 0; i < 64; i++) for (int b = 0; b < 16; b++) paint[i][b] = 98;
    P = move_plugin_init_v2(&H); P->create_instance("", "");
}
X void key(int st, int n, int v) { uint8_t *h = hw[nhw++]; h[0] = (uint8_t)(st >> 4); h[1] = (uint8_t)st; h[2] = (uint8_t)n; h[3] = (uint8_t)v; }
X void inj(int a, int b, int c, int d) { uint8_t m[4] = { (uint8_t)a, (uint8_t)b, (uint8_t)c, (uint8_t)d }; inject(m, 4); }
X void frame_step(void)
{
    if (F % 12 == 0 && wheel_last) {                     /* WHEEL 1: however much it was, it is one click */
        if (ccd[58]) for (int i = 0, by = wheel_last < 0 ? -1 : 1; i != wheel_last && (WHEEL != 1 || !i); i += by) turned_by(by, shift_seen >> (LAG - 1) & 1 && ccd[49]);
        wheel_last = 0;
    }
    F++; shift_seen = shift_seen << 1 | (uint32_t)(ccd[49] != 0);
    if (start_in && !--start_in) { playing = 1; t0 = F; starts++; }
    for (int i = 0; i < nlate; i++) out(late[i][0], late[i][1]);
    nlate = 0;
    for (int k = 0; k < 128; k++) if (seq_end[k] && (!playing || F >= seq_end[k])) { seq_end[k] = 0; if (!meant[k]) out(k, 0); }
    if (playing) {
        uint32_t fs = (uint32_t)(43 * 16 / SB), all = (uint32_t)(cut >= 10 ? cut / 10 : SB);
        if ((F - t0) % fs == 0) { int q = (int)((F - t0) / fs % all);
            for (int p = 0; p < 32; p++) if (clip[q] >> p & 1) { seq_end[36 + p] = F + (uint32_t)len[q] * fs - 2; out(36 + p, 1); } }
        uint32_t e = F - t0; int s = (int)(e / fs % all);
        if (!own && (int)e > max_run) max_run = (int)e;
        if (e % fs == 0 && !own) {
            if (clip[s] && nself < 64) selfstep[nself++] = s | muted << 8;
            if (others && s % 4 == 0 && !muted) other_beats++;
        }
    }
    if (F % 7 == 0) { pub.playing = playing; pub.exists = exists && !blind; pub.sel = sel; pub.beats = playing ? (double)(F - t0) / 172 : 0; }
    /* Schwung: our presses first, unless there is input now or was in the last two frames */
    /* They are in the mailbox then, just like the player's, when the dsp looks at it. */
    int at = 2056;
    /* PRESS: every so many frames a finger on a pad tells how hard it presses. That counts as input. */
    if (PRESS && !nhw && fingers && F % (uint32_t)PRESS == 0) { mail[at] = 0x0A; mail[at + 1] = 0xA0; mail[at + 2] = 68; mail[at + 3] = (uint8_t)(F & 63); mail[at + 4] = 1; at += 8; defer = 0; }
    else if (nhw) defer = 0; else if (defer < 2) defer++; else { from_dsp = 1;
        while (rr != rw && at < 2296) { uint8_t *m = ring[rr++ % 256]; for (int k = 0; k < 4; k++) mail[at + k] = m[k]; at += 8; mv(m); }
        from_dsp = 0; }
    for (int i = 0; i < nhw; i++) {
        if (at < 2296) { for (int k = 0; k < 4; k++) mail[at + k] = hw[i][k]; mail[at + 4] = 1; at += 8; }
        if (hw[i][2] >= 68 && hw[i][1] != 0xB0) { uint32_t b = 1u << (hw[i][2] - 68); if (hw[i][1] == 0x90) fingers |= b; else fingers &= ~b; }
        if (gate || hw[i][1] == 0xB0) mv(hw[i]);
        if (hw[i][1] != 0xB0 && !deaf) P->on_midi(0, hw[i] + 1, 3, 0);
    }
    nhw = 0;
    clock_out();
    lights();
    int16_t a[256]; P->render_block(0, a, 128);
    for (int k = 2056; k < 2296; k++) mail[k] = 0;
}
/* Move's lights on the step buttons, told to the hardware only when they change. Its lights go first, then those of ui.js. */
static uint8_t leds[64][3]; static int nled;
static int move_led(int b)
{
    int s = cell(b);
    if (s < 0) return 0;
    if (playing && (int)((F - t0) / (uint32_t)(43 * 16 / SB)) % (cut >= 10 ? cut / 10 : SB) == s) return 126;
    /* STALE: a page after the clip's end is not painted; Loop's choice of lengths stays for this many frames */
    if (STALE && (ccd[58] || (loop_up && F - loop_up < (uint32_t)STALE))) return b == 3 ? 122 : 124;
    if (STALE && exists && s >= bars * SB) return want_led[b];
    if (down[b]) return 127;
    if (kit() ? clip[s] >> voice[sel] & 1 : clip[s] != 0) return NOTE;
    return !exists ? 124 : sel == 1 ? 112 : 98;
}
/* PAINT: frames until a change is seen. NOTE: the colour of a note, on some other firmware. */
static int painted_led(int b) { return PAINT ? paint[(F - (uint32_t)PAINT) & 63][b] : move_led(b); }
static void tell_led(int b, int ch, int v) { surface[24 + 16 + b] = (unsigned char)v; surface[24 + 128 + 16 + b] = (unsigned char)ch; }
static void lights(void)
{
    for (int b = 0; b < 16; b++) paint[F & 63][b] = (uint8_t)move_led(b);
    /* If both change the same light in one frame, Schwung puts ours in place of Move's, which nobody sees then. */
    for (int b = 0; b < 16; b++) if (painted_led(b) != want_led[b]) { want_led[b] = (uint8_t)painted_led(b); tell_led(b, 0, want_led[b]); }
    for (int i = 0; i < nled; i++) tell_led(leds[i][0], leds[i][1], leds[i][2]);
    nled = 0;
}
X void led(int b, int ch, int v) { if (nled < 64 && !(LIGHT_LOST && F % 3 == 0)) { leds[nled][0] = (uint8_t)b; leds[nled][1] = (uint8_t)ch; leds[nled++][2] = (uint8_t)v; } }
X char *mem(void) { return buf; }
X void param(void) { char *k = buf, *v = buf; while (*v) v++; P->set_param(0, k, v + 1); }
X int state(void) { return P->get_param(0, "state", buf, 256); }
X int get(int w, int i)
{
    switch (w) {
    case 0: return (int)clip[i]; case 1: return len[i]; case 2: return down[i]; case 3: return ccd[i]; case 4: return (int)held;
    case 5: return playing || start_in; case 6: return nself; case 7: return other_beats; case 8: return plays; case 9: return nudges;
    case 10: return nheard; case 11: return (int)heard[i]; case 12: return known && pub.playing; case 13: return pub.exists; case 14: return pub.sel;
    case 21: { int c = 0; for (int k = 0; k < 128; k++) c += synth[k] && !meant[k] && !seq_end[k]; return c; }
    case 22: return cuts; case 23: return wrong_cuts; case 24: return synth[i];
    case 28: return with_mod; case 29: return (int)S.has[here()][i]; case 30: return (int)S.want[here()][i]; case 26: return voice[i]; case 27: return drums;
    case 31: return i == sel ? bars : T4[i].bars; case 32: { int p = i == sel ? scroll : T4[i].scroll; return p / bp() * SB + p % bp() * cap(); }
    case 33: return arrows_lost; case 39: return locks; case 50: return early; case 36: return i == sel ? cut : T4[i].cut; case 37: return loop_modes; case 38: return S.paused[here()]; case 34: return S.cursor; case 35: return S.seen[here()] == scroll && S.shown[here()] == scroll;
    case 40: return surface[40 + i]; case 41: return want_led[i]; case 42: return light_on(); case 43: return S.mark[here()][i]; case 44: return S.sure | S.strange << 1; case 45: return S.lamp[i].read;
    case 15: return exists; case 16: return starts; case 17: return S.qr == S.qw && rr == rw; case 18: return max_run; case 20: return wrong_play; case 19: return i == sel ? exists : T4[i].exists;
    } return 0;
}
X void put_(int w, int i, int v)
{
    switch (w) {
    case 0: clip[i] = (uint32_t)v; if (v) { exists = 1; if (i / SB >= bars) { bars = i / SB + 1; cut = bars * SB * 10; } } len[i] = v != 0; break; case 1: L = v; break; case 2: D = v; break; case 3: keeps_last = v; break;
    case 4: go(v); break; case 5: others = v; break; case 6: playing = v; own = v; t0 = F; break; case 7: muted = v; break; case 8: gate = v; break;
    case 11: blind = v; break; case 12: known = v; break; case 13: deaf = v; break; case 15: vanish = v; break; case 14: T4[i].exists = T4[i].bars = v; T4[i].cut = SB * 10; T4[i].clip[0] = 1; T4[i].len[0] = 1; break;
    case 16: forgets = v; break; case 21: SB = v; TRI = i; break; case 22: MAXB = v; break; case 24: WHEEL = v; break; case 31: LAG = v; break; case 32: PRESS = v; break; case 33: LIGHT_LOST = v; break; case 34: PAINT = v; break; case 35: NOTE = v; break; case 36: STALE = v; break; case 37: cut = v; break; case 23: scroll = v; break; case 19: drums = v; break; case 20: LONG = v; break;
    case 17: { mail[2048] = (uint8_t)(v ? 0x29 : 0x28); mail[2049] = (uint8_t)(v ? 0x90 : 0x80); mail[2050] = (uint8_t)i; mail[2051] = (uint8_t)v; break; }
    case 18: for (int k = 2048; k < 2056; k++) mail[k] = 0; meant[i] = v != 0; out(i, v != 0); break;
    case 9: exists = bars = scroll = cut = 0; for (int k = 0; k < N; k++) clip[k] = 0, len[k] = 0; break; case 10: own = v; break;
    }
}
