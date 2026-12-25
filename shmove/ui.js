/*
 * SHMOVE v1.0.0 — plays a pad AND presses the next step button for you.
 *
 *   Pads           play + write to the next step; pads hit together = chord,
 *                  a pad hit while another is still down = next step. On a drum track
 *                  Move writes one drum at a time: see "drums" in src/shmove.c
 *                  Past the 16 steps it turns the page: Move adds a bar, up to 256 steps
 *   Right          rest (skip a step); with pads held: tie (one step longer)
 *   Left           back one step; the next pad replaces it (drum track: is added)
 *   Shift + arrow  a page (16 steps) further or back
 *   Loop           a tap: the loop ends where the little guy stands, and pads only play;
 *                  another tap: writing goes on. Held it is Move's own (with the
 *                  wheel: the length of the loop)
 *   Step button    Move's own (tap a step to remove it); writing goes on there
 *   Delete         Move's own (deletes the clip); writing goes back to step 1
 *   Track          Move's own; each track goes on at the step where you left it
 *   Back           turn SHMOVE off: straight back to normal Move
 *   Shift          Move's own, and shows Move's screen while held; after Shift + a
 *                  step until the next pad, or until Shift is tapped again
 *   Shift+step 13  Schwung's Tools menu, where Schwung allows it in a tool (turns SHMOVE off)
 *
 * Everything but the screen belongs to Move, lights included (Schwung's "co-run").
 * Pads and steps go straight from the hardware to Move and dsp.so only listens
 * to them, so SHMOVE adds nothing to the time between a pad and its sound. The
 * step presses are made in dsp.so (src/shmove.c). This file sets that up, passes
 * on the buttons dsp.so can't hear, and draws the screen.
 *
 * Move starts playing when a clip is created. So on opening, each track whose slot
 * has no clip gets an empty one from dsp.so before anything is played; then switching
 * tracks needs nothing. (After Delete, or on another empty slot, it's made there and
 * then.) Move runs for a moment each time: if other clips or the metronome would be
 * heard, its output is muted meanwhile.
 */

import * as os from 'os';
import {
    MidiCC, MoveBack, MovePlay, MoveRight, MoveLeft, MoveDelete, MoveShift
} from '/data/UserData/schwung/shared/constants.mjs';
import { announce } from '/data/UserData/schwung/shared/screen_reader.mjs';

const VERSION = '1.0.0';
const BUTTONS = 16;
const POLL_MS = 40;
const MODEL_MS = 100;
const SOON_MS = 500;               /* look at the set this often, and so long, after Delete or Track */
const SOON_EACH = 10;
const OPEN_MS = 2500;              /* longest time spent getting ready on opening... */
const EACH_MS = 5000;              /* ...and more for each track without a clip: a new set can be slow */
const LOAD_MS = 5000;              /* longest wait for Schwung to load dsp.so */
const RING_MS = 150;               /* what Move had started may ring this long after the stop */
const MUTE_MS = 3000;
const HOP_MS = 130;                /* the screen: one hop of the little guy */
const DRAW_MS = 25;                /* each time Schwung asks, which is about every 33 ms */
const MISSED_MS = 4000;           /* drums are added when there is room between the pads */
const IDLE_MS = 400;
const PAGE_MS = 600;               /* Move shows another page than dsp.so counted for this long: tell it */
const LOOP = 58, TAP_MS = 250;     /* Loop held for longer goes to Move, too... */
const SLOW_TAP_MS = 700;           /* ...but is still a tap, let go before this with nothing done */
const LEAVE_MS = 2500;             /* longest wait for the last presses to go out */
/* While one of these is down a pad or step is a Move shortcut, not a note:
 * Shift, Copy, Mute, Delete. Move gets them too, by button_passthrough. And Loop: see holdLoop(). */
const MODIFIERS = [49, 60, 88, MoveDelete];
/* Schwung's flags for "open this page now": a slot, Master FX, screen reader, settings, scenes. */
const PAGES = 0x01 | 0x02 | 0x10 | 0x40 | 0x2000;
const LOST = 400;                  /* turns of Schwung's loop without one for SHMOVE: about a second */
const FEATURES = '/data/UserData/schwung/config/features.json';
/* What Move's set looks like, and which page of steps Move shows, comes from one of Schwung's
 * own diagnostics: it writes what it reads of the set to MODEL while MODEL_ON exists, and
 * some logs. Since 1.12 host_get_move_info() tells about the clips as well, but not the page,
 * and without that steps could go in the wrong bar. So it only stands in when there is no MODEL.
 * MARK in that file says it is SHMOVE's, and which of the logs were there before. */
const MODEL_ON = '/data/UserData/schwung/move_model_on';
const MODEL = '/data/UserData/schwung/move_model.json';
const LOGS = ['/data/UserData/schwung/move_model.log', '/data/UserData/schwung/phase_model.log'];
const MARK = 'shmove';
const LATE_MS = 1500;              /* no MODEL this long after asking for it: do without */

let supported = false, missing = 'init';      /* what this Schwung lacks */
let armedAt = 0;
let armed = null;                  /* Schwung was asked to write MODEL: the logs to remove afterwards */
let loading = 0;                   /* Schwung loads dsp.so in the background, past init() */
let opening = 0;                   /* getting ready: Move doesn't have the pads yet */
let muted = 0, quietAt = 0;
let told = {};                     /* what dsp.so was last told */
let next = -1, empty = 0, busy = 0, stepHeld = 99, ready = 0, padDown = 0;
let playing = 0, marks = 0, track = 9, shortcut = 0, missed = 0;      /* what it last said */
let lacks = 0, first = 0, count = BUTTONS, shown = 0, full = 0, paused = 0, until = 0;
let loopAt = 0, loopHeld = false, loopOther = false, loopSteps = 0;
let troubleUntil = 0;
let grid = { bar: BUTTONS, triplet: 0 }, offAt = 0;
const modsDown = new Set();
let polledAt = 0, modelAt = 0, soonUntil = 0;
let madeOn = -1;                   /* the track a clip was made on, until it has been seen there */
let tour = null, home = -1, went = -1;        /* on opening: the tracks to get ready, the one to end on */
let leaving = 0, left = false;
let gestures = null;               /* Schwung's settings, to put back on leaving */
let beyond = false;                /* a track past 4: Schwung doesn't tell dsp.so which one */
let spoken = '', speakStep = false;           /* for the screen reader */
let schwungFlags = null, flagsHere = null, turns = 0;     /* see watchPages() */

const owed = new Map();
function tell(key, v) {
    owed.delete(key);
    return host_module_set_param_blocking(key, String(v), 100);
}
/* A button let go, or a tap of Loop: without it something would stay held. So it is sent
 * until it gets through, before anything else. Each of these can safely arrive twice. */
function tellSurely(key, v) { if (!tell(key, v)) owed.set(key, v); }
function tellOwed() { for (const [key, v] of [...owed]) tellSurely(key, v); }
/* Tried again on the next tick if it didn't get through. */
function tellNew(key, v, t = '') { return told[key + t] !== v && tell(key, v) && (told[key + t] = v, true); }
function tellIfNew(key, v, t) { tellNew(key, v, t); }
function forget(path) { try { os.remove(path); } catch (e) { /* not there: nothing to do */ } }

/* 2 = Shift alone: with a pad it selects a drum. */
function modsHeld() { return modsDown.size === 1 && modsDown.has(MoveShift) ? 2 : +(modsDown.size > 0); }

/* In Session view and Set Overview (1, 3) the pads are clips and sets. */
function padsAreNotes() {
    const mode = typeof shadow_get_move_ui_mode === 'function' ? shadow_get_move_ui_mode() : 0;
    return mode !== 1 && mode !== 3 && !beyond;
}

function poll() {
    const s = String(host_module_get_param('state') || '').split(' ').map(Number);
    if (s.length < 19) return false;
    /* The step button to light, and those to be given back to Move: see "the light" in dsp.so. */
    for (let i = 19; i + 2 < s.length; i += 3) move_midi_internal_send([0x09, 0x90 | s[i + 1], 16 + s[i], s[i + 2]]);
    if (s[8] !== track) {
        soonUntil = Date.now() + SOON_MS; modelAt = 0;
        if (moveScreen && !modsDown.size) showMove(false);
    }
    if (s[18]) { trouble = 'loop end not exact'; troubleUntil = Date.now() + 4000; }
    [next, empty, busy, stepHeld, ready, padDown, playing, marks, track, shortcut, missed, lacks, first, count, shown, full, paused, until] = s;
    return true;
}

function info() {
    const m = typeof host_get_move_info === 'function' ? host_get_move_info() : undefined;
    return m && m.valid ? m : null;
}
const tells = m => !!m && m.tracks.length > 0 && 'slots' in m.tracks[0];

function arm() {
    if (armed || typeof host_write_file !== 'function') return;
    const has = path => typeof host_file_exists === 'function' && !!host_file_exists(path);
    armed = [];
    armedAt = Date.now();
    let before = has(MODEL_ON) ? String(host_read_file(MODEL_ON) || '') : null;
    if (before !== null && !before.startsWith(MARK)) return;        /* someone else's: nothing to clean up */
    if (before === null) before = MARK + LOGS.map(f => has(f) ? ' kept' : ' new').join('');
    /* (otherwise SHMOVE never got to clean up: Move lost its power) */
    armed = [MODEL_ON, MODEL, ...LOGS.filter((f, i) => before.split(' ')[i + 1] === 'new')];
    forget(MODEL);                              /* an old one would be out of date */
    host_write_file(MODEL_ON, before);
}
function disarm() {
    if (armed) armed.forEach(forget);
    armed = null;
}
arm();                             /* it takes Schwung up to a second */

/* The same as MODEL, as far as it is used here. */
function fromInfo(m) {
    if (m.tracks.some(t => !t.slots)) return { valid: 0 };
    return {
        valid: 1, selected_track: m.selectedTrack < 0 ? 4 : m.selectedTrack,        /* past the four it knows */
        metronome: m.metronomeOn, ts: [m.tsUpper, m.tsLower], step_triplet: m.stepTriplet, step_beats: m.stepBeats,
        tracks: m.tracks.map(t => ({
            mode: t.launchState, playing_slot: t.currentSlot, drum_rack: t.drumRack,
            slots: t.slots.map((s, i) => s && { slot: i, loop_on: s.loopOn, loop: [s.loopStart, s.loopEnd], region: [s.regionStart, s.regionEnd] })
                .filter(s => s)
        }))
    };
}

function model() {
    try {
        /* a fader all the way down is written as -inf, which isn't JSON */
        return JSON.parse(host_read_file(MODEL).replace(/-?\b(inf|nan)\b/g, 'null'));
    } catch (e) { /* not there (yet) */ }
    const known = Date.now() - armedAt > LATE_MS ? info() : null;
    return tells(known) ? fromInfo(known) : null;
}

/* What Move has selected, or null when not known (yet). */
function look() {
    try {
        const m = model(), sel = m.selected_track;
        if (m.valid) beyond = sel > 3;
        if (!m.valid || !m.tracks[sel] || (track < 4 && sel !== track)) return null;      /* not up to date */
        const none = m.tracks.map(t => +(t.playing_slot < 0 ? t.mode === 2 || !t.slots.length :
            !t.slots.some(s => s.slot === t.playing_slot)));          /* a slot can be current and empty */
        /* The grid: steps in a bar. Not known, or not whole: as with sixteenths in 4/4. */
        const per = m.ts[0] * 4 / m.ts[1] / m.step_beats, ok = per >= 1 && Math.abs(per - Math.round(per)) < 0.01;
        const bar = ok ? Math.round(per) : BUTTONS, triplet = ok && m.step_triplet ? 1 : 0;
        const steps = beats => ok && beats >= 0 ? Math.round(beats / m.step_beats) : null;
        const clips = m.tracks.map(t => t.slots.find(s => s.slot === t.playing_slot));
        return {
            track: sel, bar, triplet, step: m.step_beats,
            ends: clips.map(c => c && c.loop ? (c.loop_on ? c.loop : c.region)[1] : null),
            at: clips.map(c => c ? steps(c.scroll) : null),         /* the first step it shows; only MODEL has it */
            length: clips.map(c => c && c.loop ? steps((c.loop_on ? c.loop : c.region)[1]) : null),
            noClip: none[sel],
            four: none.length === 4,            /* with more, the Track buttons can mean others */
            empties: none.reduce((bits, e, i) => bits | e << i, 0),
            drums: m.tracks.reduce((bits, t, i) => bits | (t.drum_rack === 1) << i, 0),
            /* beats in the longest clip that plays: no note lasts longer */
            loop: Math.ceil(Math.max(0, ...m.tracks.flatMap(t => t.slots.filter(s => s.slot === t.playing_slot && s.loop)
                .map(s => { const [from, to] = s.loop_on ? s.loop : s.region; return to - from; })))) || 0,
            heard: m.metronome !== 0 || m.tracks.some((o, i) => i !== sel && !none[i] && !(tour && tour.done.has(i))),
            /* the last step of the first page; step 9 where that may be off the grid */
            far: ok ? Math.min(bar, triplet ? 12 : BUTTONS) - 1 : 8
        };
    } catch (e) { return null; }
}

function mute(on) {
    if (!!muted === on || typeof host_mute_move_audio !== 'function') return;
    muted = on ? Date.now() : 0;
    quietAt = 0;
    host_mute_move_audio(on ? 1 : 0);
}
function watchMute(now) {
    if (!muted) return;
    if (tour && now - muted < MUTE_MS) return;
    if (!busy && !quietAt) quietAt = now;
    if (padDown || (quietAt && now - quietAt > RING_MS) || now - muted > MUTE_MS) mute(false);
}

/* dsp.so counts the pages it turns. Should Move show another one, that is the right one. */
function watchPage(at) {
    const now = Date.now();
    if (at === null || at === undefined || at > 1023 || at === shown || opening) offAt = 0;
    else if (!offAt) offAt = now;
    else if (now - offAt > PAGE_MS && tell('page', track * 1024 + at)) offAt = 0;
}

function pass(seen) {
    tellIfNew('drums', seen.drums);
    tellIfNew('empties', seen.empties);
    tellIfNew('loop', seen.loop);
    if (!busy && tellNew('grid', seen.bar * 2 + seen.triplet)) {
        grid = seen;
        for (const k of Object.keys(told)) if (/^(page|length)\d/.test(k)) delete told[k];
    }
    if (told.grid === seen.bar * 2 + seen.triplet) seen.at.slice(0, 4).forEach((at, t) => {
        if (!(seen.length[t] > 0)) delete told['length' + t];
        else tellIfNew('length', t * 1024 + Math.min(1023, seen.length[t]), t);
        if (opening && at !== null && at < 1024) tellIfNew('page', t * 1024 + at, t);
    });
    loopSteps = seen.length[seen.track] || 0;
    watchPage(seen.at[seen.track]);
    if (madeOn !== seen.track) delete told.made;
    else if (!seen.noClip) tellIfNew('made', seen.track);
}

function freeLoop() {
    if (loopHeld) tellSurely('loopkey', 0);
    loopHeld = false;
    loopAt = 0;
}
/* Loop goes to Move only once it is held, or used with another button. */
function holdLoop() {
    if (!loopAt || loopHeld) return;
    modsDown.add(LOOP);
    tellIfNew('mods', modsHeld());                          /* first, so no step is pressed with it */
    loopHeld = tell('loopkey', 1);
    if (!loopHeld) modsDown.delete(LOOP);
}
function loopButton(down) {
    if (down) {
        loopAt = Date.now();
        loopHeld = false;
        loopOther = modsDown.size > 0;
        if (loopOther) holdLoop();
        return;
    }
    if (!loopAt) return;
    if (loopHeld) {
        tellSurely('loopkey', padsAreNotes() && !opening && !loading && !loopOther && Date.now() - loopAt < SLOW_TAP_MS ? 2 : 0);
        modsDown.delete(LOOP);
        poll();
    }
    else if (padsAreNotes() && !opening && !loading) { tellSurely('pause', +!paused); poll(); }
    loopAt = 0;
    loopHeld = false;
}

function prepare(now, seen) {
    if (!seen.noClip && !busy) madeOn = -1;
    if (busy || !seen.noClip || seen.track === madeOn || (muted && !tour)) return false;
    poll();
    if (playing || ready < (seen.heard && !opening ? 2 : 1)) return false;
    if (seen.heard) mute(true);
    delete told.made;
    tell('prep', seen.far);
    madeOn = seen.track;
    ready = 0; busy = 1; polledAt = now;
    return true;
}

/* While a tool is open, Schwung still acts on Track and Menu: one press opens its
 * own pages in place of the tool, or hides it. SHMOVE needs both buttons to be just
 * Move's. Only the live settings are changed, not the saved ones, and not while Shift
 * is down: so step 13 lights up and opens the Tools menu as it does everywhere else. */
function quietGestures() {
    if (gestures || typeof stay_in_shadow_set_shm !== 'function' || typeof shadow_ui_trigger_set_shm !== 'function') return;
    gestures = [stay_in_shadow_get(), shadow_ui_trigger_get()];
    try {
        /* Better the saved ones, read as Schwung does: the live ones may be left over from a crash. */
        const saved = JSON.parse(host_read_file(FEATURES)), mode = ['long_press', 'shift_vol', 'both'].indexOf(saved.shadow_ui_trigger);
        gestures = [saved.stay_in_shadow !== false, mode >= 0 ? mode : saved.long_press_shadow === false ? 1 : 2];
    } catch (e) { /* no such file: the live ones it is */ }
    stay_in_shadow_set_shm(0);
    trackIsMoves(true);
}
function trackIsMoves(on) {
    if (gestures) shadow_ui_trigger_set_shm(on ? 1 : gestures[1]);      /* 1 = only together with Shift + volume */
}
function restoreGestures() {
    if (!gestures) return;
    stay_in_shadow_set_shm(gestures[0] ? 1 : 0);
    trackIsMoves(false);
    gestures = null;
}

/* Some shortcuts open a Schwung page on top of a tool without closing it. The tool then
 * runs on with no screen and no Back button, and what it changed stays changed. Schwung
 * asks for its page flags on every turn of its loop, also when a tool's own tick() is no
 * longer called, so that is where SHMOVE turns itself off: before such a page opens, or
 * when it finds it has been left out for a second. */
function watchPages() {
    if (flagsHere || typeof shadow_get_ui_flags !== 'function') return;
    schwungFlags = shadow_get_ui_flags;
    turns = 0;
    flagsHere = function () {
        const flags = schwungFlags();
        try {
            const lost = ++turns > LOST;
            if (flags & PAGES || lost) {
                /* Schwung may have put the tool away itself, without onUnload(). */
                const st = keepMask ? shadow_corun_state() : null;
                if (keepMask && (!st || st.target !== CORUN_TARGET_MOVE_NATIVE)) unload();
                else {
                    host_exit_module();
                    if (lost && !(flags & PAGES)) shadow_request_exit();
                }
            }
        } catch (e) { unwatchPages(); restoreGestures(); }
        return flags;
    };
    globalThis.shadow_get_ui_flags = flagsHere;
}
function unwatchPages() {
    if (flagsHere && globalThis.shadow_get_ui_flags === flagsHere) globalThis.shadow_get_ui_flags = schwungFlags;
    flagsHere = null;
}

function leave() {
    leaving = Date.now();
    announce('SHMOVE off');
    if (!supported) return;
    freeLoop();
    tellSurely('on', 0);
    if (keepMask && shadow_corun_state()) showMove(true);           /* don't wait with that */
}

globalThis.init = function () {
    told = {}; owed.clear(); modsDown.clear();
    next = -1; empty = 0; busy = 0; stepHeld = 99; ready = 0; padDown = 0;
    playing = 0; marks = 0; track = 9; missed = 0; lacks = 0; first = 0; count = BUTTONS; shown = 0; full = 0; paused = 0; until = 0; loopAt = 0; loopHeld = false; loopSteps = 0; troubleUntil = 0; offAt = 0; grid = { bar: BUTTONS, triplet: 0 }; missedAt = 0; keepMask = 0; moveScreen = false; trouble = ''; shortcut = 0; drawnAt = 0; hopAt = 0; at = 0; from = 0;
    muted = 0; quietAt = 0; soonUntil = 0; madeOn = -1; tour = null; home = -1; went = -1;
    beyond = false; spoken = ''; speakStep = false;
    polledAt = 0; modelAt = 0; leaving = 0; left = false;
    missing = typeof shadow_corun_begin_cede !== 'function' ? 'corun_begin_cede' :
        typeof shadow_corun_set_led_cede_mask !== 'function' ? 'corun_led_mask' :
        typeof host_module_set_param_blocking !== 'function' ? 'set_param_blocking' : '';
    supported = !missing;
    watchPages();
    if (!supported) return;
    arm();
    quietGestures();
    loading = Date.now();
    opening = 0;
};

function share() {
    opening = 0;
    /* Move gets everything but these. The ones it also needs are passed through. */
    const all = CORUN_GRP_OLED | CORUN_GRP_PADS | CORUN_GRP_STEPS | CORUN_GRP_JOG |
        CORUN_GRP_TRACK_BUTTONS | CORUN_GRP_KNOBS | CORUN_GRP_MASTER | CORUN_GRP_SHIFT |
        CORUN_GRP_BACK | CORUN_GRP_MENU | CORUN_GRP_TOUCH | CORUN_GRP_MUTE |
        CORUN_GRP_TRANSPORT | CORUN_GRP_EDIT | CORUN_GRP_NAV;
    const keep = CORUN_GRP_NAV_LEFT | CORUN_GRP_NAV_RIGHT | CORUN_GRP_BACK | CORUN_GRP_PLAY |
        CORUN_GRP_SHIFT | CORUN_GRP_LOOP | CORUN_GRP_COPY | CORUN_GRP_MUTE | CORUN_GRP_DELETE;
    shadow_corun_begin_cede(CORUN_TARGET_MOVE_NATIVE, 0, all & ~keep, CORUN_F_OWN_BACK);
    shadow_corun_set_led_cede_mask(all);        /* every light is Move's */
    const st = shadow_corun_state();
    keepMask = st ? st.keep_mask : 0;
    showMove(false);
    tellIfNew('on', 1);
}

/* What the screen says, for the screen reader. Not the steps you play: only where you
 * are after a track change or an arrow. */
function speak(text) {
    const status = !padsAreNotes() ? 'Paused' : paused ? 'Jam' + (loopSteps && !until ? ', loop of ' + loopSteps + ' steps' : '') : full ? 'All steps full' : '';
    const now = text || (track < 4 ? 'Track ' + (track + 1) : 'Ready') + (status ? ', ' + status : '');
    if (now === spoken && !speakStep) return;
    const first = !text && !spoken.startsWith('Track') && !spoken.startsWith('Ready');
    const arrow = speakStep && !first;
    spoken = now;
    speakStep = false;
    if (typeof tts_get_enabled === 'function' && !tts_get_enabled()) return;
    announce(text || (first ? 'SHMOVE on. ' + (trouble ? trouble + '. ' : '') : '') +
        (arrow ? 'Step ' + (next + 1) : now + (status ? '' : ', step ' + (next + 1))));
}

function say(a, b) {
    speak(a + (b ? ', ' + b : ''));
    clear_screen();
    print(2, 4, 'SHMOVE ' + VERSION, 1);
    print(2, 24, a, 1);
    if (b) print(2, 36, b, 1);
}

/* ---------- the screen ---------- */
/* Rows of pixels, leftmost bit first. */
const TITLE = [                                 /* S H M O V E, 5 x 7 */
    [0x0F, 0x10, 0x10, 0x0E, 0x01, 0x01, 0x1E], [0x11, 0x11, 0x11, 0x1F, 0x11, 0x11, 0x11],
    [0x11, 0x1B, 0x15, 0x15, 0x11, 0x11, 0x11], [0x0E, 0x11, 0x11, 0x11, 0x11, 0x11, 0x0E],
    [0x11, 0x11, 0x11, 0x11, 0x11, 0x0A, 0x04], [0x1F, 0x10, 0x10, 0x1E, 0x10, 0x10, 0x1F]];
const GUY = [0x1FC, 0x3FE, 0x376, 0x376, 0x3FE, 0x306, 0x3FE, 0x1FC];           /* 11 wide */
const LEGS = [[0x18C, 0x306], [0x0D8, 0x0D8], [0x306, 0x603]];                  /* stand, step, jump */
const NOTE = [0x06, 0x05, 0x04, 0x0C, 0x1C, 0x18];                              /* 5 wide */
const GROUND = 45;

let keepMask = 0;                  /* the co-run mask, needed to swap screens */
let moveScreen = false;            /* Move's screen instead of this one */
let trouble = '';                  /* opening didn't go as planned: shown instead of the help line */
let drawn = '';                    /* what the screen shows: redrawn at once if that changes */
let drawnAt = 0, hopAt = 0, at = 0, from = 0, missedAt = 0, page = 0;
let landed = false, guyX = 0, guyY = 0, leftX = null, leftY = 0;

function showMove(on) {
    moveScreen = on;
    drawnAt = 0;
    if (typeof shadow_corun_overlay === 'function') shadow_corun_overlay(on ? 0 : 1, keepMask);
}

function sprite(rows, width, x, y, size) {
    rows.forEach((bits, r) => {
        for (let c = 0; c < width; c++) if (bits >> (width - 1 - c) & 1) fill_rect(x + c * size, y + r * size, size, size, 1);
    });
}

/* A little guy on the steps of the page that is being written. He stands where the next note goes; steps
 * written since SHMOVE was opened are solid, those that miss a drum are half empty. */
function draw(now) {
    if (page !== first) { page = first; from = at = Math.max(0, next); hopAt = now; leftX = null; }        /* hops on the spot */
    else if (next >= 0 && next !== at) { from = at; at = next; hopAt = now; leftX = guyX; leftY = guyY; }        /* from wherever he is */
    const looped = paused ? until || loopSteps : 0;         /* where the loop ends, or is about to */
    const shows = [looped, paused, full, marks, first, count, track, trouble].join();
    if (shows !== drawn) { drawn = shows; drawnAt = 0; }
    const hop = Math.min(1, (now - hopAt) / HOP_MS), hopping = hop < 1;
    if (moveScreen || now - drawnAt < (hopping || !landed ? DRAW_MS : IDLE_MS)) return;
    drawnAt = now;
    landed = !hopping;                                      /* or he would hang in the air until the next picture */
    if (!lacks || padDown) missedAt = 0; else if (!missedAt) missedAt = now;
    const late = missedAt && now - missedAt > MISSED_MS, lacking = late ? missed : 0;         /* not while it's just being written */
    clear_screen();
    TITLE.forEach((rows, i) => sprite(rows, 5, 1 + i * 12, 1, 2));
    const status = opening || loading ? 'LOADING' : !padsAreNotes() ? 'PAUSED' : paused ? 'JAM' : full ? 'FULL' : 'STEP ' + (at + 1);
    if (track < 4) print(80, 0, 'TRACK ' + (track + 1), 1);
    print(80, track < 4 ? 9 : 5, status, 1);
    if (looped) print(80, 18, 'LOOP ' + looped, 1);
    else if (at >= grid.bar || first) print(80, 18, 'BAR ' + (Math.floor((full ? at - 1 : at) / grid.bar) + 1), 1);
    const column = k => { const i = Math.max(0, Math.min(k - first, count - 1)); return grid.triplet ? i + Math.floor(i / 3) : i; };      /* as Move's buttons */
    for (let i = 0; i < count; i++) {
        const x = column(first + i) * 8;
        if (looped && first + i >= looped) { fill_rect(x + 2, GROUND + 6, 3, 1, 1); continue; }       /* past the end */
        if (marks >> i & 1 && !(lacking >> i & 1)) fill_rect(x, GROUND, 7, 7, 1); else draw_rect(x, GROUND, 7, 7, 1);
        if (lacking >> i & 1) fill_rect(x, GROUND + 4, 7, 3, 1);
    }
    /* When jamming he is on the last step at most, never past the end. */
    const stand = k => looped ? Math.min(k, looped - 1) : k, spot = k => column(stand(k)) * 8 - 2;
    const here = !looped || looped > first;
    const to = spot(at), start = leftX === null ? to : leftX;
    guyX = start + (to - start) * hop;
    guyY = leftX === null ? Math.sin(hop * Math.PI) * 10 : leftY * (1 - hop) + Math.sin(hop * Math.PI) * (10 - leftY / 2);
    const x = Math.max(0, Math.min(117, Math.round(guyX))), y = GROUND - 11 - Math.round(guyY);
    if (here) sprite(GUY, 11, x, y, 1);
    if (here) sprite(LEGS[hopping ? 2 : Math.floor(now / IDLE_MS) % 2], 11, x, y + 8, 1);
    if (hopping && at > from && from >= first && marks >> from - first & 1) sprite(NOTE, 5, column(from) * 8 + 1, GROUND - 8 - Math.round(hop * 14), 1);
    print(1, 55, trouble || (late ? 'STEP ' + lacks + (lacks > 99 ? ' MISSED DRUM' : ' MISSED A DRUM') : paused ? 'LOOP:write  BACK:exit' : 'LOOP:jam  BACK:exit'), 1);
}

/* On opening the clips are made before Move gets the pads, so no pad can be early. */
function open(now) {
    const seen = look();
    if (beyond) { share(); return; }
    if (seen) pass(seen);
    if (now - opening > OPEN_MS + (tour ? tour.done.size * EACH_MS : 0)) {
        trouble = !seen ? "can't see the clip" : 'T' + (seen.track + 1) + (went >= 0 && went !== seen.track ? " didn't switch" :
            seen.noClip ? ' got no clip' : " didn't stop");
        if (home >= 0 && track !== home) tell('track', home);
        tour = null;
        share();
        return;
    }
    if (!seen || busy || (muted && !tour)) return;
    if (!tour) {
        if (home < 0 && !playing && padsAreNotes()) { home = seen.track; tour = { done: new Set() }; }
        else { share(); return; }
    }
    if (seen.noClip && !tour.done.has(seen.track)) {
        if (prepare(now, seen)) tour.done.add(seen.track);
        return;
    }
    const go = [0, 1, 2, 3].find(t => seen.four && seen.empties >> t & 1 && !tour.done.has(t));
    if (go !== undefined || seen.track !== home) {
        const to = go !== undefined ? go : home;
        if (went !== to && tell('track', to)) went = to;
        return;
    }
    tour = null;                                /* all done: once the sound is back on, share() */
}

globalThis.tick = function () {
    const now = Date.now();
    turns = 0;
    if (!supported && !leaving) { say('Schwung is missing', missing); return; }
    if (loading && !leaving) {
        if (!poll()) {
            if (now - loading > LOAD_MS) say("dsp.so didn't load", 'install again');
            else draw(now);
            return;
        }
        loading = 0;
        opening = now;
    }
    if (supported && now - polledAt >= (muted || opening ? 0 : now < soonUntil ? SOON_EACH : POLL_MS)) { polledAt = now; poll(); }
    tellOwed();
    watchMute(now);
    if (leaving) {
        if (left || (supported && now - leaving < LEAVE_MS && ((owed.size && !loading) || busy || polledAt <= leaving))) return;
        left = true;
        host_exit_module();                     /* ends in Schwung's Tools menu... */
        if (typeof shadow_request_exit === 'function') shadow_request_exit();     /* ...so go on to Move */
        return;
    }
    /* Shift + Track hides Schwung, whatever is open in it. */
    if (typeof shadow_get_display_mode === 'function' && shadow_get_display_mode() === 0) { leave(); return; }
    tellIfNew('notes', +padsAreNotes());
    tellIfNew('mods', modsHeld());
    if (moveScreen && padDown && !modsDown.size) showMove(false);
    if (trouble && troubleUntil && now > troubleUntil) { trouble = ''; troubleUntil = 0; }
    if (loopAt && now - loopAt > TAP_MS) holdLoop();
    draw(now);
    if (opening) { open(now); return; }
    speak();
    tellIfNew('on', 1);
    if (now - modelAt >= (now < soonUntil || until ? SOON_EACH : MODEL_MS)) {
        modelAt = now;
        const seen = look();
        if (seen) pass(seen);
        if (seen && !busy && !prepare(now, seen) && seen.noClip !== empty) tell('empty', seen.track * 2 + seen.noClip);
    }
};

globalThis.onMidiMessageInternal = function (data) {
    if (!data || leaving || (data[0] & 0xF0) !== MidiCC) return;
    const cc = data[1], down = data[2] > 0;
    if (cc === MoveBack) {
        if (down) leave();
        return;
    }
    if (!supported) return;
    if (!loading) tellIfNew('notes', +padsAreNotes());       /* the view may have changed just now */
    if (cc === MoveLeft || cc === MoveRight) {
        const shift = modsDown.size === 1 && modsDown.has(MoveShift);
        if (down) tell(cc === MoveLeft ? 'left' : 'right', 1 + shift);
        else tellSurely(cc === MoveLeft ? 'left' : 'right', 0);
        if (down && (shift || !modsDown.size)) { poll(); speakStep = true; }
    }
    else if (cc === MovePlay) { if (down) tell('play', 1); }
    else if (cc === LOOP) { loopButton(down); tellIfNew('mods', modsHeld()); }
    else if (MODIFIERS.includes(cc)) {
        if (down) { loopOther = true; holdLoop(); }
        if (down) modsDown.add(cc); else modsDown.delete(cc);
        if (cc === MoveShift) {
            trackIsMoves(!down);
            if (down && !opening && !loading) showMove(true);
            else if (moveScreen) { poll(); if (!shortcut) showMove(false); }
        }
        if (cc === MoveDelete) { tellSurely('delete', +down); if (!down) soonUntil = Date.now() + SOON_MS; }
        tellIfNew('mods', modsHeld());
    }
};

globalThis.onMidiMessageExternal = function () {};

function unload() {
    unwatchPages();
    restoreGestures();
    if (!supported) return;
    /* Closed from outside in the middle of a press: let go of it for dsp.so. */
    if (!left) {
        const held = loopHeld;
        freeLoop();
        tell('on', 0);
        tell('lights', 1);
        poll();
        if (held) move_midi_inject_to_move([0x0B, 0xB0, LOOP, 0]);
        if (stepHeld < BUTTONS) move_midi_inject_to_move([0x08, 0x80, 16 + stepHeld, 0]);
    }
    mute(false);
    disarm();
}
globalThis.onUnload = unload;
