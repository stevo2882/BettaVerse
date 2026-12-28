#pragma once
// The two pages Aquarium HQ serves itself (no internet needed, no external files):
//   PHONE_HTML  "/"       summary, log a reading or care event, recent history, CSV,
//                         the device password, firmware updates
//   SETUP_HTML  "/setup"  join the home Wi-Fi and pick a timezone (opened by the hotspot)
// They only use the JSON API (docs/api.md). Thresholds come from /api/metrics.
// With a device password set, saves send "Authorization: Bearer <token>" (POST /api/login);
// the phone page keeps the token in localStorage and asks for the password on a 401.

static const char PHONE_HTML[] = R"HTML(<!DOCTYPE html>
<html lang="en"><head><meta charset="utf-8">
<meta name="viewport" content="width=device-width, initial-scale=1">
<title>Aquarium HQ</title>
<style>
:root{--bg:#0f1720;--card:#18232f;--line:#263544;--text:#e6edf3;--muted:#8b9bab;--ok:#3fb950;--warn:#d29922;--alert:#f85149;--accent:#2f81f7}
*{box-sizing:border-box}body{margin:0;background:var(--bg);color:var(--text);font:15px/1.4 -apple-system,system-ui,sans-serif}
main{max-width:520px;margin:0 auto;padding:12px}
header{display:flex;justify-content:space-between;align-items:center;margin:4px 0 12px}
h1{font-size:20px;margin:0}h2{font-size:15px;margin:0 0 8px;color:var(--muted);font-weight:600}
.pill{font-size:12px;padding:3px 10px;border-radius:999px;background:var(--card);color:var(--muted)}
.grid{display:grid;grid-template-columns:1fr 1fr;gap:8px}
.card{background:var(--card);border:1px solid var(--line);border-radius:10px;padding:10px}
.tile .v{font-size:24px;font-weight:600}.tile .l,.tile .m{font-size:12px;color:var(--muted)}
.wide{grid-column:1/3}
.ok{color:var(--ok)}.warning{color:var(--warn)}.alert{color:var(--alert)}.unknown{color:var(--muted)}
.card.warning{border-color:var(--warn)}.card.alert{border-color:var(--alert)}
section{margin-top:16px}
form{display:flex;flex-wrap:wrap;gap:8px;align-items:center}
select,input,button{font:inherit;padding:9px 10px;border-radius:8px;border:1px solid var(--line);background:#0b121a;color:var(--text)}
input{width:110px}button{background:var(--accent);border-color:var(--accent);color:#fff;font-weight:600}
button:disabled{opacity:.5}button.plain{background:none;border-color:var(--line);color:var(--accent);font-weight:400}
.hint{font-size:13px;min-height:18px;width:100%}
ul{list-style:none;margin:0;padding:0}li{display:flex;justify-content:space-between;padding:7px 0;border-bottom:1px solid var(--line);font-size:14px}
li span:last-child{color:var(--muted)}
li button.x{padding:0 4px 0 12px;background:none;border:none;color:var(--muted);font-weight:400}
footer{margin:20px 0;display:flex;gap:16px;font-size:14px}a{color:var(--accent)}
.err{color:var(--alert);font-size:13px}
svg{display:block;width:100%;height:auto;border-radius:6px;margin-top:8px}
#ifile{width:100%;padding:6px}
#sform label{width:120px;font-size:14px}#sform input,#sform select{width:calc(100% - 128px)}
.axis{display:flex;justify-content:space-between;font-size:12px;color:var(--muted)}
</style></head><body><main>
<header><h1 id="tank">Aquarium HQ</h1><span id="overall" class="pill">Loading...</span></header>
<section id="lcard" class="card" hidden><h2>Device password needed</h2>
<form id="lform"><input id="lpass" type="password" autocomplete="current-password" style="width:180px" required>
<button>Log in</button><button type="button" id="lcancel" class="plain">Cancel</button>
<div id="lhint" class="hint unknown">Saving on this device needs its password. Forgotten? Remove it on the screen: Settings.</div></form></section>
<div id="tiles" class="grid"></div>
<p id="change" class="m" style="color:var(--muted);font-size:13px"></p>
<p id="warn" class="err"></p>
<p id="cwarn" class="err"></p>

<section class="card"><h2>Trends</h2>
<form id="tform"><select id="tmetric"></select><select id="tdays"><option value="7">7 days</option>
<option value="30" selected>30 days</option><option value="90">90 days</option></select></form>
<svg id="chart" viewBox="0 0 320 160"></svg><div class="axis"><span id="tfrom">30 days ago</span><span>now</span></div>
<div id="tsum" class="hint"></div></section>

<section class="card"><h2>Log a reading</h2>
<form id="rform"><select id="metric"></select><input id="value" type="number" inputmode="decimal" step="any" required>
<span id="unit"></span><button>Save</button><div id="rhint" class="hint"></div></form></section>

<section class="card"><h2>Log care</h2>
<form id="cform"><select id="ctype"></select>
<input id="amount" type="number" inputmode="numeric" min="0" max="100" step="1" placeholder="%" value="25">
<button>Save</button><div id="chint" class="hint"></div></form></section>

<section class="card"><h2>Recent</h2><ul id="recent"></ul></section>

<section class="card"><h2>Import a CSV</h2>
<form id="iform"><input id="ifile" type="file" accept=".csv,text/csv"><button>Import</button><div id="ihint" class="hint unknown">
Restores an export (or a file in its format). Entries already here are skipped.</div></form></section>
<section class="card"><h2>Names and temperature probe</h2>
<form id="sform"><label for="stank">Tank</label><input id="stank" maxlength="24" autocomplete="off" required>
<label for="sfish">Fish</label><input id="sfish" maxlength="16" autocomplete="off" required>
<label for="spin">Probe's data pin</label><select id="spin"></select>
<button disabled>Save</button><div id="shint" class="hint unknown">The probe is a DS18B20: yellow wire to the pin picked here, red to 3.3 V, black to GND, and a 4.7k resistor between yellow and red.</div></form></section>
<section id="kcard" class="card" hidden><h2>Kid mode</h2>
<p class="hint">Kid mode is on: the screen shows only the fish until a grown-up enters the PIN. Forgot the PIN? Turn kid mode off here, then choose a new PIN on the screen (Settings).</p>
<button type="button" id="koff">Turn off kid mode</button><div id="khint" class="hint"></div></section>
<section class="card"><h2>Device password</h2>
<form id="pform"><div id="pnow" class="hint unknown">Checking...</div>
<input id="pnew" type="password" autocomplete="new-password" maxlength="64" style="width:180px" placeholder="New password">
<button>Save</button><button type="button" id="premove" class="plain" hidden>Remove</button>
<button type="button" id="plogout" class="plain" hidden>Log out here</button><div id="phint" class="hint"></div></form></section>
<section class="card"><h2>Firmware update</h2>
<form id="uform"><div id="unow" class="hint unknown">Checking...</div>
<input id="ufile" type="file" accept=".bin,application/octet-stream"><button>Update</button>
<div id="uhint" class="hint"></div></form></section>
<footer><a href="/api/export.csv">Download CSV</a><a href="/setup">Wi-Fi setup</a></footer>
</main>
<script>
let METRICS=[],LOGM=[];const $=id=>document.getElementById(id);
const LABEL={water_change:'Water change',feeding:'Feeding',medication:'Medication',filter_maintenance:'Filter maintenance',tank_clean:'Tank clean',water_test:'Water test',note:'Note'};
const SRC={sensor:'Sensor',manual:'Manual',import:'Import'};
function age(s){if(s==null)return'before restart';if(s<60)return s+' s ago';if(s<3600)return Math.floor(s/60)+' min ago';
 if(s<172800)return Math.floor(s/3600)+' h ago';return Math.floor(s/86400)+' d ago'}
// A reading as saved, like the screen (metric_format in metrics.cpp): the fewest decimals
// (at least 1 for pH and temperature) that read back as the stored float, so a warning
// reading never shows as an OK value (7.55, not 7.5).
function fmt(v,m){v=+v;for(let d=m.key=='ph'||m.key=='temperature_f'?1:0;d<6;d++){const s=v.toFixed(d);if(Math.fround(+s)===Math.fround(v))return s}return String(Math.fround(v).toPrecision(6)*1)}
// The chart's scale labels: fixed decimals (they're not readings).
function axis(v,m){return m.key=='ph'||m.key=='temperature_f'?(+v).toFixed(1):String(+(+v).toFixed(2))}
function level(m,v){if(v>=m.ok_min&&v<=m.ok_max)return'ok';if(v>=m.warn_min&&v<=m.warn_max)return'warning';return'alert'}
// ms: give up after that long (0: whenever the browser does, over a minute at a dead address).
async function getJSON(u,ms){const c=new AbortController(),t=ms?setTimeout(()=>c.abort(),ms):0;
 try{const r=await fetch(u,{cache:'no-store',signal:c.signal});if(!r.ok)throw new Error(r.status);return await r.json()}finally{clearTimeout(t)}}
function ref(){return Date.now().toString(36)+'-'+Math.random().toString(36).slice(2,8)}
// The same save again within 2 s (a double tap; the device can answer between the taps)
// reuses its client_ref, so the device stores it once and replies duplicate.
let LAST={k:'',r:'',t:0};
function refFor(path,body){const k=path+' '+JSON.stringify(body),t=Date.now();
 if(k!==LAST.k||t-LAST.t>2000)LAST={k:k,r:ref(),t:t};else LAST.t=t;return LAST.r}
// The device password: its token from POST /api/login, kept on this phone.
let TOKEN='';try{TOKEN=localStorage.getItem('aqhq_token')||''}catch(e){}
function setToken(t){TOKEN=t||'';try{if(TOKEN)localStorage.setItem('aqhq_token',TOKEN);else localStorage.removeItem('aqhq_token')}catch(e){}}
// Shows the login card; resolves once logged in, rejects on Cancel. One at a time.
let LOGIN=null;
function askLogin(){if(LOGIN)return LOGIN;LOGIN=new Promise((ok,no)=>{const c=$('lcard'),h=$('lhint');c.hidden=false;c.scrollIntoView();$('lpass').value='';$('lpass').focus();
 $('lform').onsubmit=async ev=>{ev.preventDefault();h.textContent='Checking...';h.className='hint unknown';
  try{const r=await fetch('/api/login',{method:'POST',headers:{'Content-Type':'application/json'},body:JSON.stringify({password:$('lpass').value})});
   const j=await r.json().catch(()=>({}));if(!r.ok)throw new Error(j.error||('HTTP '+r.status));
   setToken(j.token);c.hidden=true;LOGIN=null;pwStatus();ok()}catch(e){h.textContent=e.message;h.className='hint alert'}};
 $('lcancel').onclick=()=>{c.hidden=true;LOGIN=null;no(new Error('not logged in'))}});return LOGIN}
// fetch with the token; a 401 asks for the password and sends it again.
async function send(path,opts){for(;;){const h=Object.assign({},opts.headers);if(TOKEN)h.Authorization='Bearer '+TOKEN;
 const r=await fetch(path,Object.assign({},opts,{headers:h}));if(r.status!=401)return r;setToken('');await askLogin()}}
// Retried on network errors and 5xx (the device stores a save once: client_ref, or the
// import's duplicate check); not after Cancel on the login card.
async function retry(path,opts){let last='';
 for(let i=0;i<3;i++){let r;try{r=await send(path,opts)}catch(e){if(e.message=='not logged in')throw e;last='no connection'}
  if(r){const j=await r.json().catch(()=>({}));if(r.ok)return j;last=j.error||('HTTP '+r.status);if(r.status<500)break}
  await new Promise(r=>setTimeout(r,1500))}throw new Error(last)}
// POST with a client_ref: the device stores it once.
async function post(path,body){body.client_ref=refFor(path,body);
 return retry(path,{method:'POST',headers:{'Content-Type':'application/json'},body:JSON.stringify(body)})}
// CSV import: sent in pieces of 100 lines, each with the header. Retrying (or importing
// the same file again) is safe: the device skips what it already has.
async function postCSV(path,text){return retry(path,{method:'POST',headers:{'Content-Type':'text/csv'},body:text})}
// The Device password card: set, change or remove it (POST /api/password).
async function pwStatus(){try{const s=await getJSON('/api/status');const on=s.password_set;
 $('pnow').textContent=on?'Password on: saving from a phone needs it.'+(TOKEN?' This phone is logged in.':''):'No password: anyone on your home Wi-Fi can save or change settings.';
 $('pnow').className='hint '+(on?'ok':'warning');$('pnew').placeholder=on?'New password':'Password (8-64 characters)';
 $('premove').hidden=!on;$('plogout').hidden=!(on&&TOKEN)}catch(e){$('pnow').textContent='Could not check the password'}}
// Firmware update (POST /api/update): the file as the body, with progress (XMLHttpRequest),
// then the device restarts: wait for it to come back and say which build it runs.
// FW is the build label, which may stay the same across builds; FWID is the running
// image's id (its SHA-256), which tells builds apart.
let FW='',FWID='';
async function fwStatus(){try{const s=await getJSON('/api/status');FW=s.firmware||'';FWID=s.firmware_id||'';
 // Where the log is kept is decided at boot (card.h), so once per page load is enough.
 $('cwarn').textContent={missing:"The microSD card the readings are kept on isn't in: saving to the device's flash. Put it back and restart the screen; what was saved meanwhile goes onto it.",
  failed:"The microSD card can't be used: saving to the device's flash. Check the card (FAT32 or exFAT) and restart the screen."}[s.storage.card]||'';
 $('unow').textContent=s.updates?'Running the build of '+FW+(FWID?' (image '+FWID.slice(0,8)+')':'')+'. Pick aquarium_hq_screen.ino.bin from firmware/tools/build.sh.':'Updates over Wi-Fi are not available here.';
 $('uform').querySelector('button').disabled=!s.updates}catch(e){$('unow').textContent='Could not check the firmware'}}
function upload(f){return new Promise((ok,no)=>{const x=new XMLHttpRequest();x.open('POST','/api/update');
 x.setRequestHeader('Content-Type','application/octet-stream');if(TOKEN)x.setRequestHeader('Authorization','Bearer '+TOKEN);
 x.upload.onprogress=e=>{if(e.lengthComputable)$('uhint').textContent='Sending... '+Math.floor(e.loaded*100/e.total)+'%'};
 x.onload=()=>{let j={};try{j=JSON.parse(x.responseText)}catch(e){}ok({status:x.status,j:j})};
 x.onerror=()=>no(new Error('no connection'));x.send(f)})}
async function update(ev){ev.preventDefault();const f=$('ufile').files[0],h=$('uhint'),b=$('uform').querySelector('button');
 if(!f){h.textContent='Pick the firmware file first';h.className='hint alert';return}
 if(f.size>3*1024*1024){h.textContent='Too big for the device (at most 3 MB): is it the right file?';h.className='hint alert';return}
 b.disabled=true;h.className='hint unknown';h.textContent='Sending...';const old=FW,oldId=FWID;
 try{let r=await upload(f);
  if(r.status==401){setToken('');await askLogin();r=await upload(f)}
  if(r.status!=200)throw new Error(r.j.error||('HTTP '+r.status));
  h.textContent='Installed. The device is restarting...';let away=false;const want=r.j.firmware_id||'';
  const back='The device came back with the old firmware: the new one didn\'t start properly, so it went back by itself.';
  for(const end=Date.now()+90000;Date.now()<end;){await new Promise(r=>setTimeout(r,2000));let s=null;
   try{s=await getJSON('/api/status',5000)}catch(e){away=true;continue}
   const id=s.firmware_id||'';
   if(want&&id){   // the image ids decide: the label may be the same for a new build
    if(id==want&&(want!=oldId||away)){h.textContent=want==oldId?'Installed again: the same image ('+id.slice(0,8)+') is running.'
      :'Updated: now running image '+id.slice(0,8)+' (build of '+s.firmware+'). It keeps it once it has run for a minute on Wi-Fi.';h.className='hint ok';fwStatus();b.disabled=false;return}
    if(away){h.textContent=id==oldId?back:'The device came back running image '+id.slice(0,8)+', not the one sent.';h.className='hint alert';fwStatus();b.disabled=false;return}
    continue}
   if(s.firmware!=old){h.textContent='Updated: now running the build of '+s.firmware+'. It keeps it once it has run for a minute on Wi-Fi.';h.className='hint ok';fwStatus();b.disabled=false;return}
   if(away){h.textContent=back;h.className='hint alert';b.disabled=false;return}}
  h.textContent='The device doesn\'t answer at this address. Its address may have changed: Home on its screen shows it, open that one. If the screen shows no Wi-Fi, give it 10 minutes: it goes back to the old firmware by itself if the new one can\'t connect.';h.className='hint warning'}
 catch(e){h.textContent='Not updated: '+e.message;h.className='hint alert'}b.disabled=false}
async function setPassword(pw,done){const h=$('phint');h.textContent='Saving...';h.className='hint unknown';
 try{const j=await retry('/api/password',{method:'POST',headers:{'Content-Type':'application/json'},body:JSON.stringify({password:pw})});
  setToken(j.token);$('pnew').value='';h.textContent=done;h.className='hint ok'}catch(e){h.textContent='Not changed: '+e.message;h.className='hint alert'}pwStatus()}
async function importCSV(ev){ev.preventDefault();const f=$('ifile').files[0],h=$('ihint'),b=$('iform').querySelector('button');
 if(!f){h.textContent='Pick a CSV file first';h.className='hint alert';return}
 b.disabled=true;try{const lines=(await f.text()).split('\n'),head=lines[0],N=100,t={stored:0,duplicates:0,undated:0,rejected:0};let errs=[];
  for(let i=1;i<lines.length;i+=N){const done=i+N>=lines.length;
   h.textContent='Importing... line '+Math.min(i+N,lines.length)+' of '+lines.length;h.className='hint unknown';
   const j=await postCSV('/api/import?line='+(i+1)+(done?'&done=1':''),head+'\n'+lines.slice(i,i+N).join('\n'));
   for(const k in t)t[k]+=j[k];errs=errs.concat(j.errors)}
  h.textContent='Done: '+t.stored+' added, '+t.duplicates+' already here'+(t.undated?', '+t.undated+' without a time skipped':'')
   +(t.rejected?', '+t.rejected+' rejected (line '+errs[0].line+': '+errs[0].error+')':'');
  h.className='hint '+(t.rejected?'warning':'ok');refresh()}
 catch(e){h.textContent='Import stopped: '+e.message+'. Importing the file again is safe.';h.className='hint alert'}b.disabled=false}
async function refresh(){try{
 const s=await getJSON('/api/summary');$('tank').textContent=s.tank_name;const o=$('overall');o.textContent=s.overall_status=='unknown'?'No data':s.overall_status.toUpperCase();o.className='pill '+s.overall_status;
 $('tiles').innerHTML=METRICS.map((m,i)=>{const d=s.metrics[m.key];
  if(!d)return`<div class="card tile ${i?'':'wide'}"><div class="l">${m.label}</div><div class="v">--</div><div class="m">No data</div></div>`;
  return`<div class="card tile ${d.status} ${i?'':'wide'}"><div class="l">${m.label} <span class="${d.status}">${d.status.toUpperCase()}</span></div>
  <div class="v">${fmt(d.value,m)} <small>${m.unit=='pH'?'':m.unit}</small></div><div class="m">${m.key=='temperature_f'&&s.probe=='ok'?'Probe - live':(SRC[d.source_type]||d.source_type)+' - '+age(d.age_seconds)}</div></div>`}).join('');
 $('change').textContent='Last water change: '+(s.last_water_change_logged?age(s.last_water_change_age_seconds):'none logged')+'. Last fed: '+(s.last_feeding_logged?age(s.last_feeding_age_seconds):'none logged');
 $('warn').textContent=[s.storage_ok?'':'Storage error on the device: saving may fail.',
  s.probe=='missing'?'Temperature probe not answering: check its plug. The temperature shown is the last stored one.':''].filter(x=>x).join(' ');
 const [r,c]=await Promise.all([getJSON('/api/readings?limit=15'),getJSON('/api/care-events?limit=10')]);
 const rows=r.readings.map(e=>{const m=METRICS.find(x=>x.key==e.metric);return{id:e.id,a:e.age_seconds,t:`${m.label} ${fmt(e.value,m)}${m.unit=='pH'?'':' '+m.unit}`,c:e.status}})
  .concat(c.care_events.map(e=>({id:e.id,a:e.age_seconds,t:(LABEL[e.event_type]||e.event_type)+(e.amount_percent!=null?' '+e.amount_percent+'%':''),c:''})))
  .sort((x,y)=>(x.a==null?1e12:x.a)-(y.a==null?1e12:y.a)).slice(0,15);
 $('recent').innerHTML=rows.length?rows.map(x=>`<li><span class="${x.c}">${x.t}</span><span>${age(x.a)}<button class="x" data-id="${x.id}" data-t="${x.t.replace(/"/g,'&quot;')}" title="Remove" aria-label="Remove">&times;</button></span></li>`).join(''):'<li><span>Nothing logged yet</span></li>';
}catch(e){$('overall').textContent='Offline';$('overall').className='pill alert'}trend()}
// Trends: the device averages long histories (GET /api/trend); bands are the ok / warning
// ranges from /api/metrics, the rest is alert. Same colours as the screen.
async function trend(){const m=METRICS[$('tmetric').selectedIndex];if(!m)return;const d=+$('tdays').value;
 $('tfrom').textContent=d+' days ago';
 try{draw(await getJSON('/api/trend?metric='+m.key+'&days='+d),m,d)}catch(e){$('tsum').textContent='Could not load the trend';$('tsum').className='hint alert'}}
function draw(t,m,d){const W=320,H=160,P=6,svg=$('chart'),u=m.unit=='pH'?'':' '+m.unit,s=$('tsum');
 if(!t.points.length){svg.innerHTML=`<rect width="${W}" height="${H}" fill="#0b121a"/><text x="${W/2}" y="${H/2}" text-anchor="middle" fill="#8b9bab" font-size="13">No ${m.label} readings in the last ${d} days</text>`;
  s.textContent=t.undated?t.undated+' saved before a restart without a clock can\'t be shown':'';s.className='hint unknown';return}
 let lo=Math.min(t.min,m.warn_min),hi=Math.max(t.max,m.warn_max);const pad=(hi-lo)*0.08||0.5;const floor=lo-pad<m.min;lo=Math.max(lo-pad,m.min);hi+=pad;
 // Down to the floor (0 ppm): drawn a little below it, so readings there sit 18 px up,
 // clear of the low label; an OK range of one value (0 ppm) gets a 10 px band, and a band
// starting at the floor covers the room under it. As on the screen.
 const ch=H-2*P,bot=floor?hi-(hi-lo)*ch/(ch-18):lo;
 const y=v=>P+(hi-v)/(hi-bot)*ch,x=a=>P+(1-Math.min(a,d*86400)/(d*86400))*(W-2*P);
 const band=(a,b,c)=>{const end=v=>floor&&a<=m.min?H:v;
  if(a==b&&a>=bot&&a<=hi)return`<rect x="0" y="${y(a)-5}" width="${W}" height="${end(y(a)+5)-(y(a)-5)}" fill="${c}"/>`;
  a=Math.max(a,bot);b=Math.min(b,hi);return b>a?`<rect x="0" y="${y(b)}" width="${W}" height="${end(y(a))-y(b)}" fill="${c}"/>`:''};
 const pts=t.points.map(p=>[x(p.age_seconds).toFixed(1),y(p.value).toFixed(1)]);
 svg.innerHTML=`<rect width="${W}" height="${H}" fill="#413038"/>`+band(m.warn_min,m.warn_max,'#474333')+band(m.ok_min,m.ok_max,'#2b4643')
  +`<polyline points="${pts.map(p=>p.join(',')).join(' ')}" fill="none" stroke="#e6edf3" stroke-width="2"/>`
  +(pts.length<=40?pts.map(p=>`<circle cx="${p[0]}" cy="${p[1]}" r="3.5" fill="#e6edf3"/>`).join(''):'')
  +`<text x="4" y="15" fill="#e6edf3" font-size="12">${axis(hi,m)}${u}</text><text x="4" y="${H-5}" fill="#e6edf3" font-size="12">${axis(lo,m)}${u}</text>`;
 const l=t.latest;s.innerHTML=`<span class="${l.status}">Latest ${fmt(l.value,m)}${u}, ${age(l.age_seconds)} (${l.status})</span><br>`
  +`${t.readings} reading${t.readings==1?'':'s'}, low ${fmt(t.min,m)}, high ${fmt(t.max,m)}${t.averaged?' (averaged to fit)':''}`
  +(t.undated?`<br>${t.undated} from before a restart not shown`:'');s.className='hint unknown'}
function rng(m){return m.ok_min==m.ok_max?'OK: '+m.ok_min:'OK range '+m.ok_min+'-'+m.ok_max}
function hint(){const m=LOGM[$('metric').selectedIndex],v=parseFloat($('value').value);$('unit').textContent=m.unit=='pH'?'':m.unit;
 $('value').min=m.min;$('value').max=m.max;const h=$('rhint');if(isNaN(v)){h.textContent=rng(m);h.className='hint unknown';return}
 if(v<m.min||v>m.max){h.textContent='Must be '+m.min+'-'+m.max;h.className='hint alert';return}
 const l=level(m,v);h.textContent=l.toUpperCase()+' ('+rng(m)+')';h.className='hint '+l}
async function submit(ev,form,hintId,path,body){ev.preventDefault();const b=form.querySelector('button'),h=$(hintId);b.disabled=true;h.textContent='Saving...';h.className='hint unknown';
 try{const j=await post(path,body);h.textContent=j.duplicate?'Already saved':'Saved';h.className='hint ok';refresh()}
 catch(e){h.textContent='Not saved: '+e.message;h.className='hint alert'}b.disabled=false}
$('rform').onsubmit=ev=>submit(ev,$('rform'),'rhint','/api/readings',{metric:LOGM[$('metric').selectedIndex].key,value:parseFloat($('value').value),source_type:'manual',source_id:'phone'});
// Remove a mistaken entry: the device keeps the line and adds a void record (POST /api/void).
$('recent').onclick=async ev=>{const b=ev.target.closest('button[data-id]');if(!b)return;
 if(!confirm('Remove "'+b.dataset.t+'"? It is left out of the history, trends and export.'))return;
 b.disabled=true;try{await post('/api/void',{id:b.dataset.id});$('warn').textContent='';refresh()}
 catch(e){b.disabled=false;$('warn').textContent='Not removed: '+e.message}};
$('cform').onsubmit=ev=>{const t=$('ctype').value,b={event_type:t};if(t=='water_change')b.amount_percent=parseFloat($('amount').value);
 submit(ev,$('cform'),'chint','/api/care-events',b)};
$('ctype').onchange=()=>{$('amount').style.display=$('ctype').value=='water_change'?'':'none'};
$('metric').onchange=hint;$('value').oninput=hint;$('tmetric').onchange=trend;$('tdays').onchange=trend;
$('tform').onsubmit=ev=>ev.preventDefault();$('iform').onsubmit=importCSV;
$('pform').onsubmit=ev=>{ev.preventDefault();const p=$('pnew').value;
 if(p.length<8||p.length>64){$('phint').textContent='Use 8-64 characters';$('phint').className='hint alert';return}
 setPassword(p,'Password saved. Other phones log in with it.')};
$('premove').onclick=()=>{if(confirm('Remove the device password? Anyone on your home Wi-Fi can then save and change settings.'))setPassword('','Password removed.')};
$('plogout').onclick=()=>{setToken('');pwStatus()};pwStatus();
// Kid mode (POST /api/kid-mode): the card shows only while it's on; turning it off here is
// the way back from a forgotten PIN.
async function kidStatus(){try{const s=await getJSON('/api/status');$('kcard').hidden=!s.kid_mode}catch(e){}}
$('koff').onclick=async()=>{const h=$('khint'),b=$('koff');b.disabled=true;h.textContent='Turning off...';h.className='hint unknown';
 try{await retry('/api/kid-mode',{method:'POST',headers:{'Content-Type':'application/json'},body:JSON.stringify({on:false})});
  h.textContent='Kid mode is off. The screen opens in a few seconds.';h.className='hint ok'}
 catch(e){h.textContent='Not turned off: '+e.message;h.className='hint alert';b.disabled=false}};kidStatus();
// Names and the probe's pin (/api/settings), kept on the device. The form sends all three, so
// they stay as shown whatever firmware runs next.
async function setLoad(){try{const s=await getJSON('/api/settings');
 $('stank').value=s.tank_name;$('sfish').value=s.fish_name;
 $('spin').innerHTML='<option value="">No probe</option>'+s.probe_pins.map(p=>`<option value="${p}">GPIO ${p}</option>`).join('');
 $('spin').value=s.probe_pin==null?'':s.probe_pin;$('sform').querySelector('button').disabled=false}
 catch(e){$('shint').textContent='Could not load the settings. Reload the page.';$('shint').className='hint alert'}}
// Phone keyboards type curly quotes and long dashes; the screen's font only has the plain ones.
const plain=s=>s.replace(/[\u2018\u2019]/g,"'").replace(/[\u201c\u201d]/g,'"').replace(/[\u2013\u2014]/g,'-').trim();
$('sform').onsubmit=async ev=>{ev.preventDefault();const h=$('shint'),b=$('sform').querySelector('button'),pin=$('spin').value;
 const say=(t,c)=>{h.textContent=t;h.className='hint '+c};b.disabled=true;say('Saving...','unknown');
 try{const s=await retry('/api/settings',{method:'POST',headers:{'Content-Type':'application/json'},
   body:JSON.stringify({tank_name:plain($('stank').value),fish_name:plain($('sfish').value),probe_pin:pin?+pin:null})});
  $('stank').value=s.tank_name;$('sfish').value=s.fish_name;$('tank').textContent=s.tank_name;
  if(!pin)say('Saved. The screen shows it in a few seconds.','ok');
  else{say('Saved. Looking for the probe...','unknown');let found=false;
   for(let i=0;i<8&&!found;i++){await new Promise(r=>setTimeout(r,2000));
    try{found=(await getJSON('/api/summary')).probe=='ok'}catch(e){}}
   if(found)say('Saved. The probe is working.','ok');
   else say('Saved, but no probe answers on GPIO '+pin+'. Check the pin, the wires and the 4.7k resistor.','warning')}
  refresh()}
 catch(e){say('Not saved: '+e.message,'alert')}b.disabled=false};setLoad();
$('uform').onsubmit=update;fwStatus();
(async()=>{try{const m=await getJSON('/api/metrics');METRICS=m.metrics;
 // the Log form lists water tests first, temperature last (like the screen)
 LOGM=METRICS.filter(x=>x.key!='temperature_f').concat(METRICS.filter(x=>x.key=='temperature_f'));
 $('metric').innerHTML=LOGM.map(x=>`<option>${x.label}</option>`).join('');
 $('tmetric').innerHTML=METRICS.map(x=>`<option>${x.label}</option>`).join('');$('tmetric').selectedIndex=METRICS.findIndex(x=>x.key=='ph');
 $('ctype').innerHTML=m.care_types.map(t=>`<option value="${t}">${LABEL[t]||t}</option>`).join('');
 hint();refresh();setInterval(refresh,30000)}
 catch(e){$('overall').textContent='Offline';$('overall').className='pill alert'}})();
</script></body></html>)HTML";

static const char SETUP_HTML[] = R"HTML(<!DOCTYPE html>
<html lang="en"><head><meta charset="utf-8">
<meta name="viewport" content="width=device-width, initial-scale=1">
<title>Aquarium HQ setup</title>
<style>
:root{--bg:#0f1720;--card:#18232f;--line:#263544;--text:#e6edf3;--muted:#8b9bab;--ok:#3fb950;--alert:#f85149;--accent:#2f81f7}
*{box-sizing:border-box}body{margin:0;background:var(--bg);color:var(--text);font:15px/1.4 -apple-system,system-ui,sans-serif}
main{max-width:460px;margin:0 auto;padding:16px}h1{font-size:20px}
.card{background:var(--card);border:1px solid var(--line);border-radius:10px;padding:12px;margin:12px 0}
label{display:block;font-size:13px;color:var(--muted);margin:10px 0 4px}
input,select,button{font:inherit;width:100%;padding:10px;border-radius:8px;border:1px solid var(--line);background:#0b121a;color:var(--text)}
button{background:var(--accent);border-color:var(--accent);color:#fff;font-weight:600;margin-top:14px}
button.plain{background:transparent;color:var(--accent);margin-top:8px}
ul{list-style:none;margin:6px 0 0;padding:0}li{padding:8px;border-bottom:1px solid var(--line);cursor:pointer;display:flex;justify-content:space-between}
li span{color:var(--muted);font-size:13px}.m{color:var(--muted);font-size:13px}.ok{color:var(--ok)}.alert{color:var(--alert)}
a{color:var(--accent)}
</style></head><body><main>
<h1>Aquarium HQ Wi-Fi setup</h1>
<div class="card" id="now">Checking...</div>
<form class="card" id="f">
<label for="ssid">Home network (2.4 GHz)</label><input id="ssid" required maxlength="32" autocomplete="off">
<button type="button" class="plain" id="scan">Find networks</button><ul id="nets"></ul>
<label for="pass">Password</label><input id="pass" type="password" maxlength="63" autocomplete="off" placeholder="Empty: keep the saved one">
<label for="tz">Timezone</label><select id="tz"></select>
<input id="tzc" placeholder="POSIX TZ, e.g. EST5EDT,M3.2.0,M11.1.0" style="display:none;margin-top:8px">
<label for="dpass" id="dlabel">Device password (optional)</label>
<input id="dpass" type="password" maxlength="64" autocomplete="off" placeholder="8-64 characters: needed to save from phones">
<button id="save">Save and connect</button><p id="msg" class="m"></p>
</form>
<p class="m">Back to <a href="/">Aquarium HQ</a></p>
</main>
<script>
const $=id=>document.getElementById(id);
const ZONES=[['US Eastern','EST5EDT,M3.2.0,M11.1.0'],['US Central','CST6CDT,M3.2.0,M11.1.0'],['US Mountain','MST7MDT,M3.2.0,M11.1.0'],
 ['US Arizona','MST7'],['US Pacific','PST8PDT,M3.2.0,M11.1.0'],['US Alaska','AKST9AKDT,M3.2.0,M11.1.0'],['US Hawaii','HST10'],
 ['UK / Ireland','GMT0BST,M3.5.0/1,M10.5.0'],['Central Europe','CET-1CEST,M3.5.0,M10.5.0/3'],['Australia Eastern','AEST-10AEDT,M10.1.0,M4.1.0/3'],
 ['UTC','UTC0'],['Other...','']];
$('tz').innerHTML=ZONES.map((z,i)=>`<option value="${i}">${z[0]}</option>`).join('');
$('tz').onchange=()=>{$('tzc').style.display=ZONES[$('tz').value][1]?'none':''};
function esc(s){return s.replace(/[&<>"]/g,c=>({'&':'&amp;','<':'&lt;','>':'&gt;','"':'&quot;'}[c]))}
async function status(){const s=await (await fetch('/api/status',{cache:'no-store'})).json();const w=s.wifi;
 $('now').innerHTML=w.connected?`<span class="ok">Connected to ${esc(w.ssid)}</span><br><span class="m">Open <a href="http://${s.hostname}.local">http://${s.hostname}.local</a> or <a href="http://${w.ip}">http://${w.ip}</a> on your home Wi-Fi.</span>`
  :(w.ssid?`<span class="alert">Not connected to ${esc(w.ssid)}${w.problem?': '+esc(w.problem):''}</span>`:'<span class="m">No home network set yet.</span>')+(w.hotspot?`<br><span class="m">You're on the setup hotspot "${esc(w.hotspot_ssid)}".</span>`:'');
 return s}
let PWSET=false;
// The device password: set with this page if there's none (optional), or needed if there is.
async function token(){const p=$('dpass').value;if(!p&&!PWSET)return'';
 if(!PWSET&&(p.length<8||p.length>64))throw new Error('the device password must be 8-64 characters');
 const r=await fetch(PWSET?'/api/login':'/api/password',{method:'POST',headers:{'Content-Type':'application/json'},body:JSON.stringify({password:p})});
 const j=await r.json().catch(()=>({}));if(!r.ok)throw new Error(PWSET?'device password: '+(j.error||r.status):(j.error||r.status));PWSET=true;return j.token}
(async()=>{try{const s=await status();if(!$('ssid').value)$('ssid').value=s.wifi.ssid||'';
 PWSET=s.password_set;if(PWSET){$('dlabel').textContent='Device password';$('dpass').placeholder='Needed to change settings';$('dpass').required=true}
 const i=ZONES.findIndex(z=>z[1]==s.timezone);if(i>=0)$('tz').value=i;else{$('tz').value=ZONES.length-1;$('tzc').value=s.timezone;$('tzc').style.display=''}
 if(!s.wifi_setup){$('save').disabled=true;$('msg').textContent='Wi-Fi setup is not available here.'}}catch(e){$('now').textContent='Could not reach Aquarium HQ.'}})();
$('scan').onclick=async()=>{$('scan').textContent='Searching...';try{const r=await (await fetch('/api/wifi/scan')).json();
 $('nets').innerHTML=r.networks.map(n=>`<li data-s="${esc(n.ssid)}">${esc(n.ssid)}<span>${n.secure?'locked ':''}${n.rssi} dBm</span></li>`).join('')||'<li>None found</li>';
 for(const li of $('nets').children)li.onclick=()=>{if(li.dataset.s){$('ssid').value=li.dataset.s;$('pass').focus()}}}
 catch(e){$('nets').innerHTML='<li>Scan failed</li>'}$('scan').textContent='Find networks'};
$('f').onsubmit=async ev=>{ev.preventDefault();const tz=ZONES[$('tz').value][1]||$('tzc').value.trim();const m=$('msg');
 m.className='m';m.textContent='Saving...';$('save').disabled=true;
 try{const t=await token(),h={'Content-Type':'application/json'};if(t)h.Authorization='Bearer '+t;
  const r=await fetch('/api/wifi',{method:'POST',headers:h,body:JSON.stringify({ssid:$('ssid').value,password:$('pass').value,timezone:tz})});
  const j=await r.json();if(!r.ok)throw new Error(j.error||r.status);
  m.textContent='Saved. Connecting to '+$('ssid').value+'...';
  for(let i=0;i<20;i++){await new Promise(r=>setTimeout(r,2000));try{const s=await status();
   if(s.wifi.connected&&s.wifi.ssid==$('ssid').value){m.className='m ok';m.textContent='Connected. The setup hotspot turns off in about 2 minutes: rejoin your home Wi-Fi and use the address above.';$('save').disabled=false;return}
   if(!s.wifi.connected&&s.wifi.problem&&i>=1){m.className='m alert';m.textContent='Not connected: '+s.wifi.problem+' Check it and save again.';$('save').disabled=false;return}}catch(e){}}
  m.className='m alert';m.textContent='Not connected yet. Check the password and that the network is 2.4 GHz; the screen shows the status too.'}
 catch(e){m.className='m alert';m.textContent='Not saved: '+e.message}$('save').disabled=false};
</script></body></html>)HTML";
