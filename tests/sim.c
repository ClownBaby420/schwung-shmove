/* A small model of Move and of Schwung's injection rule around the real dsp, one call per
 * 2.9 ms frame. Built to wasm; tests/test.mjs runs the real ui.js against it. */
/* the size check in the plugin header is for 64-bit */
#define _Static_assert(...) extern int sim_no_assert
#include "../src/shmove.c"
#undef _Static_assert
#define X __attribute__((visibility("default")))

static uint32_t F, held, clip[16], last, t0;
static int len[16], down[16], untouched[16], ccd[128];
static int exists, playing, start_in, L = 3, D = 8, keeps_last = 1, sel, others, nudges, plays, own;
static uint32_t heard[64]; static int nheard; static int selfstep[64], nself, other_beats;
static int vanish;        /* an empty clip goes when its track is left */
static int known = 0;   /* Move firmware whose play state Schwung can read: only 2.1.0 */
static int deaf;          /* Schwung is hidden: it hands the dsp no pads or steps */
static int blind, muted, starts, max_run, from_dsp, wrong_play;
static struct { int playing, exists, sel; double beats; } pub;
static uint8_t ring[256][4]; static unsigned rr, rw; static int defer;
static uint8_t hw[64][4]; static int nhw, gate;      /* gate: Move gets the hardware's pads and steps */
static char buf[256]; static plugin_api_v2_t *P;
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
{   /* seen on the device: only a step press that CREATES a clip starts Move */
    if (!exists) { exists = 1; if (!playing && !start_in) start_in = D; }
    clip[s] |= m; if (!len[s]) len[s] = 1;
}
static struct { uint32_t clip[16]; int len[16], exists; } T4[4];
static void go(int to)
{
    for (int i = 0; i < 16; i++) T4[sel].clip[i] = clip[i], T4[sel].len[i] = len[i], clip[i] = T4[to].clip[i], len[i] = T4[to].len[i];
    int any = 0; for (int i = 0; i < 16; i++) any |= T4[sel].clip[i] != 0;
    T4[sel].exists = exists && (any || !vanish); exists = T4[to].exists; sel = to;
}
static void mv(const uint8_t *p)
{
    int cc = p[1] == 0xB0, on = p[1] != 0x80 && p[3] > 0, n = p[2];
    if (cc) {
        ccd[n] = on;
        if (n >= 40 && n <= 43 && on) go(43 - n);
        if (n == 85 && on) { plays++; if (from_dsp && !playing) wrong_play++; if (playing || start_in) playing = start_in = 0; else start_in = L; }
        if ((n == 62 || n == 63) && on) nudges++;
        return;
    }
    if (n >= 68) {
        uint32_t b = 1u << (n - 68);
        if (!on) { held &= ~b; if (meant[n - 32]) { meant[n - 32] = 0; seq_end[n - 32] = 0; if (forgets < 2) { late[nlate][0] = (uint8_t)(n - 32); late[nlate++][1] = 0; } } return; }
        meant[n - 32] = 1; late[nlate][0] = (uint8_t)(n - 32); late[nlate++][1] = 1;
        if (!held) last = 0;
        held |= b; last |= b;
        if (p[3] > 1 && nheard < 64) heard[nheard++] = (uint32_t)(n - 68) | (uint32_t)muted << 8;
        for (int s = 0; s < 16; s++) if (down[s]) { step_gone(clip[s], clip[s] ^ b); clip[s] ^= b; if (!clip[s]) len[s] = 0; untouched[s] = 0; }
        return;
    }
    int s = n - 16;
    if (ccd[49] && on) return;               /* Shift + step: a page of Move's */
    if (on) {
        int base = -1;
        for (int i = 0; i < s; i++) if (down[i] && clip[i]) { base = i; break; }
        down[s] = 1; untouched[s] = 0;
        if (base >= 0) { len[base] = s - base + 1; untouched[base] = 0; }
        else if (clip[s]) untouched[s] = 1;     /* seen on the device: turned off, whatever pads are held */
        else if (held) ins(s, held);
        else if (keeps_last && last) ins(s, last);
    } else {
        if (down[s] && untouched[s]) { step_gone(clip[s], 0); clip[s] = 0; len[s] = 0; }
        down[s] = 0;
    }
}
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
    for (int i = 0; i < 16; i++) clip[i] = 0, len[i] = down[i] = untouched[i] = 0;
    for (int i = 0; i < 128; i++) ccd[i] = 0;
    for (int t = 0; t < 4; t++) { T4[t].exists = 0; for (int i = 0; i < 16; i++) T4[t].clip[i] = 0, T4[t].len[i] = 0; }
    held = last = 0; exists = playing = start_in = sel = others = nudges = plays = own = nheard = nself = blind = other_beats = muted = starts = max_run = was = deaf = wrong_play = 0;
    for (int i = 0; i < 128; i++) synth[i] = meant[i] = 0, seq_end[i] = 0;
    for (int i = 0; i < 4096; i++) mail[i] = 0;
    forgets = cuts = wrong_cuts = nlate = 0;
    L = 3; D = 8; keeps_last = 1; rr = rw = 0; defer = nhw = gate = 0;
    P = move_plugin_init_v2(&H); P->create_instance("", "");
}
X void key(int st, int n, int v) { uint8_t *h = hw[nhw++]; h[0] = (uint8_t)(st >> 4); h[1] = (uint8_t)st; h[2] = (uint8_t)n; h[3] = (uint8_t)v; }
X void inj(int a, int b, int c, int d) { uint8_t m[4] = { (uint8_t)a, (uint8_t)b, (uint8_t)c, (uint8_t)d }; inject(m, 4); }
X void frame_step(void)
{
    F++;
    if (start_in && !--start_in) { playing = 1; t0 = F; starts++; }
    for (int i = 0; i < nlate; i++) out(late[i][0], late[i][1]);
    nlate = 0;
    for (int k = 0; k < 128; k++) if (seq_end[k] && (!playing || F >= seq_end[k])) { seq_end[k] = 0; if (!meant[k]) out(k, 0); }
    if (playing) {
        if ((F - t0) % 43 == 0) { int q = (int)((F - t0) / 43 % 16);
            for (int p = 0; p < 32; p++) if (clip[q] >> p & 1) { seq_end[36 + p] = F + (uint32_t)len[q] * 43 - 2; out(36 + p, 1); } }
        uint32_t e = F - t0; int s = (int)(e / 43 % 16);
        if (!own && (int)e > max_run) max_run = (int)e;
        if (e % 43 == 0 && !own) {
            if (clip[s] && nself < 64) selfstep[nself++] = s | muted << 8;
            if (others && s % 4 == 0 && !muted) other_beats++;
        }
    }
    if (F % 7 == 0) { pub.playing = playing; pub.exists = exists && !blind; pub.sel = sel; pub.beats = playing ? (double)(F - t0) / 172 : 0; }
    /* Schwung: our presses first, unless there is input now or was in the last two frames */
    if (nhw) defer = 0; else if (defer < 2) defer++; else { from_dsp = 1; while (rr != rw) mv(ring[rr++ % 256]); from_dsp = 0; }
    for (int i = 0; i < nhw; i++) {
        if (gate || hw[i][1] == 0xB0) mv(hw[i]);
        if (hw[i][1] != 0xB0 && !deaf) P->on_midi(0, hw[i] + 1, 3, 0);
    }
    nhw = 0;
    clock_out();
    int16_t a[256]; P->render_block(0, a, 128);
}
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
    case 15: return exists; case 16: return starts; case 17: return S.qr == S.qw && rr == rw; case 18: return max_run; case 20: return wrong_play; case 19: return i == sel ? exists : T4[i].exists;
    } return 0;
}
X void put_(int w, int i, int v)
{
    switch (w) {
    case 0: clip[i] = (uint32_t)v; if (v) exists = 1; len[i] = v != 0; break; case 1: L = v; break; case 2: D = v; break; case 3: keeps_last = v; break;
    case 4: go(v); break; case 5: others = v; break; case 6: playing = v; own = v; t0 = F; break; case 7: muted = v; break; case 8: gate = v; break;
    case 11: blind = v; break; case 12: known = v; break; case 13: deaf = v; break; case 15: vanish = v; break; case 14: T4[i].exists = v; T4[i].clip[0] = 1; T4[i].len[0] = 1; break;
    case 16: forgets = v; break;
    case 17: { mail[2048] = (uint8_t)(v ? 0x29 : 0x28); mail[2049] = (uint8_t)(v ? 0x90 : 0x80); mail[2050] = (uint8_t)i; mail[2051] = (uint8_t)v; break; }
    case 18: for (int k = 2048; k < 2056; k++) mail[k] = 0; meant[i] = v != 0; out(i, v != 0); break;
    case 9: exists = 0; for (int k = 0; k < 16; k++) clip[k] = 0, len[k] = 0; break; case 10: own = v; break;
    }
}
