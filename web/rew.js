/* REW measuring mode (docs/calibration.md, Set up with REW), served by the
 * Streamer as /rew.js.
 *  - Every page that loads it: while the mode is on, a bar at the top
 *    ("REW: only <name> plays") with Exit.
 *  - A page with .rew-open-btn buttons (/speakers, /roomeq): the "Set up
 *    with REW" window, with its own room map. Click a speaker: only it plays; click it again:
 *    none plays. A bi-amp speaker also gets Whole / Woofer / Tweeter and
 *    "Invert the tweeter". Closing the window keeps the mode on (measure
 *    with the window behind REW); Exit or 15 minutes without an action end
 *    it. The state lives on the Streamer (/api/rew), so two browsers show the
 *    same. */
(function(){
'use strict';
const css=`
.rew-bar{position:sticky;top:0;z-index:40;display:flex;align-items:center;gap:12px;flex-wrap:wrap;margin:0 0 14px;padding:10px 14px;border-radius:14px;background:var(--panel,#0f0f10);border:1px solid var(--accent,#8b7bff);box-shadow:0 6px 24px rgba(0,0,0,.45)}
.rew-bar[hidden]{display:none}
.rew-bar .rew-dot{width:10px;height:10px;border-radius:50%;background:var(--accent,#8b7bff);box-shadow:0 0 10px var(--accent-glow,rgba(139,92,255,.55));flex:none}
.rew-bar .rew-txt{flex:1;min-width:0;font-size:14px;color:var(--text,#f4f4f5)}
.rew-bar .rew-txt b{font-weight:700}
.rew-bar .rew-txt span{color:var(--muted,#8d8d93)}
.rew-bar button,.rew-dlg .rew-b{padding:7px 16px;border-radius:999px;font:inherit;font-size:13px;font-weight:600;cursor:pointer;border:1px solid var(--line2,rgba(255,255,255,.16));background:transparent;color:var(--text,#f4f4f5)}
.rew-bar button:hover,.rew-dlg .rew-b:hover{border-color:var(--text,#f4f4f5)}
.rew-bar button.rew-main,.rew-dlg .rew-b.rew-main{background:var(--text,#f4f4f5);color:var(--bg,#000);border-color:transparent}
.rew-ov{position:fixed;inset:0;z-index:50;background:rgba(0,0,0,.6);display:flex;align-items:flex-start;justify-content:center;padding:24px 16px;overflow:auto}
.rew-ov[hidden]{display:none}
.rew-dlg{width:100%;max-width:560px;background:var(--panel,#0f0f10);border:1px solid var(--line2,rgba(255,255,255,.16));border-radius:24px;padding:20px;color:var(--text,#f4f4f5)}
.rew-h{display:flex;align-items:center;justify-content:space-between;gap:10px;margin-bottom:8px}
.rew-h h2{font-size:22px;font-weight:700}
.rew-x{width:36px;height:36px;border-radius:50%;border:1px solid var(--line2,rgba(255,255,255,.16));background:none;color:var(--text,#f4f4f5);font-size:20px;line-height:1;cursor:pointer}
.rew-hint{font-size:13px;color:var(--muted,#8d8d93);line-height:1.6}
.rew-hint b{color:var(--text,#f4f4f5);font-weight:600}
.rew-warn{font-size:13px;color:#f7c46c;margin-top:8px;line-height:1.5}
.rew-warn[hidden]{display:none}
.rew-dlg .room{margin:14px auto 0;max-width:420px;aspect-ratio:1/1}
.rew-dlg .node{cursor:pointer}
.rew-dlg .node.rew-off .dot{opacity:.35}
.rew-mix{display:flex;justify-content:center;gap:6px;flex-wrap:wrap;margin-top:8px;min-height:4px}
.rew-sel{text-align:center;font-size:15px;margin-top:12px;min-height:20px}
.rew-sel span{color:var(--muted,#8d8d93)}
.rew-ways{display:flex;justify-content:center;gap:2px;padding:3px;border-radius:12px;background:var(--panel2,#17171a);border:1px solid var(--line,rgba(255,255,255,.08));margin:12px auto 0;width:max-content;max-width:100%}
.rew-ways[hidden]{display:none}
.rew-ways button{border:0;border-radius:9px;padding:8px 16px;min-height:36px;font:inherit;font-size:14px;font-weight:600;color:var(--muted,#8d8d93);background:transparent;cursor:pointer}
.rew-ways button.on{background:var(--accent-soft,rgba(139,123,255,.14));color:var(--text,#f4f4f5)}
.rew-sws{display:flex;flex-direction:column;gap:10px;margin-top:16px;border-top:1px solid var(--line,rgba(255,255,255,.08));padding-top:14px}
.rew-sw{display:flex;align-items:center;gap:10px;font-size:14px;cursor:pointer}
.rew-sw[hidden]{display:none}
.rew-sw input{width:18px;height:18px;accent-color:var(--accent,#8b7bff);flex:none}
.rew-eqrow{display:flex;align-items:center;gap:12px;flex-wrap:wrap}
.rew-eqrow small{flex:1;min-width:180px;color:var(--muted,#8d8d93);font-size:12px;line-height:1.5}
.rew-dlg .rew-eqb{display:inline-flex;align-items:center;gap:8px;padding:9px 18px}
.rew-eqb .rew-led{width:8px;height:8px;border-radius:50%;background:#3a3a3f}
.rew-dlg .rew-eqb.on{background:var(--text,#f4f4f5);color:var(--bg,#000);border-color:transparent}
.rew-eqb.on .rew-led{background:#30d158;box-shadow:0 0 8px rgba(48,209,88,.8)}
.rew-bihint{margin-top:8px;text-align:center}
.rew-sw small{color:var(--muted,#8d8d93);font-size:12px}
.rew-act{display:flex;align-items:center;gap:10px;flex-wrap:wrap;margin-top:18px}
.rew-act .rew-msg{flex:1;min-width:120px;font-size:12px;color:var(--muted,#8d8d93)}
.rew-act .rew-msg.err{color:#ff8a80}
.rew-chip{font-size:12px;padding:5px 11px;border-radius:999px;border:1px solid var(--line2,rgba(255,255,255,.16));background:none;color:var(--text,#f4f4f5);cursor:pointer;font:inherit}
.rew-chip.on{background:var(--accent-soft,rgba(139,123,255,.14));border-color:var(--accent,#8b7bff)}
button.eq-btn{background:none;font-family:inherit;cursor:pointer}
.np-h .rew-open-btn{margin-left:10px}
.rew-imp{margin-top:16px;border-top:1px solid var(--line,rgba(255,255,255,.08));padding-top:14px}
.rew-imp[hidden]{display:none}
.rew-imp-h{font-size:15px;font-weight:700;margin-bottom:4px}
.rew-imp-h small{font-weight:500;color:var(--muted,#8d8d93);font-size:13px}
.rew-imp p{font-size:12px;color:var(--muted,#8d8d93);line-height:1.5;margin-bottom:8px}
.rew-imp textarea{width:100%;min-height:96px;resize:vertical;padding:10px 12px;background:#0a0a0b;border:1px solid var(--line2,rgba(255,255,255,.16));border-radius:10px;color:var(--text,#f4f4f5);font:12px/1.5 ui-monospace,Menlo,monospace}
.rew-imp textarea:focus{outline:none;border-color:var(--accent,#8b7bff)}
.rew-imp-row{display:flex;align-items:center;gap:10px;flex-wrap:wrap;margin-top:8px;font-size:13px}
.rew-imp-row[hidden],.rew-imp-row label[hidden]{display:none}
.rew-imp-row select{width:auto;padding:7px 10px;background:#0a0a0b;border:1px solid var(--line2,rgba(255,255,255,.16));border-radius:10px;color:var(--text,#f4f4f5);font:inherit}
.rew-imp-err{font-size:12px;color:#ff8a80;line-height:1.6;margin-top:8px;white-space:pre-line}
.rew-imp-err:empty{display:none}
.rew-now{font-size:13px;line-height:1.5;margin:8px 0 10px}
.rew-now span{color:var(--muted,#8d8d93)}
.rew-sum{font-size:13px;line-height:1.6;margin-top:12px;padding:10px 12px;border-radius:12px;background:var(--accent-soft,rgba(139,123,255,.14))}
.rew-sum[hidden]{display:none}
.rew-tab{width:100%;border-collapse:collapse;margin-top:10px;font-size:13px;font-variant-numeric:tabular-nums}
.rew-tab th{font-size:10px;color:var(--muted,#8d8d93);text-transform:uppercase;letter-spacing:1.2px;font-weight:500;text-align:right;padding:4px 6px}
.rew-tab td{border-top:1px solid var(--line,rgba(255,255,255,.08));padding:6px;text-align:right;white-space:nowrap}
.rew-tab th:first-child,.rew-tab td:first-child{text-align:left}
.rew-tab td small{color:var(--muted,#8d8d93)}
.rew-curve{width:100%;height:auto;margin-top:10px;display:block}
.rew-curve[hidden]{display:none}
.rew-curve text{fill:var(--muted,#8d8d93);font-size:11px}
.rew-curve .g{stroke:var(--line,rgba(255,255,255,.08));stroke-width:1}
.rew-curve .z{stroke:var(--line2,rgba(255,255,255,.16));stroke-width:1}
.rew-curve .c{fill:none;stroke:var(--accent,#8b7bff);stroke-width:2}
.rew-imp-act{display:flex;align-items:center;gap:10px;flex-wrap:wrap;margin-top:12px}
.rew-imp-act .rew-imp-msg{flex:1;min-width:140px;font-size:12px;color:var(--muted,#8d8d93)}
.rew-imp-act .rew-imp-msg.ok{color:#7ee2a0}.rew-imp-act .rew-imp-msg.err{color:#ff8a80}
.rew-b:disabled{opacity:.4;cursor:not-allowed}
/* The window's room map, its own (as the Speakers page draws it), so it
 * looks the same on every page that opens the window. */
.rew-dlg .room{position:relative;width:100%}
.rew-dlg .room .floor{position:absolute;inset:2%;border:1px solid var(--line,rgba(255,255,255,.08));border-radius:28px;background:radial-gradient(circle at 50% 58%,var(--room-glow,rgba(139,123,255,.10)),transparent 55%)}
.rew-dlg .room .screen{position:absolute;left:32%;right:32%;top:1.5%;height:5px;border-radius:3px;background:var(--glow,linear-gradient(90deg,#3b5bff,#8b5cff 50%,#ff3d7f));box-shadow:0 0 18px var(--accent-glow,rgba(139,92,255,.6))}
.rew-dlg .room .ring{position:absolute;left:50%;top:56%;width:56%;aspect-ratio:1/1;transform:translate(-50%,-50%);border-radius:50%;border:1px solid var(--line,rgba(255,255,255,.08));background:rgba(0,0,0,.18)}
.rew-dlg .room .seat{position:absolute;left:50%;top:58%;transform:translate(-50%,-50%);color:var(--muted,#8d8d93)}
.rew-dlg .room .seat svg{width:28px;height:28px;stroke:var(--muted,#8d8d93);fill:none;stroke-width:1.8;stroke-linecap:round;stroke-linejoin:round}
.rew-dlg .node{position:absolute;transform:translate(-50%,-50%);display:flex;flex-direction:column;align-items:center;gap:5px;width:96px}
.rew-dlg .node .dot{width:50px;height:46px;border-radius:14px;border:1px dashed rgba(255,255,255,.22);color:#5d5d63;font-size:12px;font-weight:600;display:flex;align-items:center;justify-content:center;background:#08080a;transition:all .25s;position:relative}
.rew-dlg .node .who{font-size:10px;color:var(--muted,#8d8d93);max-width:96px;white-space:nowrap;overflow:hidden;text-overflow:ellipsis;min-height:12px}
.rew-dlg .node .dot.top{outline:1px dashed rgba(255,255,255,.28);outline-offset:4px}
.rew-dlg .node.on .dot{border:1px solid rgba(255,255,255,.75);color:#fff}
.rew-dlg .node.live .dot{border:none;color:#fff;background:#141418;box-shadow:0 0 0 2px var(--accent,#8b5cff),0 0 22px var(--accent-glow,rgba(139,92,255,.55))}
@media(max-width:560px){.rew-dlg{padding:16px;border-radius:18px}.rew-h h2{font-size:19px}.rew-ways button{padding:8px 12px}.rew-dlg .node{width:70px}.rew-dlg .node .dot{width:36px;height:36px;font-size:11px}.rew-dlg .node .who{font-size:9px;max-width:70px}}
`;
const st=document.createElement('style');st.textContent=css;document.head.appendChild(st);

const WAYS={full:'whole speaker',woofer:'woofer',tweeter:'tweeter'};
/* The roles and where they sit on the map: the window's own, as the
 * Speakers page has them, so any page can open it. */
const TITLE={'-1':'Mono mix',0:'Front Left',1:'Front Right',2:'Centre',3:'Subwoofer',4:'Surround Left',5:'Surround Right',6:'Top Left',7:'Top Right'};
const SHORT={'-1':'MIX',0:'FL',1:'FR',2:'C',3:'SUB',4:'SL',5:'SR',6:'TL',7:'TR'};
const SPOTS=[[0,30,15],[2,50,13],[1,70,15],[3,11,17],[4,8,74],[5,92,74],[6,36,44],[7,64,44]];
const short=ch=>ch===undefined?'?':SHORT[ch]||'?';
const SEAT="<svg viewBox='0 0 24 24' role='img' aria-label='Your seat'><path d='M6 10V7a3 3 0 0 1 3-3h6a3 3 0 0 1 3 3v3'/><path d='M4 13a2 2 0 0 1 4 0v1h8v-1a2 2 0 0 1 4 0v4H4z'/><path d='M6 17v2M18 17v2'/></svg>";
const e=t=>String(t).replace(/[&<>"']/g,c=>({'&':'&amp;','<':'&lt;','>':'&gt;','"':'&quot;',"'":'&#39;'}[c]));
/* A board with a speaker on each output: the two by themselves, mac being the
 * speaker's id for calibration, Room EQ and REW (strm_speakers.h). */
const eachSpk=l=>(l||[]).flatMap(s=>s.each?s.each.map(x=>Object.assign({},s,{distance_m:undefined,eq_after_cal:undefined,eq_src:undefined,eq_t:undefined},x,{each:undefined,board:s.mac,name:(s.name||s.ip)+' · Amp out '+x.out})):[s]);
let state={active:false},speakers=[],biamp={},timer=null,busy=false;
const opens=document.querySelectorAll('.rew-open-btn'),page=opens.length>0; /* /speakers, /roomeq */

/* ---- REW filters (docs/calibration.md, Filters from REW)
 * Two text formats, one parser: REW "Export filter settings as text" with
 * Equaliser Generic, and Equalizer APO ("Preamp: -6 dB", "Filter 1: ON PK Fc
 * 100 Hz Gain -3 dB Q 2"). A line is a filter only when it starts with
 * "Filter"; its number is not used (REW's restart at 1), "ON None" is an
 * empty slot. The speaker computes its filters as REW does (the RBJ
 * Cookbook), so a filter goes over as it is: the same frequency, gain and
 * Q. Only a shelf given by its corner ("LS 12dB") moves to its half-gain
 * centre, tan(pi f / FS) by 10^(|gain|/80) up (low) or down (high), and a
 * shelf's slope in dB/octave ("LSC 6 dB") becomes its Q (12 dB/octave =
 * Q 0.71). FS: 48 kHz, as REW's measurements and lossless AirPlay. */
const FS=48000;
function rewFilter(type,fc,g,q,bw){
 const T=type.toUpperCase().replace(/\s+/g,' ').replace(/(\d) ?DB\b/,'$1dB');
 const need=(v,n)=>{if(v===null)throw new Error(n+' missing');return v;};
 if(/^(PK|PEQ|MODAL)$/.test(T)){
  need(g,'Gain');
  if(q===null&&bw!==null)q=1/(2*Math.sinh(Math.LN2/2*bw));
  return {type:'PK',frequency_hz:fc,gain_db:g,q:need(q,'Q')};
 }
 if(T==='LP'||T==='HP')return {type:T,frequency_hz:fc,gain_db:0,q:Math.SQRT1_2};
 if(T==='LPQ'||T==='HPQ')return {type:T.slice(0,2),frequency_hz:fc,gain_db:0,q:q===null?Math.SQRT1_2:q};
 if(T==='NO')return {type:'NOTCH',frequency_hz:fc,gain_db:0,q:need(q,'Q')};
 if(T==='BP')return {type:'BP',frequency_hz:fc,gain_db:0,q:need(q,'Q')};
 const m=T.match(/^(LS|HS)(C|Q)?(?: ([\d.]+)dB)?$/);
 if(m){
  need(g,'Gain');
  const low=m[1]==='LS',slope=m[3]!==undefined?parseFloat(m[3]):null;
  /* "LS 12dB": 12 dB/octave from its corner; "LS 6dB" is first order. */
  if(!m[2]&&slope!==null){
   if(slope!==12)throw new Error('a '+slope+' dB/octave shelf from its corner is not supported: the speaker\'s shelves are second order (12 dB/octave, or less by Q)');
   const k=Math.tan(Math.PI*fc/FS)*Math.pow(10,(low?1:-1)*Math.abs(g)/80);
   return {type:m[1],frequency_hz:FS/Math.PI*Math.atan(k),gain_db:g,q:Math.SQRT1_2};
  }
  /* "LSC 6 dB": the Cookbook's slope S, 1 at 12 dB/octave. */
  if(slope!==null){
   if(!(slope>0&&slope<=12))throw new Error('a shelf of '+slope+' dB/octave is not supported: 12 dB/octave at most');
   const A=Math.pow(10,g/40),S=slope/12;q=1/Math.sqrt((A+1/A)*(1/S-1)+2);
  }
  return {type:m[1],frequency_hz:fc,gain_db:g,q:q===null?Math.SQRT1_2:q};
 }
 throw new Error('type '+type.trim()+' is not supported');
}
function parseRew(text){
 const out={filters:[],preamp:null,errors:[]};
 String(text||'').split(/\r?\n/).forEach((raw,i)=>{
  /* A decimal comma (a European REW export) becomes a point, only between
   * digits: "180,5 Hz", "-3,40 dB"; "Nov 24, 2026" stays. */
  const line=raw.trim().replace(/(\d),(\d)/g,'$1.$2'),n=i+1;if(!line)return;
  const pre=line.match(/^Preamp\s*:\s*([-+]?[\d.]+)\s*dB/i);
  if(pre){const v=parseFloat(pre[1]);
   if(!(v>=-24&&v<=0))out.errors.push({n,line,msg:'Preamp '+v+' dB: the speaker takes -24 to 0 dB'});
   else out.preamp=(out.preamp||0)+v;return;}
  const f=line.match(/^Filter\s*\d*\s*:\s*(ON|OFF)\b\s*(.*)$/i);
  if(!f)return; /* headers, notes, other EAPO commands */
  if(f[1].toUpperCase()==='OFF'||/^None\b/i.test(f[2])||f[2]==='')return;
  const body=f[2],t=body.match(/^(.*?)\s+Fc\s+([\d.]+)\s*(k?)Hz/i);
  if(!t){out.errors.push({n,line,msg:'no "Fc … Hz"'});return;}
  const num=re=>{const m=body.match(re);return m?parseFloat(m[1]):null;};
  const fc=parseFloat(t[2])*(t[3]?1000:1),g=num(/\bGain\s+([-+]?[\d.]+)\s*dB/i),q=num(/\bQ\s+([\d.]+)/i),bw=num(/\bBW\s+Oct\s+([\d.]+)/i);
  try{
   const o=rewFilter(t[1],fc,g,q,bw);
   if(!(o.frequency_hz>=10&&o.frequency_hz<=20000))throw new Error('Fc '+o.frequency_hz.toFixed(1)+' Hz is outside 10 Hz – 20 kHz');
   if(!(o.gain_db>=-24&&o.gain_db<=24))throw new Error('Gain '+o.gain_db+' dB is outside ±24 dB');
   if(!(o.q>=0.05&&o.q<=50))throw new Error('Q '+o.q.toFixed(3)+' is outside 0.05 – 50');
   out.filters.push({n,src:{type:t[1].trim(),fc,g,q,bw},f:{enabled:true,type:o.type,frequency_hz:Math.round(o.frequency_hz*100)/100,gain_db:o.gain_db,q:Math.round(o.q*10000)/10000}});
  }catch(x){out.errors.push({n,line,msg:x.message});}
 });
 return out;
}
/* The speaker's biquads (audio_eq.c calc_biquad: the RBJ Cookbook, as REW),
 * as roomeq.html bq(). */
function spkBq(t,f,g,q,fs){const w=2*Math.PI*f/fs,cs=Math.cos(w),al=Math.sin(w)/(2*q),A=Math.pow(10,g/40),s=2*Math.sqrt(A)*al;let b0,b1,b2,a0,a1,a2;
switch(t){case'LP':b0=(1-cs)/2;b1=1-cs;b2=b0;a0=1+al;a1=-2*cs;a2=1-al;break;
case'HP':b0=(1+cs)/2;b1=-1-cs;b2=b0;a0=1+al;a1=-2*cs;a2=1-al;break;
case'BP':b0=al;b1=0;b2=-al;a0=1+al;a1=-2*cs;a2=1-al;break;
case'NOTCH':b0=1;b1=-2*cs;b2=1;a0=1+al;a1=-2*cs;a2=1-al;break;
case'LS':b0=A*(A+1-(A-1)*cs+s);b1=2*A*(A-1-(A+1)*cs);b2=A*(A+1-(A-1)*cs-s);a0=A+1+(A-1)*cs+s;a1=-2*(A-1+(A+1)*cs);a2=A+1+(A-1)*cs-s;break;
case'HS':b0=A*(A+1+(A-1)*cs+s);b1=-2*A*(A-1+(A+1)*cs);b2=A*(A+1+(A-1)*cs-s);a0=A+1-(A-1)*cs+s;a1=2*(A-1-(A+1)*cs);a2=A+1-(A-1)*cs-s;break;
default:b0=1+al*A;b1=-2*cs;b2=1-al*A;a0=1+al/A;a1=-2*cs;a2=1-al/A;}
return[b0/a0,b1/a0,b2/a0,a1/a0,a2/a0];}
function bqDb(k,f,fs){const w=2*Math.PI*f/fs,c1=Math.cos(w),s1=Math.sin(w),c2=Math.cos(2*w),s2=Math.sin(2*w);
 const nr=k[0]+k[1]*c1+k[2]*c2,ni=-(k[1]*s1+k[2]*s2),dr=1+k[3]*c1+k[4]*c2,di=-(k[3]*s1+k[4]*s2);
 return 10*Math.log10((nr*nr+ni*ni)/(dr*dr+di*di));}
/* ---- the EQ on the speaker ----
 * An output has one list of bands. A file from REW takes the place of all
 * of it but the speaker's own high- and low-pass bands, so no old filter
 * stays beside a new one. */
const OUTS=['left','right'];
const bandsOf=(eq,o)=>(eq[o+'_filters']||[]).filter(f=>f.enabled);
const isOwn=f=>f.type==='HP'||f.type==='LP';
const ownOf=(eq,o)=>bandsOf(eq,o).filter(isOwn),eqOf=(eq,o)=>bandsOf(eq,o).filter(f=>!isOwn(f));
const eqKey=eq=>JSON.stringify(OUTS.map(o=>[bandsOf(eq,o),eq[o+'_preamp_db']||0]));
/* The EQ to send. p: the parsed file; outs: where it goes; keepOther: the
 * other driver's filters are from REW too and stay (one driver imported
 * after the other), from anywhere else (Room EQ) they go, so the two never
 * mix. Its level is the Preamp line's or 0 dB. */
function composeEq(eq,p,outs,keepOther){
 const fresh=p.filters.map(x=>x.f),body={enabled:true,channel_mode:eq.channel_mode||'stereo',left_preamp_db:eq.left_preamp_db||0,right_preamp_db:eq.right_preamp_db||0,left_filters:eq.left_filters||[],right_filters:eq.right_filters||[]};
 OUTS.forEach(o=>{
  if(!outs.includes(o)){if(!keepOther){body[o+'_filters']=ownOf(eq,o);body[o+'_preamp_db']=0;}return;}
  /* A high- or low-pass that the file has again is not kept twice. */
  const own=ownOf(eq,o).filter(k=>!fresh.some(f=>f.type===k.type&&Math.abs(f.frequency_hz-k.frequency_hz)<0.05&&Math.abs(f.q-k.q)<0.001));
  if(own.length+fresh.length>24)throw new Error(fresh.length+' filters'+(own.length?' and the '+own.length+' high- and low-pass the speaker keeps':'')+': an output takes at most 24');
  body[o+'_filters']=own.concat(fresh);body[o+'_preamp_db']=p.preamp!==null?p.preamp:0;});
 return body;}
window.rewParse=parseRew; /* the parser and its helpers, to check them from outside the page */
window.rewTest={parseRew,spkBq,bqDb,FS,composeEq,eqKey};

/* ---- the bar ---- */
const bar=document.createElement('div');bar.className='rew-bar';bar.hidden=true;bar.setAttribute('role','status');
bar.innerHTML="<i class='rew-dot'></i><div class='rew-txt'></div>"+(page?"<button type='button' class='rew-o'>Open</button>":'')+"<button type='button' class='rew-main rew-e'>Exit</button>";
const wrap=document.querySelector('.wrap')||document.body;wrap.insertBefore(bar,wrap.firstChild);
bar.querySelector('.rew-e').onclick=()=>post({action:'stop'}).then(()=>{if(ov)ov.hidden=true;});
if(page)bar.querySelector('.rew-o').onclick=()=>openWin();

function who(){return state.name?state.name:'';}
function drawBar(){
 bar.hidden=!state.active;if(!state.active)return;
 const t=bar.querySelector('.rew-txt');
 t.innerHTML=state.mac?'<b>REW:</b> only <b>'+e(who())+'</b> plays'+(state.way&&state.way!=='full'?' <span>('+WAYS[state.way]+')</span>':'')+(state.eq_on?'':' <span>· EQ off</span>')+(state.invert_tweeter?' <span>· tweeter inverted</span>':''):'<b>REW:</b> no speaker plays';
}

async function get(){
 try{const r=await fetch('/api/rew',{cache:'no-store'});if(r.ok)state=await r.json();}catch(x){}
 drawBar();if(ov&&!ov.hidden)drawWin();
}
async function post(body){
 busy=true;
 try{
  const r=await fetch('/api/rew',{method:'POST',headers:{'Content-Type':'application/json'},body:JSON.stringify(body)});
  const t=await r.text();let d=null;try{d=JSON.parse(t);}catch(x){}
  if(!d)throw new Error(t||('HTTP '+r.status));
  state=d;if(!d.success)msg(d.error||'Error',true);else msg('');
 }catch(x){msg(x.message||'The Streamer did not answer',true);}
 busy=false;drawBar();if(ov&&!ov.hidden)drawWin();return state;
}
function poll(){clearTimeout(timer);timer=setTimeout(async()=>{if(!busy)await get();poll();},ov&&!ov.hidden?1500:3000);}

/* ---- the window (/speakers) ---- */
let ov=null,nodes={},gwName='the Streamer',nowEq={},asking={}; /* nowEq: a speaker's EQ as last read, null: no answer */
function msg(t,err){if(!ov)return;const m=ov.querySelector('.rew-msg');m.textContent=t;m.className='rew-msg'+(err?' err':'');}
function buildWin(){
 ov=document.createElement('div');ov.className='rew-ov';ov.hidden=true;
 ov.innerHTML="<div class='rew-dlg' role='dialog' aria-modal='true' aria-labelledby='rew-t'>"+
  "<div class='rew-h'><h2 id='rew-t'>Set up with REW</h2><button type='button' class='rew-x' aria-label='Close'>&times;</button></div>"+
  "<p class='rew-hint'>In REW: output <b>AirPlay to <span class='rew-strm'></span></b>. Channel L or R (L+R plays 6 dB louder and clips from about -6 dBFS). No timing reference is needed. Only the speaker you click plays; the others stay silent. <b>Start with the volume low</b>: REW and the phone's volume set the level here, not the Streamer's Test level.</p>"+
  "<div class='rew-warn rew-mc' hidden>A surround stream is playing: the marked speaker plays its own channel, not L+R. Play stereo from REW.</div>"+
  "<div class='rew-warn rew-clip' hidden></div>"+
  "<div class='room rew-room'><div class='floor'></div><div class='ring'></div><div class='screen'></div><div class='seat' title='You'>"+SEAT+"</div></div>"+
  "<div class='rew-mix'></div>"+
  "<div class='rew-sel'></div>"+
  "<div class='rew-ways' role='group' aria-label='Driver' hidden><button type='button' data-w='full'>Whole</button><button type='button' data-w='woofer'>Woofer</button><button type='button' data-w='tweeter'>Tweeter</button></div>"+
  "<div class='rew-bihint rew-hint' hidden>A bi-amp speaker: <b>Whole</b>, and its filters to <b>both drivers</b>, corrects it as you hear it; Woofer or Tweeter one driver alone.</div>"+
  "<div class='rew-sws'><div class='rew-eqrow'><button type='button' class='rew-b rew-eqb' aria-pressed='false'><i class='rew-led'></i><span class='rew-eqt'>EQ on</span></button><small>Off: the speaker without its filters and level, to measure it for new ones; the crossover, polarity and delay stay.</small></div>"+
  "<label class='rew-sw rew-inv-l' hidden><input type='checkbox' class='rew-inv'><span>Invert the tweeter <small>(only while this mode is on)</small></span></label></div>"+
  "<div class='rew-imp' hidden><div class='rew-imp-h'>Filters from REW <small class='rew-imp-to'></small></div><div class='rew-now'></div>"+
  "<p>Paste REW's <b>Export filter settings as text</b> (Equaliser <b>Generic</b>) or an Equalizer APO file. They replace the old filters. The speaker's own high- and low-pass bands, the crossover, polarity and delay stay. A Preamp line sets the level.</p>"+
  "<textarea class='rew-in' spellcheck='false' placeholder='Filter  1: ON  PK       Fc   180.5 Hz  Gain  -3.40 dB  Q  4.905'></textarea>"+
  "<div class='rew-imp-row'><input type='file' class='rew-file' accept='.txt,text/plain' hidden><button type='button' class='rew-b rew-load'>Load .txt</button>"+
  "<label class='rew-to-l' hidden>Whole speaker, bi-amp: to <select class='rew-to'><option value='both'>both drivers</option><option value='woofer'>the woofer</option><option value='tweeter'>the tweeter</option></select></label></div>"+
  "<div class='rew-imp-err'></div><table class='rew-tab' hidden></table><svg class='rew-curve' viewBox='0 0 600 190' hidden role='img' aria-label='The filters as the speaker computes them'></svg><div class='rew-sum' aria-live='polite' hidden></div>"+
  "<div class='rew-imp-act'><span class='rew-imp-msg'></span><button type='button' class='rew-b rew-apply' disabled>Apply</button><button type='button' class='rew-b rew-main rew-save' disabled>Apply &amp; Save</button></div></div>"+
  "<div class='rew-act'><span class='rew-msg'></span><button type='button' class='rew-b rew-c'>Close</button><button type='button' class='rew-b rew-main rew-stop'>Exit REW mode</button></div></div>";
 document.body.appendChild(ov);
 const room=ov.querySelector('.rew-room');
 SPOTS.forEach(([ch,x,y])=>{const n=document.createElement('div');n.className='node';n.style.left=x+'%';n.style.top=y+'%';
  n.innerHTML="<div class='dot"+(ch>5?' top':'')+"'>"+short(ch)+"</div><div class='who'></div>";room.appendChild(n);
  nodes[ch]={el:n,who:n.querySelector('.who'),dot:n.querySelector('.dot'),macs:[]};
  n.onclick=()=>clickRole(ch);});
 ov.querySelector('.rew-x').onclick=closeWin;ov.querySelector('.rew-c').onclick=closeWin;
 ov.addEventListener('click',ev=>{if(ev.target===ov)closeWin();});
 document.addEventListener('keydown',ev=>{if(ev.key==='Escape'&&!ov.hidden)closeWin();});
 ov.querySelector('.rew-stop').onclick=()=>post({action:'stop'}).then(()=>{if(!state.active)closeWin();});
 ov.querySelectorAll('.rew-ways button').forEach(b=>b.onclick=()=>{if(state.mac)post({action:'select',mac:state.mac,way:b.dataset.w});});
 ov.querySelector('.rew-eqb').onclick=()=>post({action:'set',eq_on:!state.eq_on});
 ov.querySelector('.rew-inv').onchange=ev=>post({action:'set',invert_tweeter:ev.target.checked});
 const tin=ov.querySelector('.rew-in'),file=ov.querySelector('.rew-file');
 tin.addEventListener('input',()=>{impMsg('');drawImport();});
 ov.querySelector('.rew-load').onclick=()=>file.click();
 file.onchange=()=>{const f=file.files[0];if(!f)return;f.text().then(t=>{tin.value=t;file.value='';impMsg('');drawImport();});};
 ov.querySelector('.rew-to').onchange=()=>drawImport();
 ov.querySelector('.rew-apply').onclick=()=>applyImport('apply');
 ov.querySelector('.rew-save').onclick=()=>applyImport('both');
 fetch('/api/system/info').then(r=>r.json()).then(d=>{gwName=(d.info&&d.info.device_name)||gwName;ov.querySelector('.rew-strm').textContent=gwName;}).catch(()=>{});
 ov.querySelector('.rew-strm').textContent=gwName;
}
function select(mac){
 if(busy)return;
 if(mac&&mac===state.mac)mac=''; /* the marked one again: none plays */
 post({action:'select',mac,way:'full'});
 if(mac)learnBiamp(mac);
}
function clickRole(ch){const n=nodes[ch];if(!n||!n.macs.length)return;
 const i=n.macs.indexOf(state.mac);
 /* Two speakers in one role: the next one, then none. */
 select(i<0?n.macs[0]:i+1<n.macs.length?n.macs[i+1]:state.mac);}
async function speakerEq(mac,action,body){
 const r=await fetch('/api/speakers/eq?mac='+mac+'&action='+action,{method:'POST',headers:{'Content-Type':'application/json'},body:body?JSON.stringify(body):'',cache:'no-store'}),t=await r.text();
 if(!r.ok)throw new Error(t||('HTTP '+r.status));
 return JSON.parse(t);
}
/* The speaker's EQ and whether it is bi-amp. No answer: asked again with
 * the next poll. */
async function learnBiamp(mac){
 if(asking[mac])return;
 asking[mac]=true;
 try{const d=await speakerEq(mac,'get');nowEq[mac]=d;biamp[mac]=d.output_mode==='biamp';}
 catch(x){nowEq[mac]=null;}
 if(nowEq[mac])asking[mac]=false;else setTimeout(()=>{asking[mac]=false;},1000);
 drawWin();
}
function drawWin(){
 const byRole={},mix=[];
 for(const ch in nodes)nodes[ch].macs=[];
 speakers.forEach(s=>{if(s.channel===-1){mix.push(s);return;}const n=nodes[s.channel];if(n){n.macs.push(s.mac);(byRole[s.channel]=byRole[s.channel]||[]).push(s.name||s.ip);}});
 for(const ch in nodes){const n=nodes[ch],on=n.macs.length>0,sel=on&&n.macs.includes(state.mac);
  n.el.className='node'+(on?' on':'')+(sel?' live':on&&state.mac?' rew-off':'');
  n.who.textContent=sel?(speakers.find(s=>s.mac===state.mac)||{}).name||'':'';
  n.el.title=on?byRole[ch].join(', '):'No speaker';n.el.style.cursor=on?'pointer':'default';}
 const mx=ov.querySelector('.rew-mix');
 mx.innerHTML=mix.map(s=>"<button type='button' class='rew-chip"+(s.mac===state.mac?' on':'')+"' data-m='"+e(s.mac)+"'>Mono mix: "+e(s.name||s.ip)+"</button>").join('');
 mx.querySelectorAll('button').forEach(b=>b.onclick=()=>select(b.dataset.m));
 const sp=speakers.find(s=>s.mac===state.mac);
 ov.querySelector('.rew-sel').innerHTML=!state.active?'<span>The REW mode is off.</span>':state.mac?'Only <b>'+e(sp?(TITLE[sp.channel]||'')+' · '+(sp.name||sp.ip):state.name)+'</b> plays'+(state.way!=='full'?' <span>('+WAYS[state.way]+')</span>':''):'<span>Click a speaker: only it plays.</span>';
 const bi=!!(state.mac&&biamp[state.mac]);
 if(state.mac&&!nowEq[state.mac])learnBiamp(state.mac);
 const ways=ov.querySelector('.rew-ways');ways.hidden=!bi;
 ways.querySelectorAll('button').forEach(b=>{const on=b.dataset.w===state.way;b.classList.toggle('on',on);b.setAttribute('aria-pressed',on);});
 ov.querySelector('.rew-inv-l').hidden=!bi;
 const eqb=ov.querySelector('.rew-eqb');eqb.classList.toggle('on',!!state.eq_on);eqb.setAttribute('aria-pressed',state.eq_on?'true':'false');
 ov.querySelector('.rew-eqt').textContent=state.eq_on?'EQ on':'EQ off';ov.querySelector('.rew-inv').checked=!!state.invert_tweeter;
 ov.querySelector('.rew-bihint').hidden=!bi;
 ov.querySelector('.rew-mc').hidden=!state.multichannel;
 const cl=ov.querySelector('.rew-clip');cl.hidden=!state.clips;
 if(state.clips)cl.textContent='Clipping: '+state.clips+' samples above full scale'+(state.clip_peak_db?' (peak +'+state.clip_peak_db.toFixed(1)+' dB)':'')+'. Turn the level down in REW or on the Mac.';
 drawImport();
}
/* Which outputs the pasted filters go to: the marked driver; with "Whole"
 * on a bi-amp speaker the choice under the text (both drivers: the same
 * filters on both outputs, before their crossover, so on the whole
 * speaker); a speaker without bi-amp: both outputs. */
function importTarget(){
 const sp=speakers.find(s=>s.mac===state.mac);if(!sp)return null;
 const bi=!!biamp[state.mac],way=bi?(state.way==='full'?ov.querySelector('.rew-to').value:state.way):'both';
 return {mac:state.mac,sp,out:sp.board?sp.out:'',name:(TITLE[sp.channel]?TITLE[sp.channel]+' · ':'')+(sp.name||sp.ip),bi,way};
}
function targetText(tg){return tg.way==='both'?(tg.bi?'both drivers':tg.out?'its own EQ':'both outputs'):tg.way+' output';}
let parsed=null,impKey='',rewDone={},sent={}; /* by speaker, in this window: rewDone given filters from REW; sent the last file, if saved, and the EQ after it */
const cnt=(n,w)=>n+' '+(w||'')+'filter'+(n===1?'':'s');
const isRew=tg=>!!(rewDone[tg.mac]||tg.sp.eq_src==='rew');
/* The outputs a file goes to, by the speaker's own answer. */
function outsOf(tg,eq){const tw=eq.tweeter_output==='right'?'right':'left';
 return eq.output_mode!=='biamp'||tg.way==='both'?OUTS:[tg.way==='tweeter'?tw:(tw==='left'?'right':'left')];}
const fileKey=tg=>tg.way+'|'+ov.querySelector('.rew-in').value;
/* What this window gave the speaker last still plays there. */
const plays=tg=>{const s=sent[tg.mac],eq=nowEq[tg.mac];return s&&eq&&s.eq===eqKey(eq)?s:null;};
function drawNow(tg){
 const eq=nowEq[tg.mac],s=plays(tg);let h;
 if(!eq)h='<span>'+(eq===null?'The speaker did not answer.':'Reading the speaker…')+'</span>';
 else{const n=OUTS.map(o=>eqOf(eq,o).length),own=Math.max(...OUTS.map(o=>ownOf(eq,o).length)),tw=eq.tweeter_output==='right'?1:0;
  const d=new Date(tg.sp.eq_t||0),from={rew:'from REW',roomeq:'from Room EQ'}[tg.sp.eq_src];
  h='On the speaker now: <b>'+(n[0]===n[1]?(n[0]?cnt(n[0]):'no filters'):tg.bi?'woofer '+cnt(n[1-tw])+', tweeter '+cnt(n[tw]):'left '+cnt(n[0])+', right '+cnt(n[1]))+'</b>'+(s&&!s.saved?', not saved':'')+
   (own?' <span>and its own high- or low-pass, always kept</span>':'')+
   (from&&tg.sp.eq_t?'<br><span>Last saved '+from+', '+d.toLocaleDateString('en-GB',{day:'numeric',month:'short'})+' '+String(d.getHours()).padStart(2,'0')+':'+String(d.getMinutes()).padStart(2,'0')+'</span>':'');}
 const box=ov.querySelector('.rew-now');if(box._h!==h){box._h=h;box.innerHTML=h;}
}
/* What applying does, in a sentence or two. */
function sumText(tg,eq,n){
 const s=plays(tg);
 if(s&&s.key===fileKey(tg))return s.saved?'These filters are on the speaker, saved.':'These filters play now. Apply & Save keeps them after a restart.';
 const old=Math.max(...outsOf(tg,eq).map(o=>eqOf(eq,o).length)),a=n===1?' comes':' come';
 return (old?(old===1?'The old filter goes':'The '+old+' old filters go')+', '+n+' new'+a:cnt(n,'new ')+a)+(tg.way==='both'?'.':' on the '+tg.way+'. The '+(tg.way==='woofer'?'tweeter':'woofer')+(isRew(tg)?' keeps its filters.':'\'s filters go too: they are not from REW.'));
}
function drawImport(){
 const box=ov.querySelector('.rew-imp'),tg=state.active&&state.mac?importTarget():null;
 /* Another speaker or driver: its own file, nothing of the last one. */
 const key=tg?tg.mac+'|'+state.way:'';
 if(key!==impKey){impKey=key;ov.querySelector('.rew-in').value='';ov.querySelector('.rew-to').value='both';impMsg('');}
 box.hidden=!tg;if(!tg)return;
 const now=nowEq[tg.mac];drawNow(tg);
 ov.querySelector('.rew-to-l').hidden=!(tg.bi&&state.way==='full');
 ov.querySelector('.rew-imp-to').textContent='→ '+tg.name+' · '+targetText(tg);
 const text=ov.querySelector('.rew-in').value;parsed=text.trim()?parseRew(text):null;
 const err=ov.querySelector('.rew-imp-err'),tab=ov.querySelector('.rew-tab'),svg=ov.querySelector('.rew-curve');
 const errs=parsed?parsed.errors.map(x=>'Line '+x.n+': '+x.msg):[];
 if(parsed&&!parsed.errors.length&&!parsed.filters.length)errs.push('No filter in the text: a filter line starts with "Filter".');
 if(parsed&&!errs.length&&now)try{composeEq(now,parsed,outsOf(tg,now),true);}catch(x){errs.push(x.message);}
 err.textContent=errs.join('\n');
 const ok=!!(parsed&&parsed.filters.length&&!errs.length&&now),sum=ov.querySelector('.rew-sum');
 sum.hidden=!ok;sum.textContent=ok?sumText(tg,now,parsed.filters.length):'';
 ov.querySelector('.rew-apply').disabled=!ok;ov.querySelector('.rew-save').disabled=!ok;
 tab.hidden=!(parsed&&parsed.filters.length);svg.toggleAttribute('hidden',tab.hidden); /* an SVG has no .hidden */
 if(tab.hidden)return;
 const fmt=(v,d)=>v===null?'—':(+v).toFixed(d);
 tab.innerHTML='<tr><th>Type</th><th>Fc (Hz)</th><th>Gain (dB)</th><th>Q</th><th>Speaker</th></tr>'+parsed.filters.map(x=>'<tr><td>'+e(x.src.type)+'</td><td>'+fmt(x.src.fc,x.src.fc<1000?1:0)+'</td><td>'+fmt(x.src.g,2)+'</td><td>'+(x.src.q!==null?fmt(x.src.q,3):x.src.bw!==null?fmt(x.src.bw,3)+' oct':'—')+'</td><td><small>'+e(x.f.type)+' '+fmt(x.f.frequency_hz,x.f.frequency_hz<1000?1:0)+' Hz Q '+fmt(x.f.q,3)+'</small></td></tr>').join('')+
  (parsed.preamp!==null?'<tr><td>Preamp</td><td></td><td>'+fmt(parsed.preamp,1)+'</td><td></td><td></td></tr>':'');
 /* The curve: the filters (and the preamp) as the speaker computes them. */
 const W=600,H=190,L=34,R=8,T=8,B=22,N=240,pts=[];let lo=-6,hi=6;
 const ks=parsed.filters.map(x=>spkBq(x.f.type,x.f.frequency_hz,x.f.gain_db,x.f.q,FS));
 for(let i=0;i<=N;i++){const f=20*Math.pow(1000,i/N);let d=parsed.preamp||0;ks.forEach(k=>d+=bqDb(k,f,FS));pts.push([f,d]);lo=Math.min(lo,d);hi=Math.max(hi,d);}
 lo=Math.floor(lo/6)*6;hi=Math.ceil(hi/6)*6;
 const X=f=>L+(W-L-R)*Math.log10(f/20)/3,Y=d=>T+(H-T-B)*(hi-d)/(hi-lo);
 let s='';
 [20,50,100,200,500,1000,2000,5000,10000,20000].forEach(f=>{s+="<line class='g' x1='"+X(f)+"' x2='"+X(f)+"' y1='"+T+"' y2='"+(H-B)+"'/>";if([100,1000,10000].includes(f)||f===20)s+="<text x='"+X(f)+"' y='"+(H-6)+"' text-anchor='middle'>"+(f>=1000?f/1000+'k':f)+"</text>";});
 for(let d=lo;d<=hi;d+=6){s+="<line class='"+(d===0?'z':'g')+"' x1='"+L+"' x2='"+(W-R)+"' y1='"+Y(d)+"' y2='"+Y(d)+"'/><text x='"+(L-4)+"' y='"+(Y(d)+4)+"' text-anchor='end'>"+(d>0?'+':'')+d+"</text>";}
 s+="<path class='c' d='"+pts.map((p,i)=>(i?'L':'M')+X(p[0]).toFixed(1)+' '+Y(p[1]).toFixed(1)).join('')+"'/>";
 svg.innerHTML=s;
}
function impMsg(t,c){const m=ov.querySelector('.rew-imp-msg');m.textContent=t;m.className='rew-imp-msg'+(c?' '+c:'');}
async function applyImport(action){
 const tg=importTarget();if(!tg||!parsed||!parsed.filters.length)return;
 if(action==='both'&&!confirm('Save these filters on '+tg.name+'? They replace the EQ bands and the level of '+(tg.way==='both'?(tg.bi?'both drivers':tg.out?'this speaker only':'both outputs'):'its '+tg.way)+(tg.way!=='both'?' (and any not from REW on the other driver)':'')+'; its own high- and low-pass bands, the crossover, polarity and delay stay.'))return;
 impMsg('Sending…');
 try{
  const eq=await speakerEq(tg.mac,'get');
  /* A speaker that computes its filters the earlier way would play them
   * differently from REW. */
  if(eq.biquads!=='rbj')throw new Error('update '+tg.name+' first (Settings, Firmware): its firmware computes filters the earlier way, so it would play these differently from REW');
  if((eq.output_mode==='biamp')!==tg.bi)throw new Error('the speaker\'s outputs changed: pick it again');
  /* Changed since it was shown (a restart, another page): what is replaced
   * must be what the window says. */
  if(nowEq[tg.mac]&&eqKey(eq)!==eqKey(nowEq[tg.mac])){nowEq[tg.mac]=eq;drawImport();throw new Error('its filters changed meanwhile. See what is on the speaker now and press again');}
  const t=Date.now(),both=action==='both',key=fileKey(tg);
  await speakerEq(tg.mac,action+(both?'&src=rew&t='+t:''),composeEq(eq,parsed,outsOf(tg,eq),isRew(tg)));
  rewDone[tg.mac]=true;
  if(both)Object.assign(tg.sp,{eq_src:'rew',eq_t:t});
  impMsg((both?'Applied and saved on the speaker.':'Applied (not saved: a restart brings back the saved EQ).')+(state.eq_on?'':' To hear or measure them, EQ on.'),'ok');
  await learnBiamp(tg.mac);
  if(nowEq[tg.mac]){sent[tg.mac]={key,saved:both,eq:eqKey(nowEq[tg.mac])};drawImport();}
 }catch(x){impMsg('Not applied: '+(x.message||x),'err');}
}
async function openWin(){
 if(!ov)buildWin();
 ov.hidden=false;msg('');drawWin();poll();
 if(state.mac)learnBiamp(state.mac); /* its EQ may have changed since */
 if(!state.active)await post({action:'start'});
 ov.querySelector('.rew-x').focus();
}
function closeWin(){if(ov)ov.hidden=true;poll();}

if(page){
 opens.forEach(b=>{b.onclick=openWin;b.hidden=false;});
 document.querySelectorAll('.rew-only').forEach(e=>e.hidden=false);
 window.addEventListener('strm-speakers',ev=>{speakers=eachSpk(ev.detail);if(ov&&!ov.hidden)drawWin();});
}
get();poll();
})();
