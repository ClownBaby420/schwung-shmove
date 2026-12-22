/* node tests/test.mjs sim.wasm path/to/schwung/src/  -- real ui.js + real dsp + a model of Move */
import fs from 'fs'; import assert from 'assert'; import os from 'os';
const mod=new WebAssembly.Module(fs.readFileSync(process.argv[2])), imports={};
for(const i of WebAssembly.Module.imports(mod))(imports[i.module]??={})[i.name]=()=>0;
const W=new WebAssembly.Instance(mod,imports).exports; W._initialize?.();
const R=process.argv[3], C=fs.readFileSync(R+'host/shadow_constants.h','utf8'), here=new URL('../shmove/',import.meta.url).pathname;
const G={}; for(const m of C.matchAll(/#define (CORUN_GRP_\w+)\s+\((1u << (\d+))\)/g)) G[m[1]]=2**+m[3];
G.CORUN_GRP_TRANSPORT=G.CORUN_GRP_PLAY|G.CORUN_GRP_REC|G.CORUN_GRP_SAMPLE|G.CORUN_GRP_LOOP;
G.CORUN_GRP_NAV=G.CORUN_GRP_NAV_UP|G.CORUN_GRP_NAV_DOWN|G.CORUN_GRP_NAV_LEFT|G.CORUN_GRP_NAV_RIGHT;
G.CORUN_GRP_EDIT=G.CORUN_GRP_COPY|G.CORUN_GRP_DELETE|G.CORUN_GRP_UNDO|G.CORUN_GRP_CAPTURE;
Object.assign(globalThis,G,{CORUN_TARGET_MOVE_NATIVE:2,CORUN_F_OWN_BACK:1});
const PASS=JSON.parse(fs.readFileSync(here+'module.json')).capabilities.button_passthrough;
const ON='/data/UserData/schwung/move_model_on', FR=1280/441;
let T=1e6,F=0; Date.now=()=>Math.floor(T);
const mem=()=>new Uint8Array(W.memory.buffer,W.mem(),256);
let speech=[],tts=true,extra=0,flags=0,features=null,screen,draws=0,view,display,stay=true,trig=2;const fb=new Uint8Array(128*64);let cede,led,exits,mode,files,onAt,readyAt=0,lost=0,said,json,triplet,noModel,muteLog,mutedNow,modelTold;
const get=(w,i=0)=>W.get(w,i), put=(w,i,v)=>W.put_(w,i,v);
globalThis.files_rm=f=>files.delete(f);
Object.assign(globalThis,{clear_screen(){said='';fb.fill(0)},fill_rect(x,y,w,h){draws++;for(let j=y;j<y+h;j++)for(let i=x;i<x+w;i++){assert(Number.isInteger(i)&&Number.isInteger(j)&&i>=0&&i<128&&j>=0&&j<64,'off screen '+i+','+j);fb[j*128+i]=1}},draw_rect(x,y,w,h){fill_rect(x,y,w,1);fill_rect(x,y+h-1,w,1);fill_rect(x,y,1,h);fill_rect(x+w-1,y,1,h)},
 shadow_corun_state:()=>cede==null?null:{keep_mask:4242,target:2,id:0},shadow_corun_overlay(on,k){assert.equal(k,4242);screen=on},print(x,y,s){said+=s+' '},host_exit_module(){exits++;view='tools';cede=null;onUnload()},host_send_screenreader(t){if(display===1)speech.push(t)},tts_get_enabled:()=>tts,shadow_request_exit(){hide()},shadow_get_display_mode:()=>display,
 stay_in_shadow_get:()=>stay,stay_in_shadow_set_shm(v){stay=!!v},shadow_ui_trigger_get:()=>trig,shadow_ui_trigger_set_shm(v){trig=v},shadow_get_move_ui_mode:()=>mode,
 host_module_set_param_blocking(k,v){assert.equal(typeof v,'string');if(F<readyAt||(lost&&F%2))return false;if(k==='prep')modelTold++;const b=new TextEncoder().encode(k+'\0'+v+'\0');mem().set(b);W.param();return true},
 host_module_get_param(){if(F<readyAt||(lost&&F%3===0))return null;const n=W.state();return new TextDecoder().decode(mem().slice(0,n))},
 host_mute_move_audio(f){mutedNow=f;put(7,0,f);muteLog.push([T,f])},
 host_write_file(f){files.add(f);onAt=F+300},host_read_file:f=>f.includes('features')?features:json,
 shadow_get_ui_flags:()=>flags,
 shadow_corun_begin_cede(t,i,c,f){assert.equal(t,2);assert.equal(f,1);cede=c;screen=0;put(8,0,1)},shadow_corun_set_led_cede_mask(c){led=c},
 move_midi_internal_send(){assert.fail('a light was changed')},move_midi_inject_to_move(p){W.inj(...p)}});
files=new Set();
const tmp=os.tmpdir()+'/shm_ui_'+process.pid+'.mjs';
fs.writeFileSync(tmp,fs.readFileSync(here+'ui.js','utf8').replaceAll('/data/UserData/schwung/shared/',R+'shared/').replace("import * as os from 'os';","const os={remove(f){files_rm(f)}};"));
await import(tmp); fs.unlinkSync(tmp);

let maxOpen=0,refs=0;let others=0,phase=0,opened=0;
const frame=()=>{F++;T+=FR;W.frame_step();
 if(F%7===phase%7&&files.has(ON)&&F>=onAt&&!noModel){const s=get(14),e=get(13);json='{"master_db":-inf,'+JSON.stringify({valid:1,metronome:0,playing:get(12),ts:[4,4],step_triplet:triplet,selected_track:extra||s,
  tracks:[0,1,2,3].map(i=>i===s?(e?{mode:1,playing_slot:0,slots:[{slot:0,region:[0,4],loop:[0,4],loop_on:1}]}:(refs?{mode:1,playing_slot:0,slots:[{slot:3}]}:{mode:2,playing_slot:-1,slots:[]})):others||get(19,i)?{mode:1,playing_slot:0,slots:[{slot:0,region:[0,4],loop:[0,4],loop_on:1}]}:(refs?{mode:1,playing_slot:0,slots:[{slot:3}]}:{mode:2,playing_slot:-1,slots:[]})).concat(extra?[{mode:2,playing_slot:-1,slots:[]}]:[])}).slice(1)}
 /* tick() in shadow_ui.js: first the pages it was asked to open, then the tool, if that is still in view */
 const fl=shadow_get_ui_flags();if(fl){if(fl&0x80&&view==='tool'){host_exit_module()}view=fl&0x80?'tools':'page';flags=0}
 if(view==='tool')tick()};
const hide=()=>{display=0;put(13,0,1)};
const run=ms=>{for(let i=0;i<ms/FR;i++)frame()};
const key=(st,n,v)=>W.key(st,n,v);
const cc=(n,v)=>{if(PASS.includes(n)||!display)key(0xB0,n,v);if(display&&view==='tool')onMidiMessageInternal([0xB0,n,v])};
/* What Schwung 1.9.4 does with Track and Menu on top of handing them to Move (schwung_shim.c, tick() in shadow_ui.js) */
const holds=()=>trig!==1;
const track=(ms=60,shift=0,n=0)=>{key(0xB0,43-n,127);if(stay&&display&&!shift)flags|=1;if(shift)hide();run(ms);key(0xB0,43-n,0);if(holds()&&display&&(ms>500||!stay))hide();run(60)};
const menu=(ms=60)=>{run(ms);if(holds()&&display){if(ms>500)flags|=2;else hide()}run(60)};
/* Shift, with step s pressed halfway if given; vol: with the volume knob touched as well */
const shift=(s,vol,ms=60)=>{cc(49,127);run(40);lit=holds()||vol;if(s!=null){key(0x90,16+s,127);if(s===12&&lit){flags|=0x80;display=1}if(s===1&&vol)flags|=0x40;run(ms);key(0x80,16+s,0);if(s===1&&!vol&&ms>500&&holds())flags|=0x40}run(40);cc(49,0);run(60)};let lit;
const on=p=>{key(0x90,68+p,100);frame()},off=p=>{key(0x80,68+p,0);frame()},pad=p=>{on(p);run(120);off(p);run(150)};
const btn=(n,ms=60)=>{cc(n,127);run(ms);cc(n,0);run(60)},stepb=(s,ms=60)=>{key(0x90,16+s,127);run(ms);key(0x80,16+s,0);run(150)};
const del=(wait=0)=>{cc(119,127);run(80);put(9,0,0);cc(119,0);run(wait)};      /* Move deletes the clip */
const clip=()=>Array.from({length:16},(_,i)=>get(0,i)>>>0), is=o=>assert.deepEqual(clip(),Array.from({length:16},(_,i)=>o[i]||0),clip().join());
const seq=n=>Object.fromEntries(Array.from({length:n},(_,i)=>[i,(1<<i)>>>0]));
const heard=()=>Array.from({length:get(10)},(_,i)=>get(11,i));
const stuck=()=>{for(let i=0;i<16;i++)if(get(2,i))return'step '+i;for(let i=0;i<128;i++)if(get(3,i))return'cc '+i;return get(4)?'pad':''};
const silent=()=>{assert.equal(get(6),0,'Move played '+get(6)+' step(s) by itself');assert.equal(get(7),0,'other clips heard');assert.equal(get(5),0,'left playing');assert.equal(mutedNow,0,'left muted');assert.equal(stuck(),'');for(const h of heard())assert(h<256,'pad '+h%256+' was muted')};
const open=(o={})=>{if(opened)onUnload();W.sim_reset();json=null;if(opened)files.clear();else onAt=F+300;opened=1;mode=2;view='tool';display=1;cede=led=null;exits=0;triplet=0;noModel=!!o.noModel;muteLog=[];mutedNow=0;modelTold=0;others=o.others||0;put(5,0,others);
 refs=o.refs||0;put(15,0,o.vanish||0);if(o.start)put(4,0,o.start);if(o.L!=null)put(1,0,o.L);if(o.D!=null)put(2,0,o.D);if(o.forgets)put(3,0,0);if(o.clip)for(const k in o.clip)put(0,+k,o.clip[k]);if(o.full)for(let i=1;i<4;i++)put(14,i,1);if(o.playing)put(6,0,1);T+=5000;readyAt=F+Math.ceil((o.load??60)/FR);lost=!!o.lost;init();run(o.wait??2700)};
const play=(gap,hold,N)=>{const f0=F;let g=0,h=0;while(h<N){const t=(F-f0)*FR;if(g<N&&t>=g*gap)key(0x90,68+g++,100);if(h<g&&t>=h*gap+hold)key(0x80,68+h++,0);frame()}run(700)};
let n=0,bad=0;const t=(name,f)=>{try{f();n++;if(!phase)console.log('ok  ',name)}catch(e){bad++;console.log('FAIL',name,'|',e.message.split('\n')[0],process.env.V?e.stack:'')}};

for(phase=0;phase<7;phase++){put(12,0,phase===3?1:0);
t('opening on an empty slot leaves an empty clip and a stopped, unmuted Move',()=>{open();assert.equal(get(15),1);is({});silent();for(let i=0;i<4;i++)assert.equal(get(19,i),1);assert.equal(get(14),0);assert.equal(get(16),4);run(3000);assert.equal(get(16),4);assert.equal(modelTold,4);assert.equal(muteLog.length,0)});
t('dsp.so loads after init(), as in Schwung 1.11: waits for it',()=>{for(const load of [0,3,60,400,1500]){open({load,wait:0});assert(!/missing|didn't/.test(said??''));run(load+2000);assert(!/missing|didn't/.test(said),said);assert(cede);pad(0);pad(1);is(seq(2));silent()}});
t('the version it shows when something is wrong is the one in module.json',()=>{open({load:1e6,wait:6000});assert(said.includes('SHMOVE '+JSON.parse(fs.readFileSync(here+'module.json')).version+' '),said);readyAt=0});
t('dsp.so never loads: says so, Back still leaves',()=>{open({load:1e6,wait:4000});assert(/LOADING/.test(said));run(2000);assert(/didn't load/.test(said));cc(51,127);run(1500);assert.equal(exits,1);assert.equal(files.size,0);readyAt=0});
t('messages to dsp.so that get lost while opening',()=>{open({lost:1,wait:4000});lost=0;assert(cede);run(200);pad(0);pad(1);pad(2);is(seq(3));assert.equal(stuck(),'');assert.equal(mutedNow,0)});
t('its own screen: follows the steps, Shift shows Move\'s while it is held',()=>{open();run(200);assert.equal(screen,1);assert(/BACK/.test(said),said);assert(/STEP 1 /.test(said),said);const lit=i=>fb[48*128+i*8+3];pad(0);pad(1);btn(63);pad(2);run(500);assert(/STEP 5 /.test(said),said);assert.deepEqual([0,1,2,3,4].map(lit),[1,1,0,1,0]);stepb(1);run(500);assert(/STEP 2 /.test(said));assert.equal(lit(1),0);
 cc(49,127);run(20);assert.equal(screen,0);cc(49,0);run(20);assert.equal(screen,1);shift(6);assert.equal(screen,0);run(2000);assert.equal(screen,0);shift();assert.equal(screen,1);shift(6);track();track();assert.equal(screen,0);track(60,0,1);assert.equal(screen,1);track(60,0,0);shift(6);pad(3);assert.equal(screen,1);is({0:1,1:8,3:4});del(1500);assert(/STEP 1 /.test(said),said);assert.equal(lit(0),0);for(let i=0;i<17;i++)pad(i);run(500);assert(/FULL/.test(said));mode=1;run(500);assert(/PAUSED/.test(said));mode=2});
t('quick to open',()=>{open({wait:0,load:60});const f0=F;cede=null;while(cede==null)frame();const ms=(F-f0)*FR;assert(ms<1600,ms+' ms');open({wait:0,load:60,clip:{0:1},full:1});const f1=F;cede=null;while(cede==null)frame();assert((F-f1)*FR<1250,(F-f1)*FR+' ms, nothing to make');maxOpen=Math.max(maxOpen,ms)});
t('Back while dsp.so is loading leaves',()=>{open({load:900,wait:30});cc(51,127);run(1500);assert.equal(exits,1);assert.equal(files.size,0);assert.equal(mutedNow,0)});
t('opening on a clip with notes, or while playing, touches nothing',()=>{open({clip:{0:5,15:9}});is({0:5,15:9});assert.equal(get(14),0);open({clip:{0:5},full:1});assert.equal(get(8),0);assert.equal(modelTold,0);open({playing:1});assert.equal(get(8),0);assert.equal(get(5),1);assert.equal(get(15),0)});
for(const o of [0,1])for(const forgets of [0,1])for(const L of [1,3,8,14])t(`first note right after opening: others ${o}, no last pad ${forgets}, start ${L*3} ms`,()=>{open({others:o,forgets,L,D:L*2,wait:0});let i=0;while(!cede||i++<700){frame();if(cede&&led)break}pad(0);pad(1);pad(2);run(600);is(seq(3));silent();assert.equal(heard().length,3)});
for(const [g,h] of [[125,60],[125,160],[83,40],[83,110],[62,90],[62,40],[70,20],[45,60]])for(const o of [0,1])t(`16 notes every ${g} ms held ${h}, others ${o}`,()=>{open({others:o});const p=get(8);play(g,h,16);is(seq(16));silent();assert.equal(get(8),p,'Play pressed');assert.equal(heard().length,16)});
t('play, Delete, play again after 300 ms: silent, all written',()=>{open();for(let i=0;i<3;i++){play(83,60,8);del(300);}play(83,60,8);is(seq(8));silent()});
t('same with other clips, half a second after the last note',()=>{open({others:1});for(let i=0;i<3;i++){play(83,60,8);del(300)}play(83,60,8);is(seq(8));silent()});
t('a pad during the preparation after Delete is heard and written',()=>{for(const w of [0,10,20,30,45,60,80,100]){open();pad(5);run(500);del(w);on(0);run(90);off(0);run(60);pad(1);pad(2);run(600);try{is(seq(3))}catch(e){e.message='after '+w+' ms: '+e.message;throw e};assert.equal(get(5),0);assert.equal(stuck(),'');assert.equal(mutedNow,0)}});
t('muted only for other clips, and never for long',()=>{open();assert.equal(muteLog.length,0);open({others:1});assert.equal(muteLog.length,2);assert(muteLog[1][0]-muteLog[0][0]<700)});
t('another track: ready there too; cycling past tracks makes no clips',()=>{open();pad(0);put(4,0,2);put(9,0,0);run(700);assert.equal(get(15),1);is({});pad(3);is({0:8});silent();for(let i=0;i<4;i++){put(4,0,i);put(9,0,0);run(20);assert.equal(get(15),0)}});
t('Track buttons: each track has its own steps and goes on where it was',()=>{for(const quick of [0,1]){open();pad(0);pad(1);pad(2);run(500);track(60,0,1);if(!quick)run(700);assert(!quick||cede);pad(4);pad(5);if(!quick)is({0:16,1:32});run(500);assert(/TRACK 2 STEP 3 /.test(said),said);
 track(60,0,0);run(500);is({0:1,1:2,2:4});assert(/TRACK 1 STEP 4 /.test(said),said);pad(3);is(seq(4));track(60,0,1);run(300);pad(6);if(!quick)is({0:16,1:32,2:64});run(600);assert.equal(get(5),0);assert.equal(stuck(),'');assert.equal(mutedNow,0);
 del(600);pad(7);is({0:128});track(60,0,0);run(300);pad(4);is(seq(5));run(500);assert.equal(get(5),0)}});
t('new tracks, played at once after switching: Move never starts',()=>{for(const o of [{},{forgets:1},{L:40,D:40},{clip:{0:1,1:2}}])for(const w of [0,40,120,300,900]){open({...o,wait:3600});const s0=get(16),p0=get(8);let ran=0;pad(0);for(const tr of [1,2,3]){track(30,0,tr);run(w);for(let i=0;i<9;i++){on(i);for(let k=0;k<25;k++){frame();ran+=get(5)}off(i);for(let k=0;k<9;k++){frame();ran+=get(5)}}run(100);is(seq(9));run(400);assert.equal(get(9)+get(20),0)}
 assert.equal(get(16),s0,'started '+JSON.stringify(o)+' '+w);assert.equal(get(8),p0,'Play');assert.equal(ran,0);track(60,0,0);run(300);if(!o.clip)assert.equal(get(0,0),1);assert.equal(mutedNow,0);assert.equal(stuck(),'')}});
t('opening: ends on the track it began on, also when Move is slow',()=>{for(const [L,D] of [[3,8],[30,60]])for(const h of [0,2,3]){open({L,D,wait:0,start:h,forgets:1});run(4500);assert.equal(get(14),h);assert.equal(get(5),0);assert.equal(mutedNow,0);assert.equal(stuck(),'');run(200);pad(1);is({0:2})}});
t('if Move drops empty clips on leaving a track: opens, and each track still works',()=>{for(const w of [0,60,150,500]){open({vanish:1,wait:3600});for(const tr of [1,2,3,1]){track(60,0,tr);run(w);del(300);for(let i=0;i<8;i++)pad(i);run(600);is(seq(8));assert.equal(get(5),0);assert.equal(get(20),0);assert.equal(mutedNow,0)}}});
t('current slot that is empty counts as empty',()=>{open({refs:1});assert.equal(get(15),1);is({});pad(0);is({0:1});assert.equal(get(5),0);refs=0});
t('rest, chord, tie, left',()=>{open();pad(0);btn(63);on(1);run(20);on(2);run(120);off(1);off(2);run(200);on(3);run(200);btn(63);btn(63);off(3);run(100);pad(4);is({0:1,2:6,3:8,6:16});assert.equal(get(1,3),3);btn(62);pad(5);is({0:1,2:6,3:8,6:32});silent()});
t('tapping a step removes it, the next pad goes there; also the only one',()=>{open();pad(0);pad(1);pad(2);stepb(1);is({0:1,2:4});pad(7);is({0:1,1:128,2:4});open();pad(0);stepb(0);is({});pad(1);run(500);is({0:2});silent()});
const strum=gaps=>{const ps=[0,...gaps.map((_,i)=>i+1)];key(0x90,68,100);gaps.forEach((g,i)=>{const n=Math.round(g/FR);for(let k=0;k<n;k++)frame();key(0x90,69+i,100)});run(200);for(const p of ps)key(0x80,68+p,0);run(200)};
t('chords: played loosely or rolled, all on one step, heard once',()=>{for(const g of [[0,0],[20,20],[40,35],[60],[75],[70,5],[50,25],[40,40,40],[35,35,35,35]])for(const o of [0,1]){open({others:o});strum(g);const m=(1<<g.length+1)-1;try{is({0:m});strum(g);is({0:m,1:m});assert.equal(heard().length,2*(g.length+1));silent()}catch(e){e.message=g+': '+e.message;throw e}}});
t('a pad well after the first, both held: the next step',()=>{for(const g of [[90],[110],[200]]){open();strum(g);is({0:1,1:2})}});
t('pad, Right, pad in quick succession: nothing gets lost',()=>{open();on(0);run(20);cc(63,127);run(20);cc(63,0);run(60);on(1);run(100);off(0);off(1);run(300);is({0:1,2:2});assert.equal(stuck(),'')});
const both=(gap,h0,h1,n=1)=>{for(let k=0;k<n;k++){const e=[[0,1,0],[h0,0,0],[gap,1,1],[gap+h1,0,1]].sort((a,b)=>a[0]-b[0]);let i=0;for(let ms=0;ms<600;ms+=FR){while(i<4&&e[i][0]<=ms){key(e[i][1]?0x90:0x80,68+e[i][2],99);i++}frame()}}};
t('two quick overlapping notes: the first let go early = two steps, held together = a chord',()=>{for(const g of [50,60,75]){open();both(g,g+20,g+20,4);is({0:1,1:2,2:1,3:2,4:1,5:2,6:1,7:2});open();both(g,g*3+40,g*3,4);is({0:3,1:3,2:3,3:3});assert.equal(stuck(),'')}});
t('back and forth on two pads at 18 notes a second',()=>{for(const ov of [-15,10,25]){open();const f0=F;let g=0,h=0;while(h<16){const ms=(F-f0)*FR;while(h<g&&ms>=h*55+55+ov)key(0x80,68+h++%2,0);if(g<16&&ms>=g*55)key(0x90,68+g++%2,99);frame()}run(500);is(Object.fromEntries(Array.from({length:16},(_,i)=>[i,1+i%2])));silent()}});
t('really fast notes are steps, not chords: pairs and trills down to 30 ms apart',()=>{for(const [g,h] of [[30,60],[35,80],[45,90],[60,130],[75,150]]){open();both(g,h,h,4);is({0:1,1:2,2:1,3:2,4:1,5:2,6:1,7:2})}
 for(const g of [40,50,60]){open();const f0=F;let a=0,h=0;while(h<16){const ms=(F-f0)*FR;while(h<a&&ms>=h*g+g+5)key(0x80,68+h++%2,0);if(a<16&&ms>=a*g)key(0x90,68+a++%2,99);frame()}run(500);is(Object.fromEntries(Array.from({length:16},(_,i)=>[i,1+i%2])));silent()}});
t('fast playing everywhere: Move never starts, or is stopped at once, and SHMOVE never presses Play on a stopped Move',()=>{const rnd=(()=>{let s=phase*77+5;return k=>{s=s*1103515245+12345&0x7fffffff;return (s>>8)%k}})();for(let r=0;r<12;r++){open({L:1+rnd(8),D:2+rnd(14),others:rnd(2)});for(let q=0;q<4;q++){const w=rnd(4);if(w===0)del(rnd(300));else if(w===1){track(20+rnd(60),0,rnd(4));run(rnd(200))}else if(w===2)btn(62);
 const gap=25+rnd(60),n=6+rnd(14),f0=F;const ev=[];for(let i=0;i<n;i++)ev.push([i*gap,1,i%7],[i*gap+20+rnd(90),0,i%7]);ev.sort((a,b)=>a[0]-b[0]);for(const e of ev){while((F-f0)*FR<e[0])frame();key(e[1]?0x90:0x80,68+e[2],e[1]?99:0)}for(let i=0;i<7;i++)key(0x80,68+i,0)}
 run(1500);assert.equal(get(5),0,'left playing, round '+r);assert.equal(get(20),0,'pressed Play on a stopped Move '+get(20)+'x');assert(get(18)<130,'ran for '+get(18)*FR+' ms');assert.equal(stuck(),'');assert.equal(mutedNow,0)}});
t('Move is playing: fast notes, full, switching tracks: it goes on playing, all is written',()=>{open({clip:{12:1}});cc(85,127);put(10,0,1);cc(85,0);run(300);const p=get(8);for(const t of [1,2,3,0]){track(60,0,t);play(50,45,18);assert.equal(get(5),1);assert.equal(get(8),p);if(t)is(seq(16));assert.equal(screen,1)}pad(1);run(2000);assert.equal(get(5),1);assert.equal(exits,0);assert.equal(stuck(),'')});
t('Left and play again: the step gets the new notes instead of the old',()=>{open();pad(0);pad(1);btn(62);pad(4);is({0:1,1:16});btn(62);btn(62);strum([5,5]);is({0:7,1:16});pad(5);is({0:7,1:32});silent()});
t('tapping an empty step (Move puts the last pad there): the next pad goes after it',()=>{open();pad(0);stepb(6);is({0:1,6:1});pad(1);is({0:1,6:1,7:2});stepb(6);pad(2);is({0:1,6:4,7:2})});
t('Delete + pad is only a shortcut',()=>{open();pad(0);cc(119,127);run(80);pad(5);cc(119,0);run(60);is({0:1});pad(1);is({0:1,1:2})});
t('holding a step: pads and arrows are Move\'s own',()=>{open({forgets:1});pad(0);key(0x90,22,127);run(200);on(3);run(80);off(3);btn(63);key(0x80,22,0);run(100);is({0:1,6:8});assert.equal(get(9),1);assert.equal(stuck(),'')});
t('a set file that never shows the clip: one try, not a loop',()=>{open();const p=get(8);put(11,0,1);run(5000);assert(get(8)-p<=2);put(11,0,0)});
t('Session view: nothing written or prepared',()=>{open();mode=1;put(9,0,0);run(1500);assert.equal(get(15),0);pad(0);is({});mode=2;run(700);pad(1);is({0:2})});
t('playing stays playing; own Play is respected',()=>{open({clip:{9:1}});cc(85,127);put(10,0,1);run(60);cc(85,0);const p=get(8);run(500);pad(0);pad(1);run(2000);assert.equal(get(5),1);assert.equal(get(8),p);is({0:1,1:2,9:1})});
t('own Play right after a note is respected',()=>{open();pad(0);cc(85,127);put(10,0,1);cc(85,0);run(2500);assert.equal(get(5),1)});
t('full after 16: pads still play',()=>{open();for(let i=0;i<18;i++)pad(i);is(seq(16));assert.equal(heard().length,18)});
t('triplet grid: the far step is step 9',()=>{open({wait:0});triplet=1;run(1800);assert.equal(get(15),1);is({});silent()});
t('no news about the set: still opens, still stops Move again',()=>{open({noModel:1,wait:3500});assert(/can't see/.test(said));pad(0);run(2000);is({0:1});assert.equal(get(5),0)});
t('Back at any moment: leaves once, nothing stuck, muted or playing, files gone',()=>{for(const w of [0,500,900,1000,1040,1080,1200,2000]){open({others:1,wait:w});on(0);run(15);cc(51,127);run(1500);off(0);assert.equal(exits,1);assert.equal(mutedNow,0);assert.equal(stuck(),'');assert.equal(get(5),0,'playing '+w);assert.equal(files.size,0);assert.equal(display,0);assert(stay===true&&trig===2,'settings')}});
const off_=()=>{assert.equal(exits,1);assert.equal(display,0);assert.equal(files.size,0);assert(stay===true&&trig===2);const c=clip().join();run(300);pad(9);pad(10);assert.equal(clip().join(),c,'still writes after leaving')};
t('Track and Menu, tapped or held: SHMOVE goes on, and Back still turns it off',()=>{for(const f of [()=>track(),()=>track(800),()=>menu(),()=>menu(800)]){open();pad(0);f();pad(1);is({0:1,1:2});cc(51,127);run(60);cc(51,0);run(700);off_()}});
t('Schwung is hidden with Shift + Track: SHMOVE turns itself off',()=>{open();pad(0);track(60,1);run(700);off_()});
t('Tools: lights up with Shift as always, and opens; everything is as before',()=>{for(const f of [()=>{},()=>track(60,0,2),()=>{for(let i=0;i<16;i++)pad(i);track(60,0,1);pad(3)},()=>{cc(85,127);put(10,0,1);cc(85,0);play(60,50,16);track(60,0,1);play(60,50,16);track(60,0,0)}]){open();pad(0);f();shift();assert(lit);assert.equal(exits,0);assert(trig===1&&!stay&&display);shift(12);assert(lit);assert.equal(exits,1);assert.equal(view,'tools');assert.equal(display,1);assert.equal(files.size,0);assert(stay===true&&trig===2);assert.equal(stuck(),'');const c=clip().join();run(300);pad(9);assert.equal(clip().join(),c)}});
t('Schwung opens one of its pages: SHMOVE turns itself off first',()=>{for(const f of [()=>shift(1,1),()=>shift(1,0,700),()=>{flags|=1},()=>{flags|=2},()=>{flags|=0x10},()=>{flags|=0x2000}]){open();pad(0);f();run(100);assert.equal(exits,1);assert.equal(view,'page');assert.equal(display,1);assert(stay===true&&trig===2);assert.equal(files.size,0);assert.equal(stuck(),'');const c=clip().join();run(300);pad(9);assert.equal(clip().join(),c);assert.equal(shadow_get_ui_flags(),0)}});
t('its screen is lost some other way: turns itself off after a second, and Tools works',()=>{open();pad(0);view='slot';run(1500);assert.equal(exits,1);assert.equal(display,0);assert(stay===true&&trig===2);assert.equal(files.size,0);const c=clip().join();pad(1);assert.equal(clip().join(),c);assert.equal(stuck(),'')});
t('Schwung puts the tool away by itself (sign-in code): the settings come back all the same',()=>{open();pad(0);cede=null;view='tools';run(1500);assert.equal(exits,0);assert(stay===true&&trig===2);assert.equal(files.size,0);const f=shadow_get_ui_flags;run(2000);assert.equal(f,shadow_get_ui_flags);const c=clip().join();pad(1);assert.equal(clip().join(),c)});
t('screen reader: where you are, not every note',()=>{speech=[];open();assert.deepEqual(speech,['SHMOVE on. Track 1, step 1']);for(let i=0;i<4;i++)pad(i);assert.equal(speech.length,1);btn(63);btn(62);track(60,0,1);run(200);assert.deepEqual(speech.slice(1),['Step 6','Step 5','Track 2, step 1']);for(let i=0;i<16;i++)pad(i);run(100);assert.equal(speech.at(-1),'Track 2, All steps full');mode=1;run(200);assert.equal(speech.at(-1),'Track 2, Paused');mode=2;cc(51,127);run(700);assert.equal(speech.at(-1),'SHMOVE off');
 tts=false;speech=[];open();btn(63);assert(!speech.some(x=>!/off/.test(x)),speech.join());tts=true});
t('a set with more than 4 tracks: paused on track 5, all right on the first four',()=>{open();extra=4;run(300);const c=clip().join();pad(3);assert.equal(clip().join(),c);assert(/PAUSED/.test(said));extra=0;run(300);pad(3);is({0:8});assert.equal(stuck(),'')});
/* Notes on Move's own sequencer, played by a sound module; rec(): two rounds of the loop, stab chords, late fingers, steps replaced */
const drones=()=>get(21),rec=()=>{for(let i=0;i<16;i++){const p=i*5%28;key(0x90,68+p,99);run(i%3*16);key(0x90,69+p,99);run(i%4*17);key(0x90,71+p,99);run(110);for(const d of [0,1,3])key(0x80,68+p+d,0);run(i%5*40);if(i%4===3){btn(62);pad(p+1)}if(i%6===5){stepb(i-2);stepb(i-2)}}};
const playing=v=>put(6,0,v);
t('recording with Move running: no note is left sounding, and none is cut',()=>{open();playing(1);run(300);rec();assert.equal(get(22),0);run(4000);assert.equal(drones(),0);assert.equal(get(22),0);playing(0);run(300);assert.equal(drones(),0);assert.equal(get(22),0)});
t('Move loses the end of a note: over after one round, or when Move stops',()=>{open();put(16,0,1);playing(1);run(300);let most=0,long=0;for(let i=0;i<3;i++){rec();most=Math.max(most,drones());del(300)}run(3000);assert.equal(drones(),0,drones()+' left');assert(get(22)>0,'the model lost none');assert.equal(get(23),0);
 let left=0;for(let i=0;i<30&&!left;i++){pad(i%28);left=drones();if(i%3===2)stepb(i%16);left=drones()}rec();playing(0);run(250);assert.equal(drones(),0);assert.equal(get(23),0)});
t('a pad held for longer than the loop, and on after Move stops, is not cut',()=>{open();pad(3);run(2000);playing(1);run(1000);on(9);assert.equal(get(5),1);run(6000);assert.equal(get(24,45),1);playing(0);run(1500);assert.equal(get(24,45),1);off(9);run(300);assert.equal(get(24,45),0);assert.equal(get(22),0)});
t('Move loses the end of a pad\'s own note: over soon after the pad is let go',()=>{open();put(16,0,2);for(let i=0;i<4;i++)pad(i);run(200);assert.equal(drones(),0);assert.equal(get(22),4);assert.equal(get(23),0);assert.equal(stuck(),'')});
t('nor is a key on a keyboard',()=>{open();pad(3);run(2000);playing(1);run(500);assert.equal(get(5),1);const k=(n,v)=>{put(17,n,v);frame();put(18,n,v)};k(60,90);run(6000);assert.equal(get(24,60),1);playing(0);run(1500);assert.equal(get(24,60),1);k(60,0);run(100);assert.equal(get(24,60),0);assert.equal(get(22),0)});
t('settings left over from a crash: the saved ones come back',()=>{onUnload();stay=false;trig=1;features='{"shadow_ui_trigger":"both"}';open();cc(51,127);run(700);assert(stay===true&&trig===2);features='{"long_press_shadow":false,"stay_in_shadow":false}';open();cc(51,127);run(700);assert(stay===false&&trig===1);features=null;stay=true;trig=2});
t('other settings are put back as they were',()=>{onUnload();stay=false;trig=0;open();assert(!stay&&trig===1);cc(51,127);run(700);assert(!stay&&trig===0);stay=true;trig=2});
}
phase=0;
t('100,000 random events: nothing stuck',()=>{open();let s=7;const r=k=>{s=s+0x6D2B79F5|0;let x=Math.imul(s^s>>>15,1|s);x=x+Math.imul(x^x>>>7,61|x)^x;return((x^x>>>14)>>>0)%k};const dn=new Set(),c=new Set();
 for(let i=0;i<100000;i++){const a=r(20);if(a<14){const k=a<12?68+r(32):16+r(16);if(dn.delete(k))key(0x80,k,0);else{dn.add(k);key(0x90,k,99)}}else if(a<18){const k=[62,63,119,49][r(4)];if(c.delete(k)){cc(k,0);if(k===119&&r(3)===0)put(9,0,0)}else{c.add(k);cc(k,127)}}else if(a===18)mode=r(5)?2:1;else if(r(4)===0)put(4,0,r(4));run(r(60));}
 for(const k of dn)key(0x80,k,0),frame();for(const k of c)cc(k,0);mode=2;run(4000);assert.equal(stuck(),'');assert.equal(get(17),1);assert.equal(mutedNow,0);assert.equal(get(23),0,'cut a note that was meant to sound')});
console.log('longest opening',Math.round(maxOpen),'ms');console.log(n,'passed',bad,'failed');process.exit(bad?1:0);
