// ============================================================================
// net_web.ino — web page on the CYD (WiFi mode): http://cydmorse.local
// Runs inside loop() (same thread as LVGL and the SD card), so handlers may
// call the original sketch functions directly.
// ============================================================================
#include <WebServer.h>

static WebServer web(80);
static bool webStarted = false;
static TaskHandle_t webLoopTask = NULL;
static String *webCapture = NULL;

// Live text (sent + decoded) for the page's monitor
#define MON_SIZE 1024
static char monBuf[MON_SIZE];
static volatile uint32_t monSeq = 0;  // total chars ever written

String jsonEsc(const String &s) {
  String o;
  o.reserve(s.length() + 8);
  for (size_t i = 0; i < s.length(); i++) {
    char c = s[i];
    if (c == '"' || c == '\\') {
      o += '\\';
      o += c;
    } else if (c == '\n') o += "\\n";
    else if ((uint8_t)c < 0x20) o += ' ';
    else o += c;
  }
  return o;
}

void webCaptureAppend(const String &s) {
  if (webCapture && xTaskGetCurrentTaskHandle() == webLoopTask) *webCapture += s;
}

void webMonitorAppend(char c) {
  monBuf[monSeq % MON_SIZE] = c;
  monSeq++;
}

// implemented in net_dx.ino / net_solar.ino
String dxJson();
void dxSetCwOnly(bool cw);
String solarJson();

static const char WEB_PAGE[] PROGMEM = R"HTML(<!DOCTYPE html><html><head><meta charset="utf-8">
<meta name="viewport" content="width=device-width,initial-scale=1"><title>CYD CW Keyer</title>
<style>
body{font-family:system-ui,sans-serif;background:#0b0f1a;color:#e6e6e6;margin:0;padding:10px;max-width:760px;margin:auto}
h1{font-size:20px;color:#ffd700;margin:6px 0}h2{font-size:15px;color:#9ad0ff;margin:0 0 8px}
.card{background:#151b2e;border-radius:10px;padding:12px;margin:10px 0}
input,textarea,select{background:#0b0f1a;color:#fff;border:1px solid #345;border-radius:6px;padding:7px;font-size:15px;box-sizing:border-box}
button{background:#2d4a7a;color:#fff;border:0;border-radius:6px;padding:8px 12px;font-size:14px;margin:2px;cursor:pointer}
button.red{background:#8a1f1f}button.grn{background:#1f6f3f}
.row{display:flex;gap:6px;flex-wrap:wrap;align-items:center}.grow{flex:1;min-width:120px}
#mon{font-family:monospace;font-size:16px;white-space:pre-wrap;word-break:break-all;background:#000;color:#0ff;padding:8px;border-radius:6px;min-height:60px;max-height:140px;overflow:auto}
#con{font-family:monospace;font-size:12px;white-space:pre-wrap;background:#000;color:#9f9;padding:8px;border-radius:6px;max-height:200px;overflow:auto}
table{border-collapse:collapse;width:100%;font-size:13px}td,th{padding:3px 5px;border-bottom:1px solid #223;text-align:left}
.g{color:#0f6}.f{color:#fd0}.p{color:#f55}small{color:#889}
.mem input{width:100%}
</style></head><body>
<h1>&#128225; CYD CW Keyer</h1><div id="st" class="card">Loading...</div>
<div class="card"><h2>Send</h2><div class="row"><input id="tx" class="grow" placeholder="Text to send as CW" onkeydown="if(event.key=='Enter')send()">
<button class="grn" onclick="send()">Send</button><button class="red" onclick="post('/api/stop')">STOP</button></div>
<div class="row" style="margin-top:6px">WPM <button onclick="wpmAdj(-1)">-</button><b id="wpm">-</b><button onclick="wpmAdj(1)">+</button>
<span id="mm"></span></div><h2 style="margin-top:10px">Live</h2><div id="mon"></div></div>
<div class="card"><h2>Console (K3NG commands, e.g. \I \S25 \P)</h2><div class="row"><input id="cmd" class="grow" placeholder="\?" onkeydown="if(event.key=='Enter')cmd()">
<button onclick="cmd()">Run</button></div><div id="con"></div></div>
<div class="card"><h2>DX spots</h2><div class="row"><small id="dxs" class="grow"></small><label><input type="checkbox" id="dxcw" onchange="post('/api/dxcw','cw='+(this.checked?1:0))"> CW only</label></div>
<table id="dx"></table></div>
<div class="card"><h2>Solar &amp; bands</h2><div id="sol"><small>Loading...</small></div></div>
<div class="card"><h2>Memories</h2><div id="mem"></div></div>
<div class="card"><h2>Files</h2><div class="row"><button onclick="location='/dl?f=/qsolog.adi'">Download QSO log (ADIF)</button><button onclick="files()">List SD files</button></div><div id="fl"></div></div>
<div class="card"><h2>Station &amp; WiFi</h2>
<div class="row">Call <input id="call" size="9"> UTC offset (min) <input id="tz" size="5"><button onclick="synct()">Set clock from this device</button></div>
<div class="row" style="margin-top:6px">WiFi <input id="ssid" placeholder="network"> <input id="pass" type="password" placeholder="password (blank=keep)"></div>
<div class="row" style="margin-top:6px">DX cluster <input id="dxh" class="grow" placeholder="host:port"></div>
<div class="row" style="margin-top:8px"><button class="grn" onclick="saveSet()">Save</button><button class="red" onclick="if(confirm('Switch to Bluetooth? The keyer restarts and this page stops working.'))post('/api/radio')">Switch to Bluetooth</button></div></div>
<script>
const $=id=>document.getElementById(id);let seq=0,cur={};
async function post(u,b){const r=await fetch(u,{method:'POST',headers:{'Content-Type':'application/x-www-form-urlencoded'},body:b||''});return r.text()}
const enc=encodeURIComponent;
function send(){const t=$('tx').value;if(!t)return;post('/api/send','t='+enc(t));$('tx').value=''}
function wpmAdj(d){if(cur.wpm)cmdRun('\\S'+(cur.wpm+d))}
async function cmdRun(c){const o=await post('/api/cmd','c='+enc(c));$('con').textContent=('> '+c+'\n'+o+'\n'+$('con').textContent).slice(0,4000)}
function cmd(){const c=$('cmd').value;if(c)cmdRun(c);$('cmd').value=''}
function cls(c){return c=='Good'?'g':c=='Fair'?'f':'p'}
async function status(){try{const s=await (await fetch('/api/status')).json();cur=s;$('wpm').textContent=s.wpm;
$('mm').textContent=`  ${s.mode} · ${s.freq} Hz · vol ${s.vol} · TX ${s.tx?'on':'off'}`;
$('st').innerHTML=`<b>${s.call||'(no call)'}</b> · ${s.fw} · ${s.utc||'clock not set'} · WiFi ${s.ssid||'-'} ${s.ip} (${s.rssi} dBm) · ${s.ntp} · heap ${s.heap}`;
if(!$('call').dataset.l){$('call').value=s.call;$('tz').value=s.tz;$('ssid').value=s.ssid;$('dxh').value=s.dx;$('call').dataset.l=1}}catch(e){$('st').textContent='Offline'}}
async function mon(){try{const m=await (await fetch('/api/mon?s='+seq)).json();if(m.t){const e=$('mon');e.textContent=(e.textContent+m.t).slice(-1500);e.scrollTop=1e9}seq=m.s}catch(e){}}
async function dx(){try{const d=await (await fetch('/api/dx')).json();$('dxs').textContent=d.status;$('dxcw').checked=d.cw;
$('dx').innerHTML='<tr><th>UTC</th><th>kHz</th><th>Call</th><th>Band</th><th>Info</th></tr>'+d.spots.map(s=>`<tr><td>${s.t}</td><td>${s.f}</td><td><b>${s.c}</b></td><td>${s.b}</td><td><small>${s.m}</small></td></tr>`).join('')}catch(e){}}
async function sol(){try{const d=await (await fetch('/api/solar')).json();if(!d.valid){$('sol').innerHTML='<small>'+d.status+'</small>';return}
const n=['80-40m','30-20m','17-15m','12-10m'];$('sol').innerHTML=`SFI <b>${d.sfi}</b> · SSN <b>${d.ssn}</b> · A <b>${d.a}</b> · K <b>${d.k}</b> · X-ray <b>${d.xray}</b><br>Geomag ${d.geomag} · Noise ${d.noise}<table><tr><th>Band</th><th>Day</th><th>Night</th></tr>`+
d.bands.map((b,i)=>`<tr><td>${n[i]}</td><td class="${cls(b[0])}">${b[0]}</td><td class="${cls(b[1])}">${b[1]}</td></tr>`).join('')+`</table><small>${d.updated}</small>`}catch(e){}}
async function mem(){const d=await (await fetch('/api/mem')).json();const pn=['CQ','NAME','ANT/RIG','QTH','RST','TEST'];let h='<table class="mem">';
d.msg.forEach((m,i)=>h+=`<tr><td>${pn[i]}</td><td><input value="${m.replace(/"/g,'&quot;')}" onchange="post('/api/mem','k=${i}&t='+enc(this.value))"></td><td><button onclick="post('/api/send','t='+enc(this.parentNode.previousSibling.firstChild.value))">&#9654;</button></td></tr>`);
d.mem.forEach((m,i)=>{const k=String.fromCharCode(65+i);h+=`<tr><td>${k}</td><td><input value="${m.replace(/"/g,'&quot;')}" placeholder="memory ${k}" onchange="post('/api/mem','k=${k}&t='+enc(this.value))"></td><td><button onclick="cmdRun('\\\\M${k}')">&#9654;</button></td></tr>`});
$('mem').innerHTML=h+'</table><small>Changes save when you leave a box.</small>'}
async function files(){const d=await (await fetch('/api/files')).json();$('fl').innerHTML=d.map(f=>`<div><a style="color:#9ad0ff" href="/dl?f=${enc(f.n)}">${f.n}</a> <small>${f.s} bytes</small></div>`).join('')||'<small>No files</small>'}
function synct(){post('/api/time','utc='+Math.floor(Date.now()/1000)).then(()=>alert('Clock set'))}
function saveSet(){post('/api/settings',`call=${enc($('call').value)}&tz=${enc($('tz').value)}&ssid=${enc($('ssid').value)}&pass=${enc($('pass').value)}&dx=${enc($('dxh').value)}`).then(t=>{$('pass').value='';alert(t)})}
status();mem();dx();sol();setInterval(status,3000);setInterval(mon,700);setInterval(dx,10000);setInterval(sol,60000);
</script></body></html>)HTML";

static void webJson(const String &j) { web.send(200, "application/json", j); }

static void hRoot() { web.send_P(200, "text/html", WEB_PAGE); }

static void hStatus() {
  LOCK();
  int w = wpm, f = audioTone, v = volumeLevel;
  bool tx = txEnabled;
  UNLOCK();
  String utc;
  if (toolsClockValid()) {
    time_t u = toolsUtcNow();
    struct tm t;
    gmtime_r(&u, &t);
    char b[24];
    snprintf(b, sizeof(b), "%04d-%02d-%02d %02d:%02d:%02dZ", t.tm_year + 1900, t.tm_mon + 1, t.tm_mday, t.tm_hour,
             t.tm_min, t.tm_sec);
    utc = b;
  }
  String j = "{\"fw\":\"" + VERSION + "\",\"wpm\":" + String(w) + ",\"freq\":" + String(f) + ",\"vol\":" + String(volumeUiLevel(v)) +
             ",\"tx\":" + (tx ? "true" : "false") + ",\"mode\":\"" + getModeName() + "\",\"call\":\"" + jsonEsc(stationCall) +
             "\",\"tz\":" + String(tzOffsetMin) + ",\"utc\":\"" + utc + "\",\"dx\":\"" + jsonEsc(netGetDx()) +
             "\",\"heap\":" + String(ESP.getFreeHeap()) + "," + netStatusJson() + "}";
  webJson(j);
}

static void hSend() {
  String t = web.arg("t");
  t.toUpperCase();
  if (t.length() > 500) t = t.substring(0, 500);
  if (t.length()) addToBuffer(t + " ");
  web.send(200, "text/plain", "OK");
}

static void hStop() {
  onStop(NULL);
  web.send(200, "text/plain", "OK");
}

static void hCmd() {
  String c = web.arg("c");
  String out;
  webCapture = &out;
  if (c.startsWith("\\")) processBleCommand(c);
  else {
    String t = c;
    t.toUpperCase();
    addToBuffer(t + " ");
    out = "Sending: " + t;
  }
  webCapture = NULL;
  web.send(200, "text/plain", out.length() ? out : "OK");
}

static void hMon() {
  uint32_t since = web.arg("s").toInt();
  uint32_t now = monSeq;
  if (since > now || now - since > MON_SIZE - 1) since = now > (MON_SIZE - 1) ? now - (MON_SIZE - 1) : 0;
  String t;
  for (uint32_t i = since; i < now; i++) t += monBuf[i % MON_SIZE];
  webJson("{\"s\":" + String(now) + ",\"t\":\"" + jsonEsc(t) + "\"}");
}

static String *presetPtr(int i) {
  String *p[] = { &cqMessage, &nameMessage, &antRigMessage, &qthMessage, &rstMessage, &testMessage };
  return (i >= 0 && i < 6) ? p[i] : NULL;
}

static void hMemGet() {
  String j = "{\"msg\":[";
  for (int i = 0; i < 6; i++) j += (i ? ",\"" : "\"") + jsonEsc(*presetPtr(i)) + "\"";
  j += "],\"mem\":[";
  for (int i = 0; i < NUM_MEM; i++) j += (i ? ",\"" : "\"") + jsonEsc(k3ngMem[i]) + "\"";
  webJson(j + "]}");
}

static void hMemSet() {
  String k = web.arg("k"), t = web.arg("t");
  t.toUpperCase();
  if (t.length() > 120) t = t.substring(0, 120);
  if (k.length() == 1 && k[0] >= 'A' && k[0] <= 'Z') {
    k3ngMem[k[0] - 'A'] = t;
    saveMemory(k[0] - 'A');
  } else if (k.length() == 1 && k[0] >= '0' && k[0] <= '5') {
    int i = k[0] - '0';
    *presetPtr(i) = t;
    preferences.begin("cyd-morse", false);
    preferences.putString(("msg" + String(i)).c_str(), t);
    preferences.end();
  } else {
    web.send(400, "text/plain", "bad slot");
    return;
  }
  web.send(200, "text/plain", "OK");
}

static void hFiles() {
  String j = "[";
  if (sdAvailable) {
    File root = SD.open("/");
    int n = 0;
    for (File f = root.openNextFile(); f && n < 60; f = root.openNextFile(), n++) {
      if (!f.isDirectory()) {
        if (j.length() > 1) j += ",";
        String name = f.name();
        if (!name.startsWith("/")) name = "/" + name;
        j += "{\"n\":\"" + jsonEsc(name) + "\",\"s\":" + String((uint32_t)f.size()) + "}";
      }
      f.close();
    }
    root.close();
  }
  webJson(j + "]");
}

static void hDownload() {
  String f = web.arg("f");
  if (!sdAvailable || !f.startsWith("/") || f.indexOf("..") >= 0) {
    web.send(404, "text/plain", "Not found");
    return;
  }
  File file = SD.open(f, FILE_READ);
  if (!file) {
    web.send(404, "text/plain", "Not found (no QSOs logged yet?)");
    return;
  }
  String name = f.substring(f.lastIndexOf('/') + 1);
  web.sendHeader("Content-Disposition", "attachment; filename=\"" + name + "\"");
  web.streamFile(file, "application/octet-stream");
  file.close();
}

static void hTime() {
  time_t utc = (time_t)web.arg("utc").toInt();
  if (utc < 1700000000) {
    web.send(400, "text/plain", "bad time");
    return;
  }
  toolsSetClockFromUtc(utc, "browser");
  web.send(200, "text/plain", "OK");
}

static void hSettings() {
  String call = web.arg("call");
  call.trim();
  call.toUpperCase();
  stationCall = call;
  if (web.hasArg("tz") && web.arg("tz").length()) {
    time_t utc = toolsUtcNow();
    tzOffsetMin = constrain((int)web.arg("tz").toInt(), -12 * 60, 14 * 60);
    if (utc) toolsSetClockFromUtc(utc, "offset");
  }
  toolsSaveStation();
  String ssid = web.arg("ssid"), pass = web.arg("pass"), dx = web.arg("dx");
  ssid.trim();
  dx.trim();
  bool wifiChange = (ssid.length() && ssid != netGetSsid()) || pass.length();
  netSetFromWeb(ssid, pass, dx);
  web.send(200, "text/plain", wifiChange ? "Saved. Reconnecting WiFi - this page may drop; find the keyer's new address on its Tools tab." : "Saved.");
}

static void hRadio() {
  web.send(200, "text/plain", "Switching to Bluetooth, restarting...");
  delay(300);
  radioModeSwitch(RADIO_BT);
}

static void hDxCw() {
  dxSetCwOnly(web.arg("cw") == "1");
  web.send(200, "text/plain", "OK");
}

void webLoop() {
  if (!webStarted) {
    if (millis() < 3000) return;
    webLoopTask = xTaskGetCurrentTaskHandle();
    web.on("/", HTTP_GET, hRoot);
    web.on("/api/status", HTTP_GET, hStatus);
    web.on("/api/send", HTTP_POST, hSend);
    web.on("/api/stop", HTTP_POST, hStop);
    web.on("/api/cmd", HTTP_POST, hCmd);
    web.on("/api/mon", HTTP_GET, hMon);
    web.on("/api/mem", HTTP_GET, hMemGet);
    web.on("/api/mem", HTTP_POST, hMemSet);
    web.on("/api/files", HTTP_GET, hFiles);
    web.on("/dl", HTTP_GET, hDownload);
    web.on("/api/time", HTTP_POST, hTime);
    web.on("/api/settings", HTTP_POST, hSettings);
    web.on("/api/radio", HTTP_POST, hRadio);
    web.on("/api/dx", HTTP_GET, []() {
      dxEnable();
      webJson(dxJson());
    });
    web.on("/api/dxcw", HTTP_POST, hDxCw);
    web.on("/api/solar", HTTP_GET, []() { webJson(solarJson()); });
    web.onNotFound([]() { web.send(404, "text/plain", "Not found"); });
    web.begin();
    webStarted = true;
    Serial.println("Web: server started on port 80");
    return;
  }
  web.handleClient();
}
