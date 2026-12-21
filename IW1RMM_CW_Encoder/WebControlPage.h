#pragma once

#include <pgmspace.h>

static const char WEB_CONTROL_PAGE[] PROGMEM = R"HTML(<!doctype html>
<html lang="en">
<meta charset="utf-8">
<meta name="viewport" content="width=device-width, initial-scale=1">
<link rel="icon" href="data:,">
<title>IW1RMM CW Encoder · Web Control</title>
<style>
:root{color-scheme:dark;--panel:#19232e;--line:#354556;--muted:#a9bdd0;--accent:#8bd6ff}
*{box-sizing:border-box}body{margin:0;background:#10171f;color:#f1f5fa;font:16px system-ui,sans-serif}
main{max-width:760px;margin:auto;padding:16px}header{margin-bottom:16px}h1{font-size:clamp(19px,5vw,27px);margin:0}
h2{font-size:1rem;margin:0 0 10px;color:var(--accent)}header p{margin:4px 0;color:var(--muted)}
section{padding:12px;background:var(--panel);border:1px solid var(--line);border-radius:8px;margin-bottom:12px}
.row{display:flex;gap:8px;align-items:center;flex-wrap:wrap}.grid{display:grid;grid-template-columns:repeat(auto-fit,minmax(125px,1fr));gap:8px}
label{display:grid;gap:4px;color:var(--muted)}strong{display:block;color:#fff}.reading{font-size:.875rem;color:var(--muted)}
button,input,select,textarea{font:inherit;border:1px solid #536b82;border-radius:6px;padding:8px;color:#fff;background:#10171f}
input,select,textarea{width:100%;min-width:0}button{min-height:44px;cursor:pointer;background:#263a4d}
button:disabled,fieldset:disabled{opacity:.52}fieldset{padding:0;border:0;margin:0;min-width:0}
#stop{font-weight:800;background:#ad231f;border-color:#ec706a;min-width:100px}#send,#connect{background:#155674}
textarea{resize:vertical;min-height:82px;margin:6px 0 8px}#notice{min-height:1.5em;margin:8px 0 0;color:#ffdd9b;overflow-wrap:anywhere}
#monitor{margin:8px 0;min-height:4em;max-height:9em;overflow:auto;white-space:pre-wrap;overflow-wrap:anywhere;background:#10171f;border:1px solid var(--line);border-radius:6px;padding:8px}
#feedback{font-size:.875rem;color:var(--muted)}
</style>
<main>
<header><h1>IW1RMM CW ENCODER</h1><p>WEB CONTROL · <span id="version">v7.8.0</span></p></header>
<section aria-label="Device status">
 <div class="row"><button id="connect" type="button">Connect</button><span id="link" role="status">Disconnected</span></div>
 <div class="grid" style="margin-top:10px">
  <div class="reading">IP address<strong id="ip">—</strong></div><div class="reading">CW / KEY / TX<strong id="cw">—</strong></div>
  <div class="reading">Local / WEB queue<strong id="queue">—</strong></div>
 </div><p id="notice" role="status"></p>
</section>
<section aria-labelledby="cw-title">
 <h2 id="cw-title">CW transmission</h2>
 <fieldset id="sendBox" disabled>
  <label for="message">Morse text</label><textarea id="message" rows="3" maxlength="192"></textarea>
  <div class="row"><button id="send" type="button">SEND</button><button id="stop" type="button">STOP</button><button data-op="c" type="button">CLEAR</button></div>
  <div class="row" style="margin-top:8px" aria-label="Stored messages">
   <button data-op="q" type="button">CQ</button><button data-op="n" type="button">NAME</button>
   <button data-op="h" type="button">QTH</button><button data-op="i" type="button">RIG</button>
   <button data-op="a" type="button">ANT</button><button data-op="z" type="button">RST</button>
  </div>
 </fieldset>
</section>
<section aria-labelledby="monitor-title">
 <h2 id="monitor-title">CW MONITOR</h2>
 <pre id="monitor" tabindex="0" aria-label="Morse character history"></pre>
 <div class="row">
  <button id="clearMonitor" type="button">CLEAR MONITOR</button>
 </div>
 <div id="feedback" role="status">Feedback disconnected</div>
</section>
<section aria-labelledby="param-title">
 <h2 id="param-title">Settings</h2>
 <fieldset id="settings" class="grid" disabled>
  <label>WPM <input id="wpm" type="number" min="5" max="100" step="1"></label>
  <label>Sidetone (Hz) <input id="freq" type="number" min="300" max="1200" step="1"></label>
  <label>Volume <select id="volume"><option value="0">Mute</option><option>1</option><option>2</option><option>3</option><option>4</option></select></label>
  <label>Keyer <select id="mode"><option value="A">Iambic A</option><option value="B">Iambic B</option><option value="K">Manual</option><option value="O">Auto</option></select></label>
  <label>RATIO <input id="ratio" type="number" min="2.5" max="4" step="0.01"></label>
  <label>WEIGHT <input id="weight" type="number" min="0.8" max="1.2" step="0.01"></label>
 </fieldset>
</section>
<section>
 <details><summary>Macro</summary>
  <fieldset id="macroBox" disabled>
   <label>Macro <select id="macroIndex"><option value="0">CQ</option><option value="1">NAME</option><option value="2">ANT/RIG</option><option value="3">QTH</option><option value="4">RST</option><option value="5">TEST</option></select></label>
   <label>Text <input id="macroData" maxlength="192"></label>
   <div class="row"><button id="macroRead">Read</button><button id="macroWrite">Save macro</button></div>
  </fieldset>
 </details>
</section>
<section>
 <details><summary>QSO LOGGER</summary>
  <fieldset id="qsoBox" disabled>
   <div class="grid">
    <label>CALL <input id="qcall" maxlength="20"></label>
    <label>UTC date (YYYYMMDD) <input id="qdate" inputmode="numeric" maxlength="8"></label>
    <label>UTC time (HHMMSS) <input id="qtime" inputmode="numeric" maxlength="6"></label>
    <label>BAND <input id="qband" maxlength="6"></label>
    <label>FREQ (MHz) <input id="qfreq" inputmode="decimal" maxlength="16"></label>
    <label>MODE <select id="qmode"><option>CW</option><option>SSB</option><option>AM</option><option>FM</option><option>RTTY</option><option>PSK</option><option>MFSK</option><option>DIGVOICE</option></select></label>
    <label><span id="qsentLabel">RST_SENT</span> <input id="qsent" inputmode="numeric" maxlength="3"></label>
    <label><span id="qreceivedLabel">RST_RCVD</span> <input id="qreceived" inputmode="numeric" maxlength="3"></label>
    <label>STATION_CALLSIGN <input id="qstation" maxlength="20"></label>
    <label>COMMENT <input id="qcomment" maxlength="64"></label>
    <label>MY_POTA_REF <input id="qpota" maxlength="20"></label>
    <label>MY_SOTA_REF <input id="qsota" maxlength="20"></label>
   </div>
   <div class="row"><button id="qsave" disabled>SAVE QSO</button><button id="qclear">CLEAR</button></div>
   <p id="qactiveStatus" role="status">NO LOG OPEN</p>
   <p id="logStatus" role="status"></p>
   <p id="qsaveStatus" role="status"></p>
   <div class="row"><button id="qnewer" disabled>Newer</button><button id="qolder" disabled>Older</button></div>
   <pre id="qrecords" style="white-space:pre-wrap;overflow-wrap:anywhere;max-height:14em;overflow:auto"></pre>
   <label>New log name (no extension) <input id="qnewName" maxlength="32"></label>
   <div class="row"><button id="qnewLog">NEW LOG</button></div>
   <label>ADIF logs <select id="qlogList" size="4"></select></label>
   <div class="row"><button id="qlogs">Refresh list</button><button id="qlogNext" disabled>Next page</button>
    <button id="qopen">OPEN LOG</button><button id="qclose" disabled>CLOSE LOG</button><button id="qview">VIEW LOG</button>
    <button id="qdownload">Download ADIF</button><button id="qdelete">Delete</button></div>
   <label>Upload ADIF <input id="qfile" type="file" accept=".adi"></label>
   <button id="qupload">Upload ADIF</button>
  </fieldset>
 </details>
</section>
<section>
 <details><summary>SD files</summary>
  <fieldset id="fileBox" disabled>
   <label>TXT <select id="fileList"></select></label>
   <div class="row"><button id="fileRefresh">Refresh list</button><button id="fileNext" disabled>Next page</button>
    <button id="fileDownload">Download</button><button id="filePlay">Play</button><button id="fileDelete">Delete</button></div>
   <label>Upload TXT <input id="fileInput" type="file" accept=".txt,text/plain"></label>
   <button id="fileUpload">Upload</button>
  </fieldset>
 </details>
 <p id="adminStatus" role="status"></p>
</section>
</main>
<script>
'use strict';
const el=id=>document.getElementById(id);
let token='', timer=0, pending=0, busy=false, run=0, retryAt=0;
let cursor=0;
let adminBusy=false, fileCursor=0, logIndex=0, priorDraft=null;
const MonitorLimit=4096;
const notice=s=>el('notice').textContent=s;
const feedback=s=>el('feedback').textContent=s;
function appendMonitor(text){
 const log=el('monitor');
 log.textContent=(log.textContent+text).slice(-MonitorLimit);
 log.scrollTop=log.scrollHeight;
}
function showFeedback(data){
 cursor=data.cursor;
 let text='';
 for(const value of data.events)text+=String.fromCharCode(value);
 if(data.gap)appendMonitor('\n[…]\n');
 if(text)appendMonitor(text);
 if(data.gap)feedback('Events missed. Feedback resynchronized.');
 else feedback('Monitor active');
}
el('clearMonitor').onclick=()=>{el('monitor').textContent='';};
function disconnect(msg){
 ++run;token='';pending=0;cursor=0;busy=false;clearTimeout(timer);
 feedback('Feedback disconnected');
 priorDraft=null;el('qsave').textContent='SAVE QSO';
 activeLog='';el('qactiveStatus').textContent='NO LOG OPEN';el('qsave').disabled=el('qclose').disabled=true;
 el('link').textContent='Disconnected';el('connect').disabled=false;
 el('sendBox').disabled=el('settings').disabled=true;
 el('macroBox').disabled=el('qsoBox').disabled=el('fileBox').disabled=true;
 for(const name of ['ip','cw','queue'])el(name).textContent='—';
 notice(msg);
}
async function request(path,method='GET',body){
 const headers={'X-CW-Client':'1'};
 if(token)headers['X-CW-Session']=token;
 if(path==='/state')headers['X-CW-Cursor']=String(cursor);
 const controller=new AbortController();
 const timeout=setTimeout(()=>controller.abort(),2100);
 try{
  const res=await fetch(path,{method,headers,body,cache:'no-store',signal:controller.signal});
  const payload=await res.text();
  return {ok:res.ok,status:res.status,payload};
 }finally{clearTimeout(timeout);}
}
function schedule(ms=adminBusy?750:500){clearTimeout(timer);timer=setTimeout(refresh,ms);}
function show(data){
 el('link').textContent='WEB session active';el('version').textContent=data.version;
 el('ip').textContent=data.ip;el('queue').textContent=data.local+' / '+data.web;
 el('cw').textContent=(data.cw?'CW':'Idle')+' / '+(data.key?'KEY ON':'KEY OFF')+' / '+(data.tx?'TX ON':'TX OFF');
 for(const name of ['wpm','freq','volume','mode','ratio','weight']){
  if(document.activeElement!==el(name))el(name).value=['ratio','weight'].includes(name)?(data[name]/100).toFixed(2):data[name];
 }
 if(pending&&data.result===pending){pending=0;notice(data.ok?'Command completed':'Command rejected or queue full');}
}
async function refresh(){
 if(!token)return;
 if(busy){schedule(200);return;}
 const epoch=run;busy=true;
 try{
  const res=await request('/state');
  if(epoch!==run)return;
  if(res.status===403){disconnect('Session expired or disabled on the CYD');return;}
  let more=false;
  if(res.status!==503){
   if(!res.ok)throw Error();
   const data=JSON.parse(res.payload);
   show(data);showFeedback(data);more=data.more;
   retryAt=Date.now();
  }
  else retryAt=Date.now();
  if(epoch===run)schedule(more&&!adminBusy?60:undefined);
 }catch{
  if(epoch!==run)return;
  feedback('Waiting for feedback');
  if(Date.now()-retryAt<2600)schedule(200);else disconnect('Connection lost');
 }finally{if(epoch===run)busy=false;}
}
el('connect').onclick=async()=>{
 el('connect').disabled=true;notice('');
 try{
  const res=await request('/claim','POST');
  if(res.status===409)throw Error('WEB session already in use. Disconnect the other browser or tab, then try again.');
  if(!res.ok)throw Error(res.payload);
  token=res.payload;cursor=0;retryAt=Date.now();
  el('sendBox').disabled=el('settings').disabled=false;
  el('macroBox').disabled=el('qsoBox').disabled=el('fileBox').disabled=false;
  await refresh();
 }catch(error){disconnect(error.message||'CYD unreachable');}
};
async function command(body){
 if(!token)return;
 if(pending){notice('Wait for the previous command to finish');return;}
 if(busy){notice('Update in progress. Try again.');return;}
 const epoch=run;busy=true;
 try{
  const res=await request('/command','POST',body);
  const reply=res.payload;if(epoch!==run)return;
  if(res.status===403){disconnect(reply);return;}
  if(res.status!==202){notice(reply);return;}
  pending=Number(reply);notice('Command queued');schedule(150);
 }catch{if(epoch===run)notice('No response. Check status before retrying.');}
 finally{if(epoch===run)busy=false;}
}
el('send').onclick=()=>command('t'+el('message').value);
for(const button of document.querySelectorAll('[data-op]'))button.onclick=()=>command(button.dataset.op);
for(const [id,prefix] of Object.entries({wpm:'w',freq:'f',volume:'v',mode:'m',ratio:'r',weight:'s'})){
 el(id).onchange=event=>{
  const field=event.target;
  if(!field.value||!field.checkValidity()){notice('Value out of range');return;}
  command(prefix+(['ratio','weight'].includes(id)?Math.round(Number(field.value)*100):field.value));
 };
}
el('stop').onclick=async()=>{
 if(!token)return;
 const epoch=++run;clearTimeout(timer);el('stop').disabled=true;
 try{
  const res=await request('/stop','POST');
  if(epoch===run)disconnect(res.ok||res.status===403?'STOP. Reconnect to resume.':'STOP unconfirmed. The session will time out.');
 }catch{if(epoch===run)disconnect('STOP unconfirmed. Use STOP on the CYD.');}
 finally{el('stop').disabled=false;}
};
const qfields=['qcall','qdate','qtime','qband','qfreq','qmode','qsent','qreceived','qstation','qcomment','qpota','qsota'];
const defaults=['qdate','qtime','qband','qmode','qsent','qreceived','qstation'];
let viewedLog='',logCursor=0,activeLog='';
async function admin(path,method='GET',body){
 const auth=token;
 for(let attempt=0;;attempt++){
  const res=await fetch('/manage/'+path,{method,body,cache:'no-store',
   headers:{'X-CW-Client':'1','X-CW-Session':auth}});
  const result=await res.text();
  if(res.ok)return result;
  if(res.status===429&&method==='GET'&&!attempt&&token===auth){
   await new Promise(resolve=>setTimeout(resolve,300));
   continue;
  }
  throw Error(result||'HTTP '+res.status);
 }
}
async function adminAction(action){
 if(!token||adminBusy)return;
 const epoch=run;
 adminBusy=true;
 el('adminStatus').textContent='Working';
 try{
  const message=await action();
  if(epoch===run)el('adminStatus').textContent=message||'Operation completed';
 }catch(error){if(epoch===run)el('adminStatus').textContent=error.message||'Operation failed';}
 finally{adminBusy=false;}
}
async function getDefaults(){
 const values=(await admin('defaults')).split('\n');
 qfields.forEach(id=>el(id).value='');
 defaults.forEach((id,i)=>el(id).value=values[i]);
 updateReportLabels();
 el('logStatus').textContent=values[0]&&values[1]?'Check UTC date and time':'Set UTC date and time';
 priorDraft=null;el('qsave').textContent='SAVE QSO';el('qsaveStatus').textContent='';
}
function updateReportLabels(adjust=false){
 const phone=['SSB','AM','FM','DIGVOICE'].includes(el('qmode').value);
 const report=phone?'RS':'RST';
 el('qsentLabel').textContent=report+'_SENT';
 el('qreceivedLabel').textContent=report+'_RCVD';
 if(adjust)for(const id of ['qsent','qreceived']){
  if(phone&&el(id).value==='599')el(id).value='59';
  if(!phone&&el(id).value==='59')el(id).value='599';
 }
}
async function refreshLogStatus(){
 const [id,count,missing]=(await admin('logstatus')).split('\n');
 if(id!==activeLog){priorDraft=null;el('qsave').textContent='SAVE QSO';}
 activeLog=id;
 el('qactiveStatus').textContent=id?'OPEN · '+id+' · '+count+' QSO':
  missing==='1'?'NO LOG OPEN · File unavailable':'NO LOG OPEN';
 el('qsave').disabled=el('qclose').disabled=!id;
}
function selectedLog(){
 const id=el('qlogList').value;
 if(!id)throw Error('Select an ADIF file');
 return id;
}
async function showLog(index=0,id=selectedLog()){
 const raw=await admin('viewadi?'+index+','+encodeURIComponent(id));
 const end=raw.indexOf('\n');
 const total=Number(raw.slice(0,end)), record=raw.slice(end+1);
 logIndex=index;viewedLog=id;
 el('logStatus').textContent=id+' · QSO '+total+(record?' · record '+(index+1)+' from newest':'');
 el('qnewer').disabled=index===0;
 el('qolder').disabled=index+1>=total;
 const lines=[];
 const pattern=/<([A-Z_]+):(\d+)>/g;
 for(let match;(match=pattern.exec(record));){
  const n=Number(match[2]), begin=pattern.lastIndex;
  lines.push(match[1]+' '+record.slice(begin,begin+n));
  pattern.lastIndex=begin+n;
 }
 el('qrecords').textContent=lines.join('\n');
}
async function listLogs(cursor=0){
 const previous=el('qlogList').value;
 const list=(await admin('logs?'+cursor)).split('\n');
 logCursor=Number(list.pop());
 el('qlogList').replaceChildren(...list.filter(Boolean).map(id=>new Option(id,id)));
 el('qlogList').value=list.includes(previous)?previous:(list[0]||'');
 el('qlogNext').disabled=!logCursor;
}
function saveDownload(path,name){
 const a=document.createElement('a');
 a.href='/manage/'+path;a.download=name;a.click();
}
async function filePage(cursor){
 const list=(await admin('files?'+cursor)).split('\n');
 fileCursor=Number(list.pop());
 el('fileList').replaceChildren(...list.filter(Boolean).map(name=>new Option(name,name)));
 el('fileNext').disabled=!fileCursor;
}
el('macroRead').onclick=()=>adminAction(async()=>{
 const index=el('macroIndex').value;
 const text=await admin('macro?'+index);
 if(el('macroIndex').value===index)el('macroData').value=text;
});
el('macroWrite').onclick=()=>adminAction(()=>admin('macro?'+el('macroIndex').value,'POST',el('macroData').value));
el('qclear').onclick=()=>adminAction(getDefaults);
el('qnewer').onclick=()=>adminAction(()=>showLog(logIndex-1,viewedLog));
el('qolder').onclick=()=>adminAction(()=>showLog(logIndex+1,viewedLog));
el('qmode').onchange=()=>updateReportLabels(true);
el('qlogs').onclick=()=>adminAction(()=>listLogs(0));
el('qlogNext').onclick=()=>adminAction(()=>listLogs(logCursor));
el('qnewLog').onclick=()=>adminAction(async()=>{
 const name=el('qnewName').value.trim();
 if(!/^[A-Za-z0-9_-]{1,32}$/.test(name))throw Error('ADIF name: letters, digits, hyphen or underscore');
 const result=await admin('newlog?'+encodeURIComponent(name),'POST');
 await refreshLogStatus();await listLogs();
 return result;
});
el('qopen').onclick=()=>adminAction(async()=>{
 const result=await admin('openadi?'+encodeURIComponent(selectedLog()),'POST');
 await refreshLogStatus();
 return result;
});
el('qclose').onclick=()=>adminAction(async()=>{
 const result=await admin('closeadi?'+encodeURIComponent(activeLog),'POST');
 await refreshLogStatus();
 return result;
});
el('qview').onclick=()=>adminAction(()=>showLog());
el('qdownload').onclick=()=>adminAction(()=>{
 const id=selectedLog();saveDownload('adif?'+encodeURIComponent(id),id.split('/').pop());
});
el('qdelete').onclick=()=>adminAction(async()=>{
 const id=selectedLog();
 if(!confirm('Permanently delete '+id+'?'))return;
 const result=await admin('adif?'+encodeURIComponent(id),'DELETE');
 if(viewedLog===id){viewedLog='';el('qrecords').textContent='';el('logStatus').textContent='';el('qolder').disabled=el('qnewer').disabled=true;}
 await listLogs();await refreshLogStatus();
 return result;
});
el('qupload').onclick=()=>adminAction(async()=>{
 const file=el('qfile').files[0];
 if(!file||!file.size||file.size>65536||!/\.adi$/i.test(file.name))throw Error('Select an ADIF file from 1 to 65536 bytes');
 const result=await admin('adif?'+encodeURIComponent(file.name),'PUT',file);
 await listLogs();
 return result;
});
for(const id of qfields)el(id).addEventListener('input',()=>{
 priorDraft=null;el('qsave').textContent='SAVE QSO';
});
el('qsave').onclick=()=>adminAction(async()=>{
 const values=qfields.map(id=>el(id).value.trim());
 if(values.some(value=>/[\r\n]/.test(value)))throw Error('Use one line per field');
 const id=activeLog,draft=values.join('\n'),key=id+'\n'+draft,confirmed=key===priorDraft;
 if(!id)throw Error('NO LOG OPEN');
 try{
  await admin('log?'+(confirmed?'1,':'0,')+encodeURIComponent(id),'POST',draft);
 }catch(error){
  if(error.message.startsWith('PRIOR:')){
   priorDraft=key;
   el('qsave').textContent='CONFIRM QSO';
   el('qsaveStatus').textContent='QSO already worked today on the same band and mode. Confirm to save another.';
   return el('qsaveStatus').textContent;
  }
  priorDraft=null;el('qsave').textContent='SAVE QSO';
  el('qsaveStatus').textContent='QSO NOT SAVED · '+error.message;
  throw error;
 }
 priorDraft=null;el('qsave').textContent='SAVE QSO';
 el('qsaveStatus').textContent='QSO SAVED';
 try{await showLog(0);}catch{el('logStatus').textContent='QSO saved. Count unavailable.';}
 return 'QSO saved';
});
el('fileRefresh').onclick=()=>adminAction(()=>filePage(0));
el('fileNext').onclick=()=>adminAction(()=>filePage(fileCursor));
function selectedFile(){
 const name=el('fileList').value;
 if(!name)throw Error('Select a TXT file');
 return name;
}
el('fileDownload').onclick=()=>adminAction(()=>{
 const name=selectedFile();
 saveDownload('txt?'+encodeURIComponent(name),name);
});
el('filePlay').onclick=()=>adminAction(()=>admin('play?'+encodeURIComponent(selectedFile()),'POST'));
el('fileDelete').onclick=()=>adminAction(async()=>{
 const name=selectedFile();
 if(!confirm('Delete '+name+'?'))return 'Delete cancelled';
 const message=await admin('txt?'+encodeURIComponent(name),'DELETE');
 await filePage(0);
 return message;
});
el('fileUpload').onclick=()=>adminAction(async()=>{
 const file=el('fileInput').files[0];
 if(!file||file.size>65536)throw Error('Select a TXT file up to 64 KiB');
 if(!/^[A-Za-z0-9_-]{1,44}\.txt$/i.test(file.name))throw Error('TXT name: letters, digits, hyphen or underscore');
 const message=await admin('txt?'+encodeURIComponent(file.name),'PUT',file);
 await filePage(0);
 return message;
});
document.querySelector('#qsoBox').parentElement.addEventListener('toggle',event=>{
 if(event.target.open&&token)adminAction(async()=>{
  if(!el('qstation').value)await getDefaults();
  await refreshLogStatus();await listLogs();
 });
});
setInterval(async()=>{
 if(!token||adminBusy||!el('qsoBox').parentElement.open)return;
 adminBusy=true;
 try{await refreshLogStatus();}
 catch{el('qactiveStatus').textContent=activeLog?'OPEN · '+activeLog+' · Status needs refresh':'Log status unavailable';}
 finally{adminBusy=false;}
},5000);
addEventListener('pagehide',()=>{
 if(token)fetch('/release',{method:'POST',headers:{'X-CW-Client':'1','X-CW-Session':token},keepalive:true}).catch(()=>{});
 disconnect('Session closed');
});
</script>
</html>)HTML";
