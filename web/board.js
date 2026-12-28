/* The line at the top of every page of a speaker: what it plays, its name and
 * address, what its two outputs drive. It stays in view while scrolling. The
 * settings, logs and speed test pages are the Streamer's too: it has no such
 * line. A page fits it with --bh-m (margin), --bh-x (side padding) and --bh-w
 * (the width of its content). */
(()=>{
 const css=document.createElement('style');
 css.textContent=".bh{position:sticky;top:0;z-index:20;background:color-mix(in srgb,var(--bg) 88%,transparent);-webkit-backdrop-filter:blur(14px);backdrop-filter:blur(14px);border-bottom:1px solid var(--line2,var(--line));margin:var(--bh-m,-20px -20px 0);padding:12px var(--bh-x,20px)}.bh-in{max-width:var(--bh-w,900px);margin:0 auto;display:flex;align-items:center;justify-content:space-between;gap:4px 14px;flex-wrap:wrap}.bh-role{font-size:22px;font-weight:600;line-height:1.2;color:var(--text)}.bh-id{font-size:13px;color:var(--muted);margin-top:2px;overflow-wrap:anywhere}.bh-out{font-size:12px;color:var(--muted);text-align:right;line-height:1.5}.bh-out b{display:block;font-size:13px;font-weight:600;color:var(--accent)}@media(max-width:560px){.bh{padding:10px var(--bh-x,20px)}.bh-role{font-size:19px}.bh-out{text-align:left;flex-basis:100%}.bh-out b{display:inline;margin-right:8px}}";
 document.head.appendChild(css);
 const el=document.createElement('div');el.className='bh';el.hidden=true;
 el.innerHTML="<div class='bh-in'><div><div class='bh-role'></div><div class='bh-id'></div></div><div class='bh-out'><b></b><span></span></div></div>";
 document.body.prepend(el);
 const q=x=>el.querySelector(x),page=document.title;let timer=0;
 async function load(){
  try{
   const r=await fetch('/api/board',{cache:'no-store'});if(!r.ok)return;
   const d=await r.json();
   if(!d.role){clearInterval(timer);return;}
   q('.bh-role').textContent=d.role;q('.bh-id').textContent=[d.name,d.ip].filter(Boolean).join(' · ');
   q('.bh-out b').textContent=d.outputs;q('.bh-out span').textContent=d.detail;
   document.title=d.role+' · '+page;el.hidden=false;
  }catch(e){}
 }
 timer=setInterval(()=>{if(document.visibilityState==='visible')load();},3000);load();
})();
