/* The Streamer's music player on the Speakers page. It handles the USB Drive,
 * NAS and USB Audio buttons, the playback controls and the music library.
 * A file played while AirPlay or the radio plays takes the speakers over. */
(function () {
'use strict';
const css = `
.p-bar{position:relative;overflow:hidden;margin-bottom:14px}
.p-bar::before{content:'';position:absolute;left:0;right:0;top:0;height:2px;background:var(--glow)}
.p-art{flex:none;width:64px;height:64px;border-radius:12px;background:var(--panel2);border:1px solid var(--line);display:flex;align-items:center;justify-content:center;font-weight:700;font-size:12px;letter-spacing:.5px;color:var(--accent-2,#c4b2ff);overflow:hidden}
.p-art a{display:block;width:100%;height:100%}
.p-art img{width:100%;height:100%;object-fit:cover;display:block}
.p-seek{display:flex;align-items:center;gap:10px;margin-top:12px}
.p-seek span{font-size:11px;color:var(--muted);font-variant-numeric:tabular-nums;min-width:38px}
.p-seek span:last-child{text-align:right}
.p-seek input{flex:1;width:auto;padding:0;border:none;background:none;accent-color:var(--accent)}
.p-btns{display:flex;gap:8px;align-items:center}
.p-ib{width:40px;height:40px;border-radius:50%;border:1px solid var(--line2);background:none;color:var(--text);font-size:15px;cursor:pointer;display:flex;align-items:center;justify-content:center;font-family:inherit;padding:0}
.p-ib:hover{border-color:#fff}
.p-ib.main{width:46px;height:46px;background:#fff;color:#000;border-color:#fff;font-size:17px}
.p-ib.main:hover{background:#dcdcdc}
.p-ib:disabled{opacity:.35;cursor:not-allowed}
.p-gets{display:flex;flex-wrap:wrap;gap:6px;margin-top:12px}
.p-get{font-size:11px;padding:4px 10px;border-radius:10px;background:#0a0a0b;border:1px solid var(--line);color:var(--text);white-space:nowrap}
.p-get b{font-weight:600;margin-right:6px}
.p-get small{color:var(--muted);margin-left:6px}
.p-lib{display:flex;gap:14px;flex:1;min-height:0}
.p-pane{flex:1;min-width:0;display:flex;flex-direction:column;min-height:0}
.p-pane .p-list{flex:1;min-height:0}
@media(min-width:900px){.p-sheet.r-sheet{width:min(940px,94vw)}}
.p-tree{display:none;flex:none;width:240px;overflow-y:auto;border-right:1px solid var(--line);padding:6px 10px 6px 0;margin-top:12px;font-size:14px}
.p-tree.show{display:block}
.p-tree.pop{width:auto;border:1px solid var(--line2);border-radius:12px;background:var(--panel2);padding:6px;margin-top:10px;max-height:45vh}
.p-tn{display:flex;align-items:center;gap:4px;border-radius:8px;min-height:34px;color:var(--muted)}
.p-tn .ar{flex:none;width:26px;height:30px;display:flex;align-items:center;justify-content:center;background:none;border:0;color:var(--muted);font-size:12px;cursor:pointer;padding:0;font-family:inherit}
.p-tn .ar:hover{color:var(--text)}
.p-tn .tn{flex:1;min-width:0;text-align:left;background:none;border:0;color:inherit;font:inherit;font-size:14px;padding:6px;cursor:pointer;white-space:nowrap;overflow:hidden;text-overflow:ellipsis;border-radius:6px}
.p-tn .tn:hover{background:rgba(255,255,255,.06)}
.p-tn.path{color:var(--text)}
.p-tn.here{background:var(--accent-soft,rgba(139,92,255,.16));color:var(--accent-2,#c4b2ff)}
.p-tn.here .tn{font-weight:600}
.p-tn .wait{color:var(--muted);font-size:12px;padding-left:6px}
.p-row.came{border-color:var(--accent,#8b5cff)}
.p-tree .p-retry,.r-msg .p-retry{margin-left:8px;background:none;border:1px solid var(--line2);border-radius:999px;color:var(--text);font:inherit;font-size:12px;padding:4px 12px;cursor:pointer}
.p-list{overflow-y:auto;margin-top:10px;-webkit-overflow-scrolling:touch;display:flex;flex-direction:column;gap:6px;padding-bottom:4px}
.p-row{display:flex;align-items:center;gap:12px;background:#0a0a0b;border:1px solid var(--line);border-radius:14px;padding:11px 12px;cursor:pointer;color:var(--text);text-align:left;font-family:inherit;font-size:14px;width:100%;min-height:62px}
.p-row:hover{border-color:var(--line2)}
.p-row.on{box-shadow:0 0 0 2px var(--accent,#8b5cff);border-color:transparent}
.p-row.off{cursor:default;opacity:.38}
.p-row .ic{flex:none;width:40px;height:40px;border-radius:10px;background:var(--panel2);display:flex;align-items:center;justify-content:center;font-size:11px;font-weight:700;color:var(--accent-2,#c4b2ff);letter-spacing:.3px}
.p-row .ic.dir{background:var(--accent-soft,rgba(139,92,255,.16));color:var(--accent-2,#c4b2ff)}
.p-row .ic svg{width:24px;height:24px;fill:currentColor}
.p-row .ic img{width:100%;height:100%;object-fit:cover;border-radius:inherit;display:block}
.p-row .go{flex:none;color:var(--muted);font-size:20px;line-height:1;padding:0 4px}
.p-row .nm{flex:1;min-width:0;white-space:nowrap;overflow:hidden;text-overflow:ellipsis}
.p-row small{color:var(--muted);font-size:11px;white-space:nowrap}
.p-add{flex:none;background:none;border:1px solid var(--line2);border-radius:999px;color:var(--text);font-size:18px;width:38px;height:38px;cursor:pointer;padding:0;font-family:inherit}
.p-add:hover{border-color:#fff}
.p-tools{display:flex;gap:8px;align-items:center;margin-top:10px;flex-wrap:wrap}
.p-menu{display:flex;flex-direction:column;background:var(--panel2);border:1px solid var(--line2);border-radius:12px;padding:6px;margin:0 0 4px 52px}
.p-tools .p-menu{margin:0;flex-basis:100%}
.p-menu button{background:none;border:0;color:var(--text);text-align:left;padding:10px 12px;border-radius:8px;font-family:inherit;font-size:14px;cursor:pointer}
.p-menu button:hover{background:rgba(255,255,255,.06)}
.p-menu .lbl{font-size:11px;color:var(--muted);padding:8px 12px 2px;text-transform:uppercase;letter-spacing:1px}
.p-menu .new{color:var(--accent)}
.p-hd{flex:none;cursor:grab;touch-action:none;user-select:none;-webkit-user-select:none;color:var(--muted);font-size:20px;line-height:1;padding:8px 4px;letter-spacing:-3px}
.p-row.drag{opacity:.7;box-shadow:0 0 0 2px var(--accent,#8b5cff);border-color:transparent;cursor:grabbing}
.p-grp{display:flex;align-items:center;gap:12px;margin:14px 4px 2px;font-size:14px;font-weight:600;color:var(--text);min-width:0}
.p-grp .cv{position:relative;flex:none;width:48px;height:48px;border-radius:8px;background:var(--panel2);overflow:hidden;display:flex;align-items:center;justify-content:center;color:var(--accent-2,#c4b2ff)}
.p-grp .cv img{position:absolute;inset:0;width:100%;height:100%;object-fit:cover;display:block;opacity:0;transition:opacity .2s}
.p-grp .cv svg{width:22px;height:22px;fill:currentColor}
.p-grp .t{min-width:0;display:flex;flex-direction:column}
.p-grp span{overflow:hidden;text-overflow:ellipsis;white-space:nowrap}
.p-grp small{color:var(--muted);font-weight:400;white-space:nowrap;font-size:11px}
.p-seg{display:inline-flex;border:1px solid var(--line2);border-radius:999px;overflow:hidden}
.p-seg button{background:none;border:0;color:var(--muted);padding:9px 14px;font-family:inherit;font-size:13px;cursor:pointer}
.p-seg button.on{background:var(--accent-soft,rgba(139,92,255,.16));color:var(--text)}
.p-row .sub{display:block;font-size:11px;color:var(--muted);overflow:hidden;text-overflow:ellipsis}
.p-ib svg{width:20px;height:20px;fill:currentColor}
.np .p-art{width:230px;height:230px;border-radius:18px;font-size:26px;box-shadow:0 20px 44px rgba(0,0,0,.55)}
.np .p-bar{display:flex;flex-direction:column}
.np .p-seek{margin-top:auto;padding-top:22px}
.np .p-seek span{font-size:13px}
.p-ctl{display:flex;align-items:center;justify-content:space-between;gap:10px;margin-top:14px}
.p-side{display:flex;gap:8px;flex:1}
.p-side.r{justify-content:flex-end}
.np .p-ib{width:46px;height:46px}
.np .p-btns{gap:20px}
.np .p-btns .p-ib{border:none;width:54px;height:54px}
.np .p-btns .p-ib svg{width:30px;height:30px}
.np .p-ib.main{width:78px;height:78px;background:var(--play-bg,#fff);border:none;color:#000;box-shadow:0 8px 26px rgba(0,0,0,.45)}
.np .p-ib.main svg{width:30px;height:30px}
.p-volrow{display:flex;justify-content:center;margin-top:14px}
.p-volrow .r-vol{max-width:440px}
.np .p-gets{border-top:1px solid var(--line);padding-top:14px;margin-top:16px;justify-content:center}
@media(max-width:560px){.np .p-art{width:100%;height:auto;aspect-ratio:1/1}.p-ctl{flex-wrap:wrap;row-gap:12px}.np .p-btns{order:-1;width:100%;justify-content:center;gap:18px}}
.p-sheet.r-sheet{border-radius:12px 12px 0 0}
@media(min-width:760px){.p-sheet.r-sheet{border-radius:0}}
.p-sheet .r-head{border-bottom:1px solid var(--line);flex-wrap:nowrap;align-items:stretch}
.p-sheet .r-tabs{gap:22px;flex-wrap:nowrap;overflow-x:auto}
.p-sheet .r-tab{border:0;border-radius:0;background:none;color:var(--muted);padding:10px 0 9px;font-size:13px;font-weight:500;box-shadow:inset 0 -2px 0 transparent;white-space:nowrap}
.p-sheet .r-tab:hover{color:var(--text)}
.p-sheet .r-tab.on{background:none;color:var(--text);font-weight:600;box-shadow:inset 0 -2px 0 var(--accent,#8b5cff)}
.p-sheet .r-x{align-self:center}
.p-top{display:flex;align-items:center;gap:8px 12px;flex-wrap:wrap;padding:10px 0;border-bottom:1px solid var(--line)}
.p-top:empty{display:none}
.p-path{display:flex;align-items:center;flex-wrap:wrap;gap:2px;flex:1 1 240px;min-width:0;font-size:13px;color:var(--muted)}
.p-path:empty{display:none}
.p-nb{flex:none;width:30px;height:30px;border:1px solid var(--line2);border-radius:4px;background:none;color:var(--text);display:inline-flex;align-items:center;justify-content:center;cursor:pointer;padding:0;margin-right:6px;font-family:inherit}
.p-nb:hover,.p-nb.on{border-color:var(--text)}
.p-nb svg{width:16px;height:16px}
.p-cr{flex:none;background:none;border:0;border-radius:3px;color:var(--muted);font:inherit;font-size:13px;padding:3px 4px;cursor:pointer;max-width:220px;overflow:hidden;text-overflow:ellipsis;white-space:nowrap}
.p-cr:hover{color:var(--text);background:rgba(255,255,255,.06)}
.p-cr.cur{flex:0 1 auto;color:var(--text);font-weight:600;cursor:default;background:none}
.p-sep{flex:none;color:var(--muted);font-size:12px;padding:0 1px}
.p-cnt{flex:none;color:var(--muted);font-size:12px;margin-left:10px;white-space:nowrap}
.p-top .p-tools{margin:0 0 0 auto;flex:0 1 auto;gap:6px}
.p-top .p-tools:empty{display:none}
.p-sheet .p-tools .btn{border-radius:4px;padding:6px 12px;font-size:12px;font-weight:600;letter-spacing:0;display:inline-flex;align-items:center;gap:6px;white-space:nowrap}
.p-sheet .p-tools .btn svg{width:14px;height:14px}
.p-sheet .p-tools .msg{font-size:12px;color:var(--muted)}
.p-sheet .p-seg{border-radius:4px}
.p-sheet .p-seg button{padding:6px 12px;font-size:12px}
.p-sheet .p-list{gap:0;margin-top:0}
.p-sheet .p-row{background:none;border:0;border-bottom:1px solid var(--line);border-radius:0;min-height:48px;padding:7px 8px;font-size:14px}
.p-sheet .p-row:hover{background:rgba(255,255,255,.04)}
.p-sheet .p-row.on{box-shadow:none;background:var(--accent-soft,rgba(139,92,255,.16))}
.p-sheet .p-row.on .nm{color:var(--accent-2,#c4b2ff)}
.p-sheet .p-row.came{box-shadow:inset 3px 0 0 var(--accent,#8b5cff)}
.p-sheet .p-row.drag{box-shadow:inset 0 0 0 1px var(--accent,#8b5cff)}
.p-sheet .p-row .ic{width:32px;height:32px;border-radius:4px;font-size:10px}
.p-sheet .p-row .ic svg{width:18px;height:18px}
.p-sheet .p-add{border:0;border-radius:4px;width:30px;height:30px;color:var(--muted);display:inline-flex;align-items:center;justify-content:center}
.p-sheet .p-add:hover{background:rgba(255,255,255,.08);color:var(--text)}
.p-sheet .p-add svg{width:18px;height:18px}
.p-sheet .p-grp{margin:16px 8px 6px}
.p-sheet .p-grp .cv{width:40px;height:40px;border-radius:4px}
.p-sheet .p-menu{border-radius:6px}
.p-sheet .p-menu button{border-radius:4px}
.p-sheet .p-tree{margin-top:0;padding-top:10px}
.p-sheet .p-tree.pop{border-radius:6px}
.p-sheet .p-tn{border-radius:4px}
.p-sheet .p-tn .tn{border-radius:3px}
.p-sheet .p-tn{min-height:36px}
.p-sheet .p-tn .ar{width:30px;height:32px;border-radius:4px;color:var(--text)}
.p-sheet .p-tn .ar:hover{background:rgba(255,255,255,.08)}
.p-sheet .p-tn .ar svg{width:18px;height:18px}
.p-sheet .p-tn .more{flex:1;min-width:0;text-align:left;background:none;border:0;color:var(--muted);font:inherit;font-size:13px;padding:6px;cursor:pointer;font-style:italic}
.p-sheet .p-tn .more:hover{color:var(--text)}
.p-sheet .p-retry{border-radius:4px}
.p-sheet .r-msg{margin-top:8px}
.p-more{padding:14px 8px;text-align:center;color:var(--muted);font-size:12px;cursor:pointer}
`;
const el = (tag, cls, txt) => { const e = document.createElement(tag); if (cls) e.className = cls; if (txt !== undefined) e.textContent = txt; return e; };
const st = document.createElement('style'); st.textContent = css; document.head.appendChild(st);
const fetchJ = async (u, o) => { const r = await fetch(u, Object.assign({ cache: 'no-store' }, o)); if (!r.ok) throw new Error(await r.text() || r.status); return r.json(); };
/* qgen: the queue this page has; the answer leaves it out unless it changed */
const post = b => fetchJ('/api/player', { method: 'POST', headers: { 'Content-Type': 'application/json' }, body: JSON.stringify(Object.assign({ qgen: qGen }, b)) });

/* ---- the source buttons, the bar, the panel (the radio's look) ---- */
const usbDriveButton = document.getElementById('np-usb-drive');
const nasButton = document.getElementById('np-nas');
const usbAudioButton = document.getElementById('np-usb-audio');
const sourceStatus = document.getElementById('np-source-status');

const bar = el('div', 'panel p-bar'); bar.style.display = 'none';
const IC = {
  prev: "<svg viewBox='0 0 24 24' aria-hidden='true'><rect x='4' y='5' width='2.6' height='14' rx='1'/><path d='M19 5.5v13L8.5 12z'/></svg>",
  next: "<svg viewBox='0 0 24 24' aria-hidden='true'><rect x='17.4' y='5' width='2.6' height='14' rx='1'/><path d='M5 5.5v13L15.5 12z'/></svg>",
  play: "<svg viewBox='0 0 24 24' aria-hidden='true'><path d='M7 5v14l12-7z'/></svg>",
  pause: "<svg viewBox='0 0 24 24' aria-hidden='true'><rect x='6' y='5' width='4' height='14' rx='1.2'/><rect x='14' y='5' width='4' height='14' rx='1.2'/></svg>",
  queue: "<svg viewBox='0 0 24 24' aria-hidden='true'><path d='M3 5h13v2H3zm0 6h13v2H3zm0 6h9v2H3zm15-2h2v3h3v2h-3v3h-2v-3h-3v-2h3z'/></svg>",
  lib: "<svg viewBox='0 0 24 24' aria-hidden='true'><path d='M4 3h2v18H4zm4 0h2v18H8zm4.6.6 1.9-.7 5.5 16.9-1.9.6z'/></svg>"
};
const npH = el('div', 'np-h'), bSrc = el('span', '', 'USB'); npH.append(el('h2', '', 'Now playing'), bSrc);
const art = el('div', 'p-art'), bKick = el('div', 'p-kick'), bName = el('div', 'r-name'), bSub = el('div', 'r-title'), bChips = el('div', 'r-chips');
const bTxt = el('div', 'r-txt'); bTxt.append(bKick, bName, bSub, bChips);
const row = el('div', 'r-row'); row.append(art, bTxt);
const pos = el('input', 'playback-range'); pos.type = 'range'; pos.min = 0; pos.max = 1; pos.step = 0.1; pos.value = 0; pos.setAttribute('aria-label', 'Position');
const tPos = el('span', '', '0:00'), tDur = el('span', '', '0:00');
const seekRow = el('div', 'p-seek'); seekRow.append(tPos, pos, tDur);
const bPrev = el('button', 'p-ib'), bPlay = el('button', 'p-ib main'), bNext = el('button', 'p-ib');
const bUp = el('button', 'p-ib'), bLib = el('button', 'p-ib');
[bPrev, bPlay, bNext, bUp, bLib].forEach(b => { b.type = 'button'; });
bPrev.innerHTML = IC.prev; bNext.innerHTML = IC.next; bPlay.innerHTML = IC.pause; bUp.innerHTML = IC.queue; bLib.innerHTML = IC.lib;
bPrev.title = 'Previous (the start of this one after 3 s)'; bNext.title = 'Next'; bPlay.title = 'Pause'; bUp.title = 'Up next'; bLib.title = 'Library';
[bPrev, bPlay, bNext, bUp, bLib].forEach(b => b.setAttribute('aria-label', b.title));
const btns = el('div', 'p-btns'); btns.append(bPrev, bPlay, bNext);
const vol = el('input', 'playback-range'); vol.type = 'range'; vol.min = 0; vol.max = 100; vol.step = 1; vol.setAttribute('aria-label', 'Player volume');
const volT = el('span'); const volBox = el('div', 'r-vol'); volBox.append(el('span', '', 'Volume'), vol, volT);
const bStop = el('button', 'btn sec', 'Stop'); bStop.type = 'button';
const left = el('div', 'p-side'), right = el('div', 'p-side r'); left.append(bUp, bLib); right.append(bStop);
const ctl = el('div', 'p-ctl'); ctl.append(left, btns, right);
const volRow = el('div', 'p-volrow'); volRow.append(volBox);
const gets = el('div', 'p-gets');
bar.append(npH, row, seekRow, ctl, volRow, gets);
const slot = document.getElementById('np'), room = document.querySelector('.wrap > .panel');
if (slot) slot.insertBefore(bar, document.getElementById('np-src')); else if (room) room.parentNode.insertBefore(bar, room);

const root = el('div'); document.body.appendChild(root);
requestAnimationFrame(() => requestAnimationFrame(() => root.classList.add('r-ready')));
const shade = el('div', 'r-shade'), sheet = el('div', 'r-sheet'); sheet.setAttribute('role', 'dialog'); sheet.setAttribute('aria-label', 'Music library');
root.append(shade, sheet);
const tabs = el('div', 'r-tabs'), x = el('button', 'r-x', 'Close ✕');
const head = el('div', 'r-head'); head.append(tabs, x);
const msg = el('div', 'r-msg'), path = el('div', 'p-path'), tools = el('div', 'p-tools'), list = el('div', 'p-list');
/* the USB tab: the folder tree on the left (wide) or over the list (narrow) */
const tree = el('div', 'p-tree'), pane = el('div', 'p-pane'), lib = el('div', 'p-lib');
tree.setAttribute('aria-label', 'Folders');
const navTop = el('div', 'p-top'); navTop.append(path, tools);
pane.append(navTop, list); lib.append(tree, pane);
sheet.classList.add('p-sheet');
sheet.append(el('div', 'r-grip'), head, msg, lib);
let tab = 'usb';
try { tab = localStorage.getItem('playerTab') || 'usb'; } catch (e) {}
[['usb', 'USB'], ['nas', 'NAS'], ['lists', 'Playlists'], ['next', 'Up next']].forEach(([k, t]) => { const b = el('button', 'r-tab', t); b.type = 'button'; b.dataset.k = k; b.onclick = () => show(k); tabs.appendChild(b); });

/* ---- state ---- */
let cur = null, dir = '/', entries = [], speakers = [], dragging = false, seeking = false, pollT = null;
/* the queue as last sent, by its generation: the poll asks only for a change */
let qCache = [], qGen = -1, qMeta = [];
let lastKib = {}, lastT = 0, kbps = {};
try { dir = localStorage.getItem('playerDir') || '/'; } catch (e) {}
/* All songs: the folder's songs and its subfolders', by folder (deep=1) */
let deepMode = false, deep = null;
try { deepMode = localStorage.getItem('playerDeep') === '1'; } catch (e) {}
const ROLE_IX = { mix: -1, L: 0, R: 1, C: 2, LFE: 3, Ls: 4, Rs: 5, Lrs: 6, Rrs: 7 };
const ROLE_NAME = { mix: 'Mono mix', L: 'Left', R: 'Right', C: 'Centre', LFE: 'Subwoofer', Ls: 'Surround L', Rs: 'Surround R', Lrs: 'Top L', Rrs: 'Top R' };
const mmss = s => { s = Math.max(0, Math.floor(s || 0)); const h = Math.floor(s / 3600), m = Math.floor(s / 60) % 60, ss = String(s % 60).padStart(2, '0'); return h ? h + ':' + String(m).padStart(2, '0') + ':' + ss : m + ':' + ss; };
const baseName = u => { const n = (u || '').split('/').pop() || u || ''; return n.replace(/\.[^.]+$/, ''); };
const folderOf = u => { const p = (u || '').replace(/^usb:/, '').split('/'); p.pop(); return p.join('/'); };
const join = (d, n) => (d.endsWith('/') ? d : d + '/') + n;
const FOLDER = '<svg viewBox="0 0 24 24" aria-hidden="true"><path d="M3 6.5A2.5 2.5 0 0 1 5.5 4h4.2l2 2.2h6.8A2.5 2.5 0 0 1 21 8.7v8.8a2.5 2.5 0 0 1-2.5 2.5h-13A2.5 2.5 0 0 1 3 17.5z"/></svg>';
function setMsg(t, err) { msg.textContent = t || ''; msg.className = 'r-msg' + (err ? ' err' : ''); }
/* the side panel's line icons */
const lineIcon = (d, fill) => '<svg viewBox="0 0 24 24" aria-hidden="true" fill="' + (fill ? 'currentColor' : 'none') + '" stroke="' + (fill ? 'none' : 'currentColor') +
  '" stroke-width="2" stroke-linecap="round" stroke-linejoin="round"><path d="' + d + '"/></svg>';
const NI = {
  back: lineIcon('M15 5l-7 7 7 7'),
  tree: lineIcon('M4 6h16M4 12h16M4 18h16'),
  add: lineIcon('M4 6h11M4 12h11M4 18h7M18 14v7M14.5 17.5h7'),
  remove: lineIcon('M6 6l12 12M18 6L6 18'),
  play: lineIcon('M7 5v14l12-7z', true),
  find: lineIcon('M20 11a8 8 0 1 0-2.3 5.7M20 4v7h-7'),
  shut: lineIcon('M9 6l6 6-6 6'),
  open: lineIcon('M6 9l6 6 6-6'),
  plus: lineIcon('M12 5v14M5 12h14')
};
function iconButton(cls, icon, label, fn) {
  const b = el('button', cls); b.type = 'button'; b.innerHTML = icon;
  b.title = label; b.setAttribute('aria-label', label);
  if (fn) b.onclick = fn;
  return b;
}
/* The line above the list: back, crumbs (the last is where you are), a
 * count. On a narrow screen a long way shows first › … › parent › here,
 * and … shows it whole (redraw: draws the bar again). Returns the count,
 * for later changes. */
function navBar({ back, lead, crumbs, count, redraw }) {
  path.textContent = ''; path.className = 'p-path';
  if (back) path.appendChild(iconButton('p-nb', NI.back, 'Back', back));
  if (lead) path.appendChild(lead);
  const narrow = (sheet.clientWidth || window.innerWidth) < 560;
  if (narrow && !crumbsOpen && redraw && crumbs.length > 3)
    crumbs = [crumbs[0], ['…', () => { crumbsOpen = true; redraw(); }]].concat(crumbs.slice(-2));
  crumbs.forEach(([label, fn], i) => {
    if (i) path.appendChild(el('span', 'p-sep', '›'));
    const last = i === crumbs.length - 1;
    const b = el('button', 'p-cr' + (last ? ' cur' : ''), label); b.type = 'button'; b.title = label;
    if (!last && fn) b.onclick = fn;
    path.appendChild(b);
  });
  const c = el('span', 'p-cnt', count || ''); path.appendChild(c);
  return c;
}
function chip(t, c) { return el('span', 'chip ' + c, t); }

/* ---- the folder tree ----
 * Folders only. The path to where you are is open and the folder you are in
 * is marked; the arrow opens a folder in the tree without going there, its
 * name goes there. A folder's subfolders are read when it is first opened in
 * the tree (or visited) and kept until the library is opened again. */
const kids = {};             /* folder -> its subfolders' names, once read */
const opened = new Set(['/']);
let treePop = false;         /* narrow: the tree shown over the list */
const wideQ = window.matchMedia('(min-width: 900px)');
const isWide = () => wideQ.matches;
const ancestors = d => { const p = d.split('/').filter(Boolean), out = ['/']; p.forEach((x, i) => out.push('/' + p.slice(0, i + 1).join('/'))); return out; };
/* One tree read at a time (the Streamer answers one request at a time and
 * also serves the list, the covers and the status); a failed read shows
 * Try again instead of Reading… for ever. kids[d]: undefined not read,
 * null being read, false failed, an array once read. */
let treeReads = Promise.resolve();
function readKids(d) {
  if (kids[d] !== undefined && kids[d] !== false) return;
  kids[d] = null;
  treeReads = treeReads.then(async () => {
    try {
      const r = await fetchJ('/api/player/files?path=' + encodeURIComponent(d));
      kids[d] = r.usb === 'ready' && !r.error ? (r.entries || []).filter(e => e.dir).map(e => e.name) : [];
    } catch (e) { kids[d] = false; }
    drawTree(false);
  });
}
function treeNode(d, depth, box) {
  const here = d === dir, onPath = dir === d || dir.startsWith(d === '/' ? '/' : d + '/');
  const open = opened.has(d), k = kids[d], leaf = Array.isArray(k) && !k.length;
  const row = el('div', 'p-tn' + (here ? ' here' : onPath ? ' path' : ''));
  row.style.paddingLeft = (depth * 14) + 'px';
  const ar = el('button', 'ar'); ar.type = 'button'; if (!leaf) ar.innerHTML = open ? NI.open : NI.shut;
  ar.setAttribute('aria-label', (open ? 'Close ' : 'Open ') + nameOf(d));
  if (!leaf) ar.onclick = () => { if (open) opened.delete(d); else { opened.add(d); readKids(d); } drawTree(false); };
  const nm = el('button', 'tn', nameOf(d)); nm.type = 'button'; nm.title = nameOf(d);
  nm.onclick = () => { if (!isWide()) { treePop = false; layoutTree(); } if (d !== dir) openDir(d); else drawPath(); };
  row.append(ar, nm); box.appendChild(row);
  if (open && !leaf) {
    if (Array.isArray(k)) k.forEach(c => treeNode(join(d, c), depth + 1, box));
    else {
      const w = el('div', 'p-tn'); w.style.paddingLeft = ((depth + 1) * 14 + 26) + 'px';
      if (k === false) {
        w.appendChild(el('span', 'wait', 'Not read.'));
        const b = el('button', 'p-retry', 'Try again'); b.type = 'button'; b.onclick = () => { readKids(d); drawTree(false); };
        w.appendChild(b);
      } else {
        if (k === undefined) setTimeout(() => readKids(d)); /* open but never asked */
        w.appendChild(el('span', 'wait', 'Reading\u2026'));
      }
      box.appendChild(w);
    }
  }
}
/* toHere: scroll the tree to the folder you are in */
function drawTree(toHere) {
  if (!tree.classList.contains('show')) return;
  const top = tree.scrollTop;
  tree.textContent = '';
  if (tab === 'usb') treeNode('/', 0, tree);
  else if (tab === 'nas') (nasServers || []).forEach(s => ntNode(ntRoot(s), 0, tree));
  tree.scrollTop = top;
  const h = toHere && tree.querySelector('.p-tn.here');
  if (h) h.scrollIntoView({ block: 'nearest' });
}
/* where the tree goes: beside the list, over it, or nowhere (the NAS tab:
 * once it knows a server) */
function layoutTree() {
  const on = (tab === 'usb' || (tab === 'nas' && !!nasServers?.length)) && (isWide() || treePop);
  tree.classList.toggle('show', on);
  tree.classList.toggle('pop', on && !isWide());
  if (isWide()) { if (tree.parentNode !== lib) lib.insertBefore(tree, pane); }
  else if (tree.parentNode !== pane) pane.insertBefore(tree, list);
  if (on) drawTree(true);
}
wideQ.addEventListener('change', () => { treePop = false; layoutTree(); if (tab === 'usb') drawPath(); else if (tab === 'nas') drawNas(); });

/* ---- the drive ----
 * One folder at a time: a newer click cancels the older request, and the
 * path, title and list change together with the answer, never before.
 * Coming back up, the folder you came from is marked and in view; any
 * other folder opens where you left it (this visit). */
let navSeq = 0, navAbort = null, cameFrom = null, crumbsOpen = false;
const scrollAt = {};
const nameOf = d => d === '/' ? 'USB' : d.split('/').filter(Boolean).pop();
const parentOf = d => '/' + d.split('/').filter(Boolean).slice(0, -1).join('/');
function retryMsg(t, fn) {
  msg.textContent = t; msg.className = 'r-msg err';
  const b = el('button', 'p-retry', 'Try again'); b.type = 'button'; b.onclick = fn; msg.appendChild(b);
}
async function openDir(d, missing) {
  if (tab !== 'usb') { dir = d; try { localStorage.setItem('playerDir', d); } catch (e) {} return; }
  if (list.dataset.dir) scrollAt[list.dataset.dir] = list.scrollTop;
  const my = ++navSeq, from = dir;
  if (navAbort) navAbort.abort();
  navAbort = new AbortController();
  if (!list.dataset.dir) { list.textContent = ''; list.appendChild(el('div', 'r-empty', 'Reading the drive…')); }
  else setMsg('Opening ' + nameOf(d) + '…');
  let r;
  try { r = await fetchJ('/api/player/files?path=' + encodeURIComponent(d), { signal: navAbort.signal }); }
  catch (e) {
    if (my !== navSeq) return; /* a newer click took over */
    retryMsg('The Streamer did not answer.', () => openDir(d, missing));
    if (!list.dataset.dir) { list.textContent = ''; list.appendChild(el('div', 'r-empty', 'Nothing read yet.')); }
    return;
  }
  if (my !== navSeq) return;
  if (r.usb === 'ready' && r.error && d !== '/') { delete kids[d]; delete kids[parentOf(d)]; openDir(parentOf(d), missing || nameOf(d)); return; } /* the nearest folder still there */
  dir = d; try { localStorage.setItem('playerDir', d); } catch (e) {}
  crumbsOpen = false;
  const under = d === '/' ? '/' : d + '/';
  cameFrom = from && from !== d && from.startsWith(under) ? from.slice(under.length).split('/')[0] : null;
  setMsg(missing ? '“' + missing + '” is no longer on the drive: this is the nearest folder.' : '', !!missing);
  if (r.usb !== 'ready') {
    for (const k in kids) delete kids[k];
    drawTree(false); entries = []; deep = null; list.dataset.dir = '';
    drawPath(); tools.textContent = ''; list.textContent = '';
    list.appendChild(el('div', 'r-empty', r.usb === 'sound card' ? cardText() : r.usb === 'not FAT32' ? 'The drive is not FAT32 (exFAT, NTFS, APFS and ext4 are not read).' : r.usb === 'no drive' ? 'Plug a FAT32 USB drive into the Streamer.' : 'The USB drive: ' + r.usb));
    if (r.usb === 'sound card') tools.appendChild(libraryButton('Use USB for music', () => switchPort(false)));
    return;
  }
  entries = r.entries || []; deep = null;
  list.dataset.dir = d;
  kids[d] = entries.filter(e => e.dir).map(e => e.name);
  ancestors(d).forEach(a => { opened.add(a); readKids(a); });
  drawTree(true);
  drawPath();
  if (deepMode && hasSub()) { drawTools(r.more); if (await loadDeep(d)) samePlace(d); return; }
  drawTools(r.more); drawList(); samePlace(d);
}
/* Back up: the folder you came from in view; else where you left it. */
function samePlace(d) {
  const row = cameFrom && [...list.children].find(x => x.dataset.name === cameFrom);
  if (row) { row.classList.add('came'); row.scrollIntoView({ block: 'center' }); }
  else list.scrollTop = scrollAt[d] || 0;
}
const hasSub = () => entries.some(e => e.dir);
async function loadDeep(d) {
  list.textContent = ''; list.appendChild(el('div', 'r-empty', 'Reading the songs in the subfolders…'));
  let r; try { r = await fetchJ('/api/player/files?deep=1&path=' + encodeURIComponent(d)); } catch (e) { list.textContent = ''; list.appendChild(el('div', 'r-empty', 'The Streamer did not answer.')); return null; }
  if (tab !== 'usb' || dir !== d) return null;
  deep = r;
  if (deepMode) { drawTools(); drawDeep(); drawSub(); }
  return r;
}
/* the urls of All songs, in order */
const deepUrls = () => ((deep && deep.groups) || []).flatMap(g => g.songs.map(x => 'usb:' + join(g.dir ? join(dir, g.dir) : dir, x.name)));
function drawDeep() {
  list.textContent = '';
  const gs = (deep && deep.groups) || [];
  if (!gs.length) { list.appendChild(el('div', 'r-empty', 'No songs here or in the subfolders.')); return; }
  const playing = cur && cur.active ? cur.url : '';
  let k = 0;
  gs.forEach(g => {
    const h = el('div', 'p-grp'), cv = el('div', 'cv'), t = el('div', 't');
    if (g.dir && !list.querySelector('[data-name="' + CSS.escape(g.dir.split('/')[0]) + '"]')) h.dataset.name = g.dir.split('/')[0];
    cv.innerHTML = FOLDER; /* until the cover comes, or when there is none */
    /* in the page (lazy loading waits for that), shown once it is there */
    const im = el('img'); im.alt = ''; im.loading = 'lazy';
    im.onload = () => { im.style.opacity = 1; };
    im.src = '/api/player/cover?folder=' + encodeURIComponent(g.dir ? join(dir, g.dir) : dir);
    cv.appendChild(im);
    t.append(el('span', '', g.dir ? g.dir.split('/').pop() : 'This folder'), el('small', '', (g.dir && g.dir.includes('/') ? g.dir.split('/').slice(0, -1).join(' › ') + ' · ' : '') + (g.songs.length === 1 ? '1 song' : g.songs.length + ' songs')));
    h.append(cv, t);
    list.appendChild(h);
    g.songs.forEach(x => {
      const i = k++, url = 'usb:' + join(g.dir ? join(dir, g.dir) : dir, x.name);
      const r = el('div', 'p-row'); r.tabIndex = 0;
      r.append(el('div', 'ic', (x.type || '·').toUpperCase().slice(0, 4)), el('div', 'nm', x.name));
      const add = iconButton('p-add', NI.add, 'Add to Up next or a playlist', ev => { ev.stopPropagation(); addMenu(r, [url], url, true); });
      r.append(add);
      if (url === playing) r.classList.add('on');
      r.onclick = () => playUrls(deepUrls(), i, x.name);
      r.onkeydown = ev => { if (ev.key === 'Enter') { ev.preventDefault(); r.click(); } };
      list.appendChild(r);
    });
  });
}
async function playUrls(urls, i, name) {
  if (!urls.length) return;
  setMsg((cur && cur.active ? 'Switching to ' : 'Starting ') + (name || baseName(urls[i])) + '…');
  try { render(await post({ cmd: 'play', urls: urls.slice(i, i + QMAX), index: 0 })); close(); } catch (e) { setMsg(String(e.message || e), true); }
  poll(500);
}
async function deepAll() { const r = deep || await loadDeep(dir); return r ? deepUrls() : []; }
let pathSub = null;
function drawPath() {
  path.textContent = ''; pathSub = null;
  if (tab !== 'usb') return;
  const parts = dir.split('/').filter(Boolean);
  const all = [['USB', '/']].concat(parts.map((p, i) => [p, '/' + parts.slice(0, i + 1).join('/')]));
  let lead = null;
  if (!isWide()) { /* narrow: the tree over the list, on request */
    lead = iconButton('p-nb' + (treePop ? ' on' : ''), NI.tree, 'Folders', () => { treePop = !treePop; layoutTree(); drawPath(); });
    lead.setAttribute('aria-expanded', String(treePop));
  }
  pathSub = navBar({
    back: parts.length ? () => openDir(parentOf(dir)) : null, lead, redraw: drawPath,
    crumbs: all.map(c => [c[0], () => openDir(c[1])])
  });
  drawSub();
}
/* Under the name: what the folder holds, or where All songs come from. */
function drawSub() {
  if (!pathSub) return;
  const n = (k, one, many) => k === 1 ? '1 ' + one : k + ' ' + many;
  if (deepMode && hasSub()) {
    pathSub.textContent = 'Songs in ' + nameOf(dir) + ' and its subfolders' + (deep ? ' · ' + n(deep.songs || 0, 'song', 'songs') + (deep.more ? ' (the first ' + QMAX + ')' : '') : '');
    return;
  }
  const f = entries.filter(e => e.dir).length, sg = entries.filter(e => !e.dir && e.play && !isList(e)).length;
  pathSub.textContent = [f ? n(f, 'folder', 'folders') : '', sg ? n(sg, 'song', 'songs') : ''].filter(Boolean).join(' · ') || 'Empty';
}
const isList = e => e.type === 'm3u' || e.type === 'm3u8';
const playable = () => entries.filter(e => !e.dir && e.play && !isList(e));
function drawTools(more) {
  tools.textContent = '';
  if (tab !== 'usb') return;
  const n = playable().length, sub = hasSub();
  if (sub) { /* Folders or All songs */
    const seg = el('div', 'p-seg');
    [['Folders', false], ['All songs', true]].forEach(([t, v]) => {
      const b = el('button', deepMode === v ? 'on' : '', t); b.type = 'button';
      b.onclick = () => { if (deepMode === v) return; deepMode = v; try { localStorage.setItem('playerDeep', v ? '1' : '0'); } catch (e) {} drawTools(more); drawSub(); if (v) { if (deep) drawDeep(); else loadDeep(dir); } else drawList(); };
      seg.appendChild(b);
    });
    tools.appendChild(seg);
  }
  if (sub && deepMode) {
    const c = deep ? deep.songs || 0 : null;
    if (c !== 0) {
      const b = libraryButton('Play all', async () => playUrls(await deepAll(), 0), 'btn', NI.play);
      const a = libraryButton('Add to playlist', async () => { const u = await deepAll(); if (u.length) addMenu(tools, u, 'all:' + dir, false); });
      tools.append(b, a);
    }
    if (deep && deep.more) tools.appendChild(el('span', 'msg', 'The first ' + QMAX + ' songs.'));
  } else {
    if (n) {
      const b = libraryButton('Play all', () => playFrom(0), 'btn', NI.play);
      const a = libraryButton('Add to playlist', () => addMenu(tools, playable().map(e => 'usb:' + join(dir, e.name)), n + ' songs', false));
      tools.append(b, a);
    }
    if (sub) tools.appendChild(libraryButton('Play with subfolders', async () => playUrls(await deepAll(), 0)));
    if (more) tools.appendChild(el('span', 'msg', 'The first 400 shown.'));
  }
}
/* ---- the USB port: the drive or the sound card (strm_uac.h) ---- */
function cardText() {
  const c = (cur && cur.usb && cur.usb.card) || {};
  return 'The USB port is the Streamer\'s sound card. ' + (c.connected
    ? 'A computer uses it' + (c.playing ? ', playing (' + c.out_bits + ' bits)' : '') + (c.recording ? ', recording from the microphone' : '') + '.'
    : 'Connect a computer to it: it shows up as a sound card at 44.1 kHz / 16 bit.');
}
const cardMode = () => !!(cur && cur.usb && cur.usb.port === 'card');
let switching = null; /* the port asked for, until the restarted Streamer reports it */
function setUsbSwitching(mode) {
  switching = mode;
  usbAudioButton.disabled = usbDriveButton.disabled = !!mode;
  sourceStatus.textContent = mode ? 'Restarting…' : '';
}
async function switchPort(toCard) {
  const note = toCard
    ? 'Use the USB port as a sound card? The Streamer restarts, and a computer on its USB port plays to the speakers (44.1 kHz / 16 bit). The USB stick is not read until you switch back.' +
      ' The port\'s 5 V is the Streamer\'s own (the S3 with its 5 V pad, the FireBeetle P4\'s high-speed port): connect the computer through a USB power blocker, which cuts VBUS, or power the Streamer from that port only.'
    : 'Use the USB port for the USB stick again? The Streamer restarts, and the computer no longer plays through it.';
  if (!confirm(note)) return;
  setUsbSwitching(toCard ? 'card' : 'drive');
  try { await post({ cmd: 'usb_port', mode: switching }); }
  catch (e) { alert('The port was not switched: ' + (e.message || e)); setUsbSwitching(null); }
}
function drawSources(d, active, usbFile) {
  const u = d.usb, card = u?.card;
  if (switching && u?.port === switching) setUsbSwitching(null);
  usbDriveButton.hidden = !u;
  usbAudioButton.hidden = !u?.port;
  nasButton.hidden = false;
  const fileState = d.state === 'playing' ? 'playing' : active ? 'active' : d.state === 'failed' ? 'error' : '';
  /* NAS only for a song from a DLNA server the Streamer found (d.nas); a link
   * to any other web server lights neither button. */
  const onDrive = usbFile || !d.url;
  const onNas = !usbFile && !!d.nas;
  setPlaybackSource(usbDriveButton, onDrive ? fileState : '');
  setPlaybackSource(nasButton, onNas ? fileState : '');
  const cardHasSpeakers = !active && card?.speakers;
  const cardPlaying = cardHasSpeakers && card.state === 'playing' && card.playing;
  setPlaybackSource(usbAudioButton, cardPlaying ? 'playing' : cardHasSpeakers ? 'active' : cardMode() ? 'ready' : '');
  const fileError = d.state === 'failed' && d.message ? 'Last file: ' + d.message : '';
  usbDriveButton.title = (onDrive && fileError) || 'Browse music on the USB drive';
  nasButton.title = (onNas && fileError) || 'Browse music on the network';
  usbAudioButton.title = cardMode() ? 'The Streamer is in USB sound card mode' : 'Use the Streamer as a USB sound card (the Streamer restarts)';
}
usbAudioButton.onclick = () => { if (!cardMode()) switchPort(true); };
const sizeOf = b => b >= 1e9 ? (b / 1e9).toFixed(1) + ' GB' : b >= 1e6 ? (b / 1e6).toFixed(1) + ' MB' : Math.round(b / 1e3) + ' kB';
function drawList() {
  list.textContent = '';
  if (!entries.length) { list.appendChild(el('div', 'r-empty', 'Nothing here.')); return; }
  const playing = cur && cur.active ? cur.url : '';
  entries.forEach(e => {
    const r = el('div', 'p-row'); r.tabIndex = 0; r.dataset.name = e.name;
    const ic = el('div', e.dir || isList(e) ? 'ic dir' : 'ic', e.dir ? '' : isList(e) ? 'LIST' : (e.type || '·').toUpperCase().slice(0, 4));
    if (e.dir) ic.innerHTML = FOLDER;
    const nm = el('div', 'nm', e.dir ? e.name : e.name);
    r.append(ic, nm);
    if (e.dir) {
      r.append(el('span', 'go', '›'));
      r.onclick = () => openDir(join(dir, e.name));
    } else if (isList(e)) { /* a playlist: the Streamer reads it and plays its files */
      r.append(el('small', '', 'playlist'));
      r.onclick = () => playList(e.name);
    } else if (e.play) {
      r.append(el('small', '', sizeOf(e.size || 0)));
      const add = iconButton('p-add', NI.add, 'Add to Up next or a playlist', ev => { ev.stopPropagation(); addMenu(r, ['usb:' + join(dir, e.name)], e.name, true); });
      r.append(add);
      const url = 'usb:' + join(dir, e.name);
      if (url === playing) r.classList.add('on');
      r.onclick = () => playFrom(playable().indexOf(e));
    } else {
      r.classList.add('off'); r.title = 'Not a file the player takes';
      r.append(el('small', '', sizeOf(e.size || 0)));
    }
    r.onkeydown = ev => { if (ev.key === 'Enter') { ev.preventDefault(); r.click(); } };
    list.appendChild(r);
  });
}
/* The folder's playable files from the one tapped on (the queue takes 500). */
async function playFrom(i) {
  const files = playable(); if (i < 0 || !files.length) return;
  const first = Math.max(0, Math.min(i, files.length - 1));
  const urls = files.slice(first, first + QMAX).map(e => 'usb:' + join(dir, e.name));
  setMsg((cur && cur.active ? 'Switching to ' : 'Starting ') + files[first].name + '…');
  try { render(await post({ cmd: 'play', urls, index: 0 })); close(); } catch (e) { setMsg(String(e.message || e), true); } /* the Streamer keeps the volume */
  poll(500);
}
async function playList(name) {
  setMsg('Reading ' + name + '…');
  try { render(await post({ cmd: 'play', playlist: 'usb:' + join(dir, name) })); close(); }
  catch (e) { setMsg('The playlist does not play: ' + String(e.message || e), true); }
  poll(500);
}
/* A song's name for a message: the DLNA server's (meta), else its file's. */
const songName = (url, meta) => (meta && meta.title) || baseName(url);
async function addOne(url, meta) {
  const name = songName(url, meta);
  try {
    if (cur && cur.active) { render(await post({ cmd: 'add', url, meta })); setMsg('Added to Up next: ' + name); }
    else { render(await post(meta ? { cmd: 'play', urls: [url], meta: [meta] } : { cmd: 'play', url })); close(); }
  } catch (e) { setMsg(String(e.message || e), true); }
}

/* ---- music from a UPnP ContentDirectory server ---- */
let nasServers = null, nasServer = null, nasTrail = [], nasPage = null, nasMore = false;
/* The NAS folder tree, as the drive's, every server found at its top. A
 * node is a folder on its way down from its server's top, keyed by the
 * server and the ids on that way (one album can sit under Artists and
 * under Albums): ntNodes[key] = the folder, its server's location (loc)
 * and its parent's key; ntKids[key]: undefined not read, null being read,
 * false failed, else the keys of its subfolders (.more: the list has
 * more). */
let ntNodes = {}, ntKids = {}, ntOpen = new Set();
let nasBusy = '', nasError = '';
const xmlChild = (node, name) => Array.from(node?.children || []).find(n => n.localName === name);
const xmlText = (node, name) => xmlChild(node, name)?.textContent.trim() || '';
function parseNasXml(text) {
  const doc = new DOMParser().parseFromString(text, 'application/xml');
  if (doc.doctype || doc.getElementsByTagNameNS('*', 'parsererror').length) throw new Error('Invalid DLNA reply from the NAS.');
  return doc;
}
/* The Streamer reads one NAS request at a time (another gets "already
 * reading"): the list, the tree, scrolling and Play wait for each other. */
let nasChain = Promise.resolve();
function nasRequest(body) {
  const run = nasChain.then(async () => {
    const r = await fetch('/api/player/nas', { method: 'POST', cache: 'no-store',
      headers: { 'Content-Type': 'application/json' }, body: JSON.stringify(body) });
    const text = await r.text();
    if (!r.ok) {
      const e = new Error(text || r.status);
      e.upnp = +(r.headers.get('X-UPnP-Error') || 0); // 709: the server cannot sort
      throw e;
    }
    return { text: () => Promise.resolve(text), json: () => Promise.resolve(JSON.parse(text)) };
  });
  nasChain = run.catch(() => {});
  return run;
}
async function describeNas(server) {
  const r = await nasRequest({ cmd: 'describe', key: server.key });
  const doc = parseNasXml(await r.text());
  const location = new URL(server.location);
  const base = new URL(xmlText(doc.documentElement, 'URLBase') || location, location);
  for (const service of doc.getElementsByTagNameNS('*', 'service')) {
    const type = /^urn:schemas-upnp-org:service:ContentDirectory:([1-9]\d?)$/.exec(xmlText(service, 'serviceType'));
    const control = xmlText(service, 'controlURL');
    if (!type || !control) continue;
    const url = new URL(control, base);
    // The firmware sends control requests to the SSDP peer. Some NASes
    // use a host name in URLBase even though SSDP advertised an IP.
    if (url.protocol !== 'http:' || url.port !== location.port || url.username || url.password) continue;
    return { ...server, base, path: url.pathname + url.search, version: +type[1],
      name: xmlText(service.parentElement?.parentElement, 'friendlyName') || location.host };
  }
  throw new Error('This NAS did not advertise a usable DLNA music directory.');
}
async function runNas(message, fn) {
  if (nasBusy) return;
  nasBusy = message; nasError = ''; drawNas();
  try { await fn(); } catch (e) { nasError = String(e.message || e); }
  finally { nasBusy = ''; drawNas(); }
}
async function loadNasServers(cmd) {
  const r = await nasRequest({ cmd });
  nasServers = await r.json();
  nasServer = null;
  // Keep unavailable descriptions selectable by address for a retry.
  for (let i = 0; i < nasServers.length; ++i) {
    try { nasServers[i] = await describeNas(nasServers[i]); } catch (e) {}
  }
}
function findNas() {
  return runNas('Looking for DLNA servers…', () => loadNasServers('scan'));
}
/* The folder open last (this browser): back to it when the tab opens. */
const NAS_LAST = 'playerNas';
function saveNasLast(value) {
  try { if (value) localStorage.setItem(NAS_LAST, JSON.stringify(value)); else localStorage.removeItem(NAS_LAST); } catch (e) {}
}
/* First open of the tab: the servers the Streamer already knows (a new
 * search only when it knows none), then the folder open last. */
function restoreNas() {
  return runNas('Looking for DLNA servers…', async () => {
    await loadNasServers('list');
    if (!nasServers.length) await loadNasServers('scan');
    let last = null;
    try { last = JSON.parse(localStorage.getItem(NAS_LAST) || 'null'); } catch (e) {}
    const server = last && nasServers.find(s => s.location === last.location);
    if (!server || !Array.isArray(last.trail) || !last.trail.length) return;
    try { await loadNasFolder(server, last.trail); }
    catch (e) {
      // the folder is gone (the NAS indexed its music again): its top
      try { await loadNasFolder(server, last.trail.slice(0, 1)); } catch (e2) { saveNasLast(null); }
    }
  });
}
/* "H:MM:SS.mmm" (res@duration) as the player shows times */
function nasDuration(v) {
  const m = /^(\d+):(\d\d):(\d\d(?:\.\d+)?)$/.exec(v || '');
  return m ? mmss(+m[1] * 3600 + +m[2] * 60 + +m[3]) : '';
}
/* The server's cover in a list icon once it loads; what the icon shows
 * stays until then (and when it does not load). Not lazy: the image joins
 * the page only once it has loaded. One loaded before goes in at once (Up
 * next is drawn again every second). */
const coversLoaded = new Set();
function coverIcon(icon, src) {
  if (!src) return;
  const im = el('img'); im.alt = ''; im.referrerPolicy = 'no-referrer';
  const put = () => { icon.textContent = ''; icon.appendChild(im); };
  im.onload = () => { coversLoaded.add(src); put(); };
  im.src = src;
  if (coversLoaded.has(src)) put();
}
/* The server's cover: a whole http(s) address only. */
function nasArt(node, base) {
  const v = xmlText(node, 'albumArtURI');
  if (!v) return '';
  try { const u = new URL(v, base); return /^https?:$/.test(u.protocol) && u.href.length < 256 ? u.href : ''; } catch (e) { return ''; }
}
/* The album's cover for one of its songs without a cover of its own, only
 * when the song belongs to it: the same album title, and the album's
 * artist (in the song's, as "A feat. B" holds "A"). A server can put two
 * albums of one name in one container: without the album's artist, its
 * songs must then share one artist, or they get no cover (rather none
 * than another artist's). "Various Artists" covers any of its songs. */
function nasAlbumArt(items, opt) {
  if (!opt.art) return () => '';
  const low = v => (v || '').trim().toLowerCase();
  const artistOf = item => low(xmlText(item, 'artist') || xmlText(item, 'creator'));
  const album = low(opt.album), albumArtist = low(opt.artist);
  const various = /^various( artists)?$/.test(albumArtist);
  const songArtists = new Set(items.filter(i => i.localName === 'item').map(artistOf).filter(Boolean));
  return item => {
    const a = low(xmlText(item, 'album')), who = artistOf(item);
    if (a && album && a !== album) return '';
    if (various || !who) return opt.art;
    if (albumArtist) return who.includes(albumArtist) || albumArtist.includes(who) ? opt.art : '';
    return songArtists.size <= 1 ? opt.art : '';
  };
}
function nasAudio(item, base) {
  let best = null;
  for (const res of item.children) {
    if (res.localName !== 'res' || !res.textContent.trim()) continue;
    let url;
    try { url = new URL(res.textContent.trim(), base); } catch (e) { continue; }
    url.hash = '';
    if (url.protocol !== 'http:' || url.username || url.password || url.href.length >= 512) continue;
    const [transport, , mime = '', details = ''] = (res.getAttribute('protocolInfo') || '').split(':');
    if (transport && transport.toLowerCase() !== 'http-get') continue;
    const ext = /\.(flac|wav|mp3|aac|adts|m4a|mp4)$/i.exec(url.pathname)?.[1];
    const audio = /^audio\/(?:x-)?(flac|wav|wave|mpeg|mp3|aac|aacp|mp4|m4a|alac)(?:$|;)/i.exec(mime)?.[1];
    if (!audio && (!ext || (mime && mime !== '*' && !/^application\/octet-stream$/i.test(mime)))) continue;
    const score = (/DLNA\.ORG_CI=1(?:;|$)/i.test(details) ? 0 : 2) + (audio ? 1 : 0);
    if (!best || score > best.score)
      best = { url: url.href, format: (ext || audio).toUpperCase(), score, time: nasDuration(res.getAttribute('duration')) };
  }
  return best;
}
/* opt.count: up to 50 (to read a whole folder), opt.sort 'track': an
 * album in its order, when the server can sort (else as it comes);
 * opt.art: the album's cover, for its songs that have none of their own
 * (opt.album, opt.artist: the album's title and artist, see nasAlbumArt). */
async function readNasPage(server, object, start, opt = {}) {
  const sort = opt.sort && !server.noSort ? opt.sort : undefined;
  let r;
  try {
    r = await nasRequest({ cmd: 'browse', key: server.key, path: server.path,
      version: server.version, object, start, count: opt.count, sort });
  } catch (e) {
    if (!sort || e.upnp !== 709) throw e;
    server.noSort = true;
    return readNasPage(server, object, start, { ...opt, sort: undefined });
  }
  const soap = parseNasXml(await r.text());
  const reply = soap.getElementsByTagNameNS('*', 'BrowseResponse')[0];
  const result = xmlChild(reply, 'Result');
  if (!result) throw new Error('The NAS returned an invalid music directory.');
  const directory = result.firstElementChild || (result.textContent.trim() ? parseNasXml(result.textContent.trim()).documentElement : null);
  if (directory && directory.localName !== 'DIDL-Lite') throw new Error('The NAS returned an invalid music directory.');
  const items = Array.from(directory?.children || []);
  const entries = [];
  const albumArt = nasAlbumArt(items, opt);
  for (const item of items) {
    const id = item.getAttribute('id'), name = xmlText(item, 'title') || 'Untitled';
    if (item.localName === 'container' && id) {
      entries.push({ id, name, dir: true, album: xmlText(item, 'class').startsWith('object.container.album.musicAlbum'),
        art: nasArt(item, server.base), artist: xmlText(item, 'artist') || xmlText(item, 'creator') });
    } else if (item.localName === 'item') {
      const audio = nasAudio(item, server.base);
      const art = nasArt(item, server.base) || albumArt(item);
      if (audio) entries.push({ name, ...audio, art, meta: { title: xmlText(item, 'title'),
        artist: xmlText(item, 'artist') || xmlText(item, 'creator'), album: xmlText(item, 'album'), art } });
    }
  }
  const count = (name, fallback) => {
    const value = xmlText(reply, name);
    return /^\d+$/.test(value) && Number.isSafeInteger(+value) ? +value : fallback;
  };
  const returned = count('NumberReturned', items.length), total = count('TotalMatches', 0);
  const end = start + returned;
  const more = returned > 0 && end <= 0x7fffffff && (total ? end < total : returned >= (opt.count || 24));
  return { entries, next: more ? end : null };
}
async function loadNasFolder(server, trail) {
  server = server.path ? server : await describeNas(server);
  const data = await readNasPage(server, trail.at(-1).id, 0, nasFolderOpt(trail.at(-1)));
  nasServer = server; nasTrail = [{ ...trail[0], name: server.name }, ...trail.slice(1)];
  nasPage = data; crumbsOpen = false;
  const known = (nasServers || []).findIndex(s => s.location === server.location);
  if (known >= 0) nasServers[known] = server; /* described, for the tree */
  saveNasLast({ location: server.location, trail: nasTrail });
  ntFollow(data);
  if (tab === 'nas') list.scrollTop = 0;
}
/* ---- the NAS folder tree ---- */
const ntKey = (loc, trail) => loc + '\u0002' + trail.map(t => t.id).join('\u0001');
const ntServerOf = loc => (nasServers || []).find(s => s.location === loc) || (nasServer?.location === loc ? nasServer : null);
/* A server's top in the tree. */
function ntRoot(s) {
  const k = ntKey(s.location, [{ id: '0' }]);
  ntNodes[k] = { ...(ntNodes[k] || {}), id: '0', name: s.name || new URL(s.location).host, loc: s.location, parent: null };
  return k;
}
const ntTrail = k => {
  const out = [];
  for (let n = ntNodes[k]; n; n = n.parent !== null ? ntNodes[n.parent] : null)
    out.unshift({ id: n.id, name: n.name, dir: true, album: n.album, art: n.art, artist: n.artist });
  return out;
};
/* The folder the list shows, in the tree: the way to it open and read.
 * Its first page gives its subfolders without another request (servers
 * list folders first); a longer folder shows "More in the list" rather
 * than read on through its songs, ahead of what you do next. */
function ntFollow(page) {
  const loc = nasServer.location;
  nasTrail.forEach((t, i) => {
    const k = ntKey(loc, nasTrail.slice(0, i + 1));
    ntNodes[k] = { ...(ntNodes[k] || {}), id: t.id, name: t.name, album: t.album, art: t.art, artist: t.artist, loc,
      parent: i ? ntKey(loc, nasTrail.slice(0, i)) : null };
  });
  const here = ntKey(loc, nasTrail);
  if (!Array.isArray(ntKids[here]) || (ntKids[here].more && page.next === null))
    ntSetKids(here, page.entries.filter(e => e.dir), page.next !== null);
  nasTrail.forEach((t, i) => { const k = ntKey(loc, nasTrail.slice(0, i + 1)); ntOpen.add(k); ntRead(k); });
  drawTree(true);
}
function ntSetKids(k, dirs, more) {
  const keys = dirs.map(d => {
    const ck = k + '\u0001' + d.id;
    ntNodes[ck] = { ...(ntNodes[ck] || {}), id: d.id, name: d.name, album: d.album, art: d.art, artist: d.artist, loc: ntNodes[k].loc, parent: k };
    return ck;
  });
  keys.more = more;
  ntKids[k] = keys;
}
/* A folder's subfolders, read once: up to 200 (an album holds songs only,
 * so it is not read). One read at a time, after the list's (nasRequest). */
async function ntRead(k) {
  const n = ntNodes[k];
  if (!n || (ntKids[k] !== undefined && ntKids[k] !== false)) return;
  if (n.album) { ntSetKids(k, [], false); return; }
  ntKids[k] = null;
  const dirs = [];
  let offset = 0;
  try {
    let server = ntServerOf(n.loc);
    if (!server) throw new Error('gone');
    if (!server.path) { /* another server's top, opened in the tree first */
      server = await describeNas(server);
      const i = nasServers.findIndex(s => s.location === n.loc);
      if (i >= 0) nasServers[i] = server;
    }
    for (let reads = 0; offset !== null && dirs.length < 200 && reads < 8; ++reads) {
      const page = await readNasPage(server, n.id, offset, { count: 50 });
      dirs.push(...page.entries.filter(e => e.dir));
      offset = page.next;
    }
  } catch (e) {
    ntKids[k] = false; drawTree(false);
    return;
  }
  ntSetKids(k, dirs, offset !== null);
  drawTree(false);
}
function ntNode(k, depth, box) {
  const n = ntNodes[k], cur = nasServer ? ntKey(nasServer.location, nasTrail) : '';
  const here = k === cur, onPath = here || cur.startsWith(k + '\u0001');
  const open = ntOpen.has(k), kids = ntKids[k], leaf = n.album || (Array.isArray(kids) && !kids.length && !kids.more);
  const row = el('div', 'p-tn' + (here ? ' here' : onPath ? ' path' : ''));
  row.style.paddingLeft = (depth * 14) + 'px';
  const ar = el('button', 'ar'); ar.type = 'button'; if (!leaf) ar.innerHTML = open ? NI.open : NI.shut;
  ar.setAttribute('aria-label', (open ? 'Close ' : 'Open ') + n.name);
  if (!leaf) ar.onclick = () => { if (open) ntOpen.delete(k); else { ntOpen.add(k); ntRead(k); } drawTree(false); };
  const nm = el('button', 'tn', n.name); nm.type = 'button'; nm.title = n.name;
  nm.onclick = () => { if (!isWide()) { treePop = false; layoutTree(); } if (!here) openNas(ntServerOf(n.loc), ntTrail(k)); else drawNas(); };
  row.append(ar, nm); box.appendChild(row);
  if (!open || leaf) return;
  if (Array.isArray(kids)) {
    kids.forEach(c => ntNode(c, depth + 1, box));
    if (kids.more) {
      const w = el('div', 'p-tn'); w.style.paddingLeft = ((depth + 1) * 14 + 30) + 'px';
      const b = el('button', 'more', 'More in the list…'); b.type = 'button';
      b.onclick = () => { if (!isWide()) { treePop = false; layoutTree(); } if (!here) openNas(ntServerOf(n.loc), ntTrail(k)); };
      w.appendChild(b); box.appendChild(w);
    }
    return;
  }
  const w = el('div', 'p-tn'); w.style.paddingLeft = ((depth + 1) * 14 + 30) + 'px';
  if (kids === false) {
    w.appendChild(el('span', 'wait', 'Not read.'));
    const b = el('button', 'p-retry', 'Try again'); b.type = 'button'; b.onclick = () => { ntRead(k); drawTree(false); };
    w.appendChild(b);
  } else {
    if (kids === undefined) setTimeout(() => ntRead(k)); /* open but never asked */
    w.appendChild(el('span', 'wait', 'Reading\u2026'));
  }
  box.appendChild(w);
}
function openNas(server, trail) {
  return runNas('Reading ' + trail.at(-1).name + '…', () => loadNasFolder(server, trail));
}
/* The folder's next page, added below as the list nears its end. */
async function nasLoadMore(tapped) {
  if (nasMore || nasBusy || !nasPage || nasPage.next === null || tab !== 'nas') return;
  if (nasPage.failed && tapped !== true) return;
  const page = nasPage, folder = nasTrail.at(-1);
  nasMore = true; drawNasMore();
  try {
    const data = await readNasPage(nasServer, folder.id, page.next, { count: 50, ...nasFolderOpt(folder) });
    if (nasPage === page) { nasPage = { entries: page.entries.concat(data.entries), next: data.next }; nasError = ''; }
  } catch (e) {
    if (nasPage === page) { nasError = String(e.message || e); page.failed = true; }
  }
  nasMore = false;
  if (tab === 'nas' && !nasBusy) { const at = list.scrollTop; drawNas(); list.scrollTop = at; }
}
/* The last line: more to come, or being read (a tap reads it too). */
function drawNasMore() {
  const old = list.querySelector('.p-more');
  if (!nasPage || nasPage.next === null) { if (old) old.remove(); return; }
  const m = old || el('div', 'p-more');
  m.textContent = nasMore ? 'Reading more…' : nasPage.failed ? 'Not read. Tap to try again.' : 'More load as you scroll';
  m.onclick = () => nasLoadMore(true);
  if (!old) list.appendChild(m);
}
list.addEventListener('scroll', () => {
  if (tab === 'nas' && list.scrollTop + list.clientHeight > list.scrollHeight - 300) nasLoadMore();
}, { passive: true });
/* Songs of the NAS tab, with their names for Up next and Now playing. */
async function startNas(songs) {
  render(await post({ cmd: 'play', urls: songs.map(s => s.url), meta: songs.map(s => s.meta || {}) }));
  if (tab === 'nas') close();
  poll(500);
}
/* How a folder is read: an album in its order and with its cover. */
const nasFolderOpt = folder => folder.album ? { sort: 'track', art: folder.art, album: folder.name, artist: folder.artist } : {};
/* A folder's songs from offset on, after those in songs: its pages, 50 at
 * a time, as many as the queue takes. */
async function nasFolderSongs(folder, offset, songs = []) {
  for (let reads = 0; offset !== null && songs.length < QMAX && reads < 40; ++reads) {
    const page = await readNasPage(nasServer, folder.id, offset, { count: 50, ...nasFolderOpt(folder) });
    songs.push(...page.entries.filter(e => e.url));
    offset = page.next;
  }
  return songs.slice(0, QMAX);
}
function nasPlayAlbum(folder) {
  return runNas('Reading ' + folder.name + '…', async () => {
    const songs = await nasFolderSongs(folder, 0);
    if (!songs.length) throw new Error(folder.album ? 'This album has no playable songs.' : 'This folder has no playable songs.');
    await startNas(songs);
  });
}
/* A song tapped: it and the folder's songs after it, as on USB. */
function nasPlayFrom(entry) {
  return runNas('Starting ' + entry.name + '…', async () => {
    const here = nasPage.entries.filter(e => e.url);
    const folder = nasTrail.at(-1);
    await startNas(await nasFolderSongs(folder, nasPage.next, here.slice(Math.max(0, here.indexOf(entry)))));
  });
}
function libraryButton(label, fn, cls = 'btn sec', icon) {
  const b = el('button', cls, label); b.type = 'button'; b.onclick = fn;
  if (icon) b.insertAdjacentHTML('afterbegin', icon);
  return b;
}
function drawNas() {
  if (tab !== 'nas') return;
  path.textContent = ''; tools.textContent = ''; list.textContent = '';
  setMsg(nasBusy || nasError, !!nasError);
  const folder = nasServer && nasTrail.at(-1);
  const toServers = () => { nasServer = null; nasError = ''; treePop = false; saveNasLast(null); drawNas(); };
  /* NAS servers › server › folder › …: any of them goes back there */
  const crumbs = [['NAS servers', toServers]];
  if (folder) nasTrail.forEach((f, i) => crumbs.push([f.name, () => openNas(nasServer, nasTrail.slice(0, i + 1))]));
  const n = folder && nasPage ? nasPage.entries.filter(e => !e.dir).length : 0;
  layoutTree(); /* the tree once a server is open */
  let lead = null;
  if (folder && !isWide()) { /* narrow: the tree over the list, on request */
    lead = iconButton('p-nb' + (treePop ? ' on' : ''), NI.tree, 'Folders', () => { treePop = !treePop; drawNas(); });
    lead.setAttribute('aria-expanded', String(treePop));
  }
  navBar({
    back: folder ? (nasTrail.length > 1 ? () => openNas(nasServer, nasTrail.slice(0, -1)) : toServers) : null, lead, redraw: drawNas,
    crumbs, count: n ? (n === 1 ? '1 song' : n + (nasPage.next !== null ? '+' : '') + ' songs') : ''
  });
  if (nasBusy) return;
  if (!folder) {
    tools.appendChild(libraryButton('Find servers', findNas, 'btn sec', NI.find));
    for (const server of nasServers || []) {
      const location = new URL(server.location), name = server.name || location.host;
      const row = el('div', 'p-row'); row.tabIndex = 0;
      const icon = el('div', 'ic dir'); icon.innerHTML = FOLDER;
      row.append(icon, el('div', 'nm', name), el('small', '', location.hostname), el('span', 'go', '›'));
      row.onclick = () => openNas(server, [{ id: '0', name }]);
      row.onkeydown = nasRowKey;
      list.appendChild(row);
    }
    if (!nasServers?.length && !nasError) list.appendChild(el('div', 'r-empty', 'Enable DLNA on your NAS and connect it to the same network as the Streamer.'));
    return;
  }
  /* a folder's songs (all its pages), not those of its subfolders */
  if (folder.album || nasPage.entries.some(e => !e.dir))
    tools.appendChild(libraryButton('Play all', () => nasPlayAlbum(folder), 'btn', NI.play));
  for (const entry of nasPage.entries) {
    const r = el('div', 'p-row'); r.tabIndex = 0;
    const icon = el('div', entry.dir ? 'ic dir' : 'ic', entry.format || '');
    if (entry.dir) icon.innerHTML = FOLDER;
    coverIcon(icon, entry.art);
    r.append(icon, el('div', 'nm', entry.name));
    const info = entry.dir ? '' : [entry.meta?.artist, entry.time].filter(Boolean).join(' · ');
    if (info) r.appendChild(el('small', '', info));
    if (entry.dir) {
      r.appendChild(el('span', 'go', '›'));
      r.onclick = () => openNas(nasServer, [...nasTrail, entry]);
    } else {
      const add = iconButton('p-add', NI.add, 'Play next or add to Up next', ev => {
        ev.stopPropagation(); addMenu(r, [entry.url], entry.url, true, { meta: [entry.meta], playlists: false });
      });
      r.appendChild(add);
      r.onclick = () => nasPlayFrom(entry);
      if (cur?.active && cur.url === entry.url) r.classList.add('on');
    }
    r.onkeydown = nasRowKey;
    list.appendChild(r);
  }
  if (!nasPage.entries.length) list.appendChild(el('div', 'r-empty', 'No music or folders here.'));
  drawNasMore();
  /* a short first page leaves nothing to scroll: read on at once */
  requestAnimationFrame(() => { if (tab === 'nas' && list.scrollHeight <= list.clientHeight + 40) nasLoadMore(); });
}
function nasRowKey(ev) {
  if (ev.target === ev.currentTarget && ev.key === 'Enter') { ev.preventDefault(); ev.currentTarget.click(); }
}

/* ---- playlists: .m3u8 files in /Playlists on the drive (strm_player.c) ---- */
const QMAX = 500;
let plFiles = null, plOpen = null, plEntries = [], menuEl = null;
const plName = f => (f || '').replace(/\.m3u8?$/i, '');
const plPost = b => fetchJ('/api/player/playlists', { method: 'POST', headers: { 'Content-Type': 'application/json' }, body: JSON.stringify(b) });
async function plLoad() { const r = await fetchJ('/api/player/playlists'); plFiles = r.playlists || []; return r; }
/* A name from the user, as a file name; null when cancelled or not allowed. */
function askName(t, def) {
  const n = (prompt(t, def || '') || '').trim();
  if (!n) return null;
  if (/[\/\\:*?"<>|]/.test(n) || n.startsWith('.') || n.length > 100) { setMsg('A playlist name cannot have / \\ : * ? " < > | or start with a dot.', true); return null; }
  return n + '.m3u8';
}
async function newPlaylist(urls) {
  const file = askName('Name of the new playlist'); if (!file) return null;
  try { await plPost({ cmd: 'create', file, urls: urls || [] }); await plLoad(); setMsg('Playlist ' + plName(file) + (urls && urls.length ? ': ' + urls.length + ' added' : ' made')); return file; }
  catch (e) { setMsg(String(e.message || e), true); return null; }
}
/* The add menu, the same on every tab: Play next and Up next (Play now
 * while nothing plays), then the playlists. after: the row it opens under
 * (or the tools row). opt.meta: the songs' names (NAS); opt.playlists
 * false: no playlists (a NAS song: the stick's lists keep no names yet). */
async function addMenu(after, urls, what, one, opt = {}) {
  const meta = opt.meta && opt.meta[0];
  if (menuEl) { const was = menuEl.dataset.for === what; menuEl.remove(); menuEl = null; if (was) return; }
  const m = el('div', 'p-menu'); m.dataset.for = what; m.onclick = ev => ev.stopPropagation();
  const item = (t, fn, cls) => { const b = el('button', cls || '', t); b.type = 'button'; b.onclick = async () => { m.remove(); menuEl = null; await fn(); }; m.appendChild(b); };
  if (one && cur && cur.active) {
    item('Play next', async () => { try { render(await post({ cmd: 'add_next', url: urls[0], meta })); setMsg('Plays next: ' + songName(urls[0], meta)); } catch (e) { setMsg(String(e.message || e), true); } });
    item('Add to Up next', () => addOne(urls[0], meta));
  } else if (one) item('Play now', () => addOne(urls[0], meta));
  menuEl = m;
  if (after.classList.contains('p-tools')) after.appendChild(m); else after.after(m);
  if (opt.playlists === false) return;
  m.appendChild(el('div', 'lbl', 'Add to playlist'));
  try { if (!plFiles) await plLoad(); } catch (e) {}
  (plFiles || []).forEach(p => item(plName(p.file), async () => {
    try { await plPost({ cmd: 'add', file: p.file, urls }); p.count += urls.length; setMsg((urls.length > 1 ? urls.length + ' songs' : baseName(urls[0])) + ' added to ' + plName(p.file)); }
    catch (e) { setMsg(String(e.message || e), true); }
  }));
  item('+ New playlist…', () => newPlaylist(urls), 'new');
}
function noDrive(r) {
  list.appendChild(el('div', 'r-empty', r.usb === 'no drive' ? 'Plug a FAT32 USB drive into the Streamer: the playlists are kept on it, in its Playlists folder.' : 'The USB drive: ' + r.usb));
}
async function drawPlaylists() {
  plOpen = null; path.textContent = ''; tools.textContent = ''; list.textContent = '';
  list.appendChild(el('div', 'r-empty', 'Reading the playlists…'));
  let r; try { r = await plLoad(); } catch (e) { if (tab === 'lists' && !plOpen) { list.textContent = ''; list.appendChild(el('div', 'r-empty', 'The Streamer did not answer.')); } return; }
  if (tab !== 'lists' || plOpen) return;
  list.textContent = '';
  if (r.usb !== 'ready') { noDrive(r); return; }
  navBar({ crumbs: [['Playlists']], count: plFiles.length ? (plFiles.length === 1 ? '1 playlist' : plFiles.length + ' playlists') : '' });
  tools.appendChild(libraryButton('New playlist', async () => { const f = await newPlaylist([]); if (f) openPlaylist(f); }, 'btn sec', NI.plus));
  if (!plFiles.length) { list.appendChild(el('div', 'r-empty', 'No playlists yet. Make one here, or add songs from the USB tab.')); return; }
  plFiles.forEach(p => {
    const r = el('div', 'p-row'); r.tabIndex = 0;
    r.append(el('div', 'ic dir', 'LIST'), el('div', 'nm', plName(p.file)), el('small', '', p.count === 1 ? '1 song' : (p.count < 0 ? '?' : p.count) + ' songs'), el('span', 'go', '›'));
    r.onclick = () => openPlaylist(p.file);
    r.onkeydown = ev => { if (ev.key === 'Enter') { ev.preventDefault(); r.click(); } };
    list.appendChild(r);
  });
}
async function openPlaylist(file) {
  plOpen = file; plEntries = [];
  path.textContent = ''; tools.textContent = ''; list.textContent = '';
  list.appendChild(el('div', 'r-empty', 'Reading ' + plName(file) + '…'));
  let r; try { r = await fetchJ('/api/player/playlists?file=' + encodeURIComponent(file)); } catch (e) { if (tab === 'lists' && plOpen === file) { list.textContent = ''; list.appendChild(el('div', 'r-empty', String(e.message || e))); } return; }
  if (tab !== 'lists' || plOpen !== file) return;
  if (r.usb !== 'ready') { list.textContent = ''; noDrive(r); return; }
  if (r.error) { list.textContent = ''; list.appendChild(el('div', 'r-empty', r.error)); return; }
  plEntries = r.entries || [];
  drawPlaylist();
}
async function plSave() {
  try { await plPost({ cmd: 'save', file: plOpen, urls: plEntries.map(e => e.url) }); plFiles = null; }
  catch (e) { setMsg('Not saved: ' + String(e.message || e), true); }
}
async function plPlay(order) {
  const urls = order.filter(e => !e.missing).map(e => e.url);
  if (!urls.length) return;
  setMsg('Starting ' + plName(plOpen) + '…');
  try { render(await post({ cmd: 'play', urls: urls.slice(0, QMAX), index: 0 })); close(); } catch (e) { setMsg(String(e.message || e), true); }
  poll(500);
}
function drawPlaylist() {
  path.textContent = ''; tools.textContent = ''; list.textContent = '';
  const file = plOpen;
  const n = plEntries.length;
  navBar({ back: drawPlaylists, crumbs: [['Playlists', drawPlaylists], [plName(file)]], count: n === 1 ? '1 song' : n + ' songs' });
  const mk = (t, cls, fn, icon) => { const b = libraryButton(t, fn, cls, icon); tools.appendChild(b); return b; };
  if (n) {
    mk('Play all', 'btn', () => plPlay(plEntries), NI.play);
    mk('Shuffle', 'btn sec', () => { const a = plEntries.slice(); for (let i = a.length - 1; i > 0; i--) { const k = Math.floor(Math.random() * (i + 1)); [a[i], a[k]] = [a[k], a[i]]; } plPlay(a); });
  }
  mk('Rename', 'btn sec', async () => {
    const to = askName('New name of ' + plName(file), plName(file)); if (!to || to === file) return;
    try { await plPost({ cmd: 'rename', file, to }); plOpen = to; plFiles = null; drawPlaylist(); setMsg('Renamed to ' + plName(to)); } catch (e) { setMsg(String(e.message || e), true); }
  });
  mk('Delete', 'btn sec', async () => {
    if (!confirm('Delete the playlist ' + plName(file) + '? The songs stay on the drive.')) return;
    try { await plPost({ cmd: 'delete', file }); setMsg('Deleted ' + plName(file)); drawPlaylists(); } catch (e) { setMsg(String(e.message || e), true); }
  });
  if (!n) { list.appendChild(el('div', 'r-empty', 'Empty. Add songs on the USB tab.')); return; }
  const playing = cur && cur.active ? cur.url : '';
  plEntries.forEach((e, i) => {
    const r = el('div', 'p-row'); r.dataset.i = i;
    const hd = el('span', 'p-hd', '⋮⋮'); hd.title = 'Drag to move';
    const nm = el('div', 'nm', baseName(e.url)); nm.appendChild(el('span', 'sub', e.missing ? 'not on the drive' : folderOf(e.url)));
    const rm = iconButton('p-add', NI.remove, 'Remove from the playlist', ev => { ev.stopPropagation(); plEntries.splice(i, 1); drawPlaylist(); plSave(); });
    r.append(hd, el('div', 'ic', String(i + 1)), nm, rm);
    if (e.missing) r.classList.add('off');
    else r.onclick = () => plPlay(plEntries.slice(i));
    if (e.url === playing) r.classList.add('on');
    hd.onclick = ev => ev.stopPropagation();
    hd.onpointerdown = ev => dragRow(ev, r);
    list.appendChild(r);
  });
}
/* Moves a row with its handle (mouse and touch); the new order is saved. */
function dragRow(ev, r) {
  ev.preventDefault(); ev.stopPropagation();
  /* on the document: moving the row would drop a capture on its handle */
  const id = ev.pointerId;
  r.classList.add('drag');
  const move = e => {
    if (e.pointerId !== id) return;
    e.preventDefault();
    const y = e.clientY, rows = [...list.children].filter(x => x !== r && x.dataset.i !== undefined);
    const after = rows.find(x => { const b = x.getBoundingClientRect(); return y < b.top + b.height / 2; });
    if (after) list.insertBefore(r, after); else list.appendChild(r);
    const lb = list.getBoundingClientRect(); /* scroll at the edges */
    if (y < lb.top + 40) list.scrollTop -= 12; else if (y > lb.bottom - 40) list.scrollTop += 12;
  };
  const up = e => {
    if (e.pointerId !== id) return;
    document.removeEventListener('pointermove', move); document.removeEventListener('pointerup', up); document.removeEventListener('pointercancel', up);
    r.classList.remove('drag');
    const order = [...list.children].filter(x => x.dataset.i !== undefined).map(x => +x.dataset.i);
    if (order.some((k, i) => k !== i)) { plEntries = order.map(k => plEntries[k]); plSave(); }
    drawPlaylist();
  };
  document.addEventListener('pointermove', move, { passive: false }); document.addEventListener('pointerup', up); document.addEventListener('pointercancel', up);
}

/* ---- up next ---- */
function drawQueue() {
  path.textContent = ''; tools.textContent = ''; list.textContent = '';
  const q = (cur && cur.queue) || [];
  if (!q.length || !(cur && cur.active)) { list.appendChild(el('div', 'r-empty', 'Nothing plays. Pick a song from USB or NAS.')); return; }
  navBar({ crumbs: [['Up next']], count: q.length === 1 ? '1 song' : q.length + ' songs' });
  tools.appendChild(libraryButton('Save as playlist', () => newPlaylist(q.slice()), 'btn sec', NI.plus));
  const names = cur.queue_meta || [];
  q.forEach((u, k) => {
    const r = el('div', 'p-row'); r.tabIndex = 0;
    /* a song from the NAS tab: the server's names, not its file's */
    const m = names[k] || {};
    const icon = el('div', 'ic', String(k + 1));
    coverIcon(icon, m.art); // a NAS song's cover in place of its number
    r.append(icon, el('div', 'nm', m.title || (u || '').split('/').pop()),
      el('small', '', [m.artist, m.album].filter(Boolean).join(' · ') || folderOf(u)));
    if (k === cur.index) r.classList.add('on');
    r.onclick = async () => { try { render(await post({ cmd: 'jump', index: k })); } catch (e) { setMsg(String(e.message || e), true); } };
    list.appendChild(r);
  });
}
function show(k) {
  /* leaving the USB list: keep its place; the others use the path plainly */
  if (list.dataset.dir) { scrollAt[list.dataset.dir] = list.scrollTop; list.dataset.dir = ''; }
  path.className = 'p-path';
  if (k !== 'usb' && navAbort) { ++navSeq; navAbort.abort(); }
  tab = k; try { localStorage.setItem('playerTab', k); } catch (e) {}
  treePop = false;
  layoutTree();
  [...tabs.children].forEach(b => b.classList.toggle('on', b.dataset.k === k));
  setMsg(cur && cur.state === 'failed' && cur.message ? 'Last file: ' + cur.message : '', true);
  if (menuEl) { menuEl.remove(); menuEl = null; }
  if (k === 'usb') openDir(dir);
  else if (k === 'nas') { if (!nasServers && !nasBusy) restoreNas(); else drawNas(); }
  else if (k === 'lists') { if (plOpen) openPlaylist(plOpen); else drawPlaylists(); }
  else drawQueue();
}
function open() {
  for (const k in kids) delete kids[k]; /* the drive may have changed */
  root.classList.add('r-open'); document.body.style.overflow = 'hidden'; show(tab);
}
function close() { root.classList.remove('r-open'); document.body.style.overflow = ''; }
nasButton.onclick = () => { tab = 'nas'; open(); };
usbDriveButton.onclick = () => { tab = 'usb'; open(); };
bLib.onclick = () => { if (tab === 'next') tab = cur?.url?.startsWith('usb:') ? 'usb' : 'nas'; open(); };
bUp.onclick = () => { tab = 'next'; open(); }; x.onclick = close; shade.onclick = close;
document.addEventListener('keydown', e => { if (e.key === 'Escape' && root.classList.contains('r-open')) close(); });

/* ---- the controls ---- */
const act = async (b) => { try { render(await post(b)); } catch (e) {} poll(400); };
bStop.onclick = () => act({ cmd: 'stop' });
bNext.onclick = () => act({ cmd: 'next' });
bPrev.onclick = () => act({ cmd: 'prev' });
bPlay.onclick = () => act({ cmd: cur && cur.state === 'paused' ? 'resume' : 'pause' });
pos.oninput = () => { seeking = true; updatePlaybackRange(pos); tPos.textContent = mmss(+pos.value); };
pos.onchange = () => { act({ cmd: 'seek', pos: +pos.value }); setTimeout(() => { seeking = false; }, 1500); };
let volT0 = 0, volTimer = null;
let volumeRequest = Promise.resolve();
const sendVol = live => {
  const volume_percent = +vol.value;
  volumeRequest = volumeRequest.then(() => post({ cmd: 'volume', volume_percent, live })).catch(() => {
    if (!live) volT.textContent = 'Not saved';
  });
};
vol.oninput = () => { dragging = true; updatePlaybackRange(vol); volT.textContent = vol.value + '%'; const n = Date.now(); clearTimeout(volTimer); if (n - volT0 > 250) { volT0 = n; sendVol(true); } else volTimer = setTimeout(() => sendVol(true), 250); };
vol.onchange = () => { clearTimeout(volTimer); sendVol(false); setTimeout(() => { dragging = false; }, 600); };

/* ---- what the Streamer says ---- */
/* A lane is a role's, or a board's with two speakers (l.second). */
const laneKey = l => l.second ? l.role + '+' + l.second : l.role;
function laneRates(d) {
  const t = Date.now() / 1000;
  (d.lanes || []).forEach(l => {
    const k = laneKey(l), prev = lastKib[k];
    if (prev !== undefined && t > lastT && l.sent_kib >= prev) {
      const r = (l.sent_kib - prev) * 8.192 / (t - lastT); /* KiB to kbit */
      kbps[k] = kbps[k] === undefined ? r : kbps[k] * 0.6 + r * 0.4;
    }
    lastKib[k] = l.sent_kib;
  });
  lastT = t;
}
function drawGets(d) {
  gets.textContent = '';
  (d.lanes || []).forEach(l => {
    const ix = ROLE_IX[l.role], iy = ROLE_IX[l.second], name = r => ROLE_NAME[r] || r;
    const who = speakers.filter(s => l.second ? (s.channel === ix && s.second === iy) || (s.channel === iy && s.second === ix)
      : s.channel === ix && s.second === undefined).map(s => s.name || s.ip);
    const g = el('span', 'p-get');
    g.append(el('b', '', name(l.role) + (l.second ? ' + ' + name(l.second) : '')), document.createTextNode(who.join(', ') || '—'));
    const r = d.state === 'playing' ? kbps[laneKey(l)] : undefined; /* paused: nothing goes */
    g.append(el('small', '', 'ALAC ' + l.bits + (r !== undefined && r > 1 ? ' · ' + (r >= 1000 ? (r / 1000).toFixed(2) + ' Mbit/s' : Math.round(r) + ' kbit/s') : '')));
    gets.appendChild(g);
  });
}
function render(d) {
  /* The USB sound card's state for the Now playing card (speakers.html). */
  window.dispatchEvent(new CustomEvent('strm-usbcard', { detail: (d.usb && d.usb.card) || null }));
  if (Array.isArray(d.queue)) { qCache = d.queue; qGen = d.queue_gen ?? -1; qMeta = Array.isArray(d.queue_meta) ? d.queue_meta : []; }
  else d.queue = qCache;
  d.queue_meta = qMeta;
  cur = d;
  const active = d.active || ['starting', 'playing', 'buffering', 'paused', 'finishing', 'stopping'].includes(d.state);
  const usb = d.url?.startsWith('usb:');
  drawSources(d, active, usb);
  bar.style.display = active ? '' : 'none';
  if (root.classList.contains('r-open') && tab === 'next') drawQueue();
  if (!active) { lastKib = {}; kbps = {}; return; }
  const fmt = d.format || '';
  /* the cover when there is one (the file's, else the DLNA server's), the
   * codec's name otherwise */
  const cover = d.cover || d.art || '';
  const artKey = cover || ('fmt:' + fmt);
  if (art.dataset.k !== artKey) {
    art.dataset.k = artKey;
    art.textContent = (fmt.split(' ')[0] || '♪').slice(0, 4);
    if (cover) {
      const im = el('img'); im.alt = ''; if (!d.cover) im.referrerPolicy = 'no-referrer';
      im.onload = () => {
        if (art.dataset.k !== artKey) return;
        art.textContent = '';
        if (d.cover && d.cover_original) {
          const full = el('a'); full.href = d.cover_original;
          full.target = '_blank'; full.rel = 'noopener';
          full.title = 'Open original cover'; full.setAttribute('aria-label', full.title);
          full.appendChild(im); art.appendChild(full);
        } else {
          art.appendChild(im);
        }
      };
      im.src = cover;
    }
  }
  bName.textContent = d.title || baseName(d.url) || 'Starting…';
  bName.title = (d.url || '').split('/').pop();
  const q = d.queue || [];
  bSrc.textContent = usb ? 'USB Drive' : 'Network';
  bKick.textContent = (usb ? 'USB library' : 'From the network') + (q.length > 1 ? ' · ' + (d.index + 1) + ' of ' + q.length : '');
  const who = [d.artist, d.album].filter(Boolean).join(' · ') || folderOf(d.url);
  bSub.textContent = d.state === 'failed' || (d.message && d.state !== 'playing') ? (d.message || '') : who + (d.warning ? ' · ' + d.warning : '');
  bChips.textContent = '';
  const m = /^(.*?) (\d+) Hz \/ (\d+) bit \/ (\S+?)(?:, \/(\d) to (\d+))?$/.exec(fmt);
  if (m) {
    const k = r => (r % 1000 ? (r / 1000).toFixed(1) : r / 1000);
    bChips.appendChild(chip(m[1] + ' ' + k(+m[2]) + '/' + m[3] + (m[5] ? ' → ' + k(+m[6]) + '/24' : ''), 'c-fmt'));
    bChips.appendChild(chip(m[4] === '5.1' ? '5.1' : m[4] === '7.1' ? '7.1' : m[4] === 'mono' ? 'Mono' : 'Stereo', m[4] === '7.1' ? 'c-71' : m[4] === '5.1' ? 'c-51' : 'c-st'));
    /* the lanes carry the decoder's samples as they are: bit for bit with
     * the file only where the file is lossless */
    const lossless = /^(FLAC|WAV|ALAC)/.test(m[1]);
    if (m[5]) bChips.appendChild(chip('down ÷' + m[5], 'c-dim'));
    else if (lossless) bChips.appendChild(chip('bit for bit', 'c-ok'));
  }
  if (d.warning) { const w = chip('Heavy for USB', 'c-warn'); w.title = d.warning; bChips.appendChild(w); }
  if (d.state !== 'playing') bChips.appendChild(chip(d.state === 'paused' ? 'Paused' : d.state === 'buffering' ? 'Buffering…' : d.state === 'finishing' ? 'Ending…' : d.state === 'stopping' ? 'Stopping…' : 'Starting…', 'c-warn'));
  const paused = d.state === 'paused';
  if (bPlay.dataset.p !== String(paused)) { bPlay.dataset.p = String(paused); bPlay.innerHTML = paused ? IC.play : IC.pause; }
  bPlay.title = paused ? 'Play' : 'Pause'; bPlay.setAttribute('aria-label', bPlay.title);
  bNext.disabled = !(q.length > d.index + 1);
  const dur = d.duration_s || 0;
  pos.max = dur > 0 ? dur : 1; pos.disabled = !(dur > 0);
  if (!seeking) { pos.value = Math.min(d.position_s || 0, pos.max); tPos.textContent = mmss(d.position_s); }
  updatePlaybackRange(pos);
  tDur.textContent = dur > 0 ? (d.duration_estimated ? '~' : '') + mmss(dur) : '–:––';
  if (!dragging) { vol.value = d.volume_percent; updatePlaybackRange(vol); volT.textContent = vol.value + '%'; }
  laneRates(d); drawGets(d);
}
async function loadSpeakers() {
  if (spkFed) return; /* the speakers page sends its own list (below) */
  try { const s = await fetchJ('/api/speakers'); speakers = (s && s.speakers) || []; } catch (e) {}
}
let spkFed = false;
window.addEventListener('strm-speakers', e => { spkFed = true; speakers = e.detail || []; });
async function poll(ms) {
  clearTimeout(pollT);
  pollT = setTimeout(async () => {
    let d = null; try { d = await fetchJ('/api/player' + (qGen >= 0 ? '?qgen=' + qGen : '')); render(d); } catch (e) {}
    const waiting = d && (d.state === 'starting' || d.metadata_pending);
    poll(waiting ? 250 : d && (d.active || ['buffering', 'stopping'].includes(d.state)) ? 1000 : 3000);
  }, ms);
}
loadSpeakers(); setInterval(loadSpeakers, 10000); poll(0);
})();
