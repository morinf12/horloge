#include "webui.h"
#include "config.h"
#include "display.h"
#include "menu.h"
#include "font_data.h"
#include "battery.h"
#include "weather.h"
#include "mqtt.h"
#include "fwupdate.h"
#include <esp_heap_caps.h>
#include <WiFi.h>
#include <ESPmDNS.h>
#include <WebServer.h>
#include <DNSServer.h>
#include <Preferences.h>
#include "prefs_cache.h"
#include <Update.h>
#include <sys/time.h>

static WebServer s_server(80);
static DNSServer s_dns;
static Preferences s_prefs;
static bool s_apMode = true;       // true while AP/captive-portal active

// ---------------- Embedded UI -------------------------------------------------
static const char INDEX_HTML[] PROGMEM = R"HTML(
<!doctype html>
<html lang="fr">
<head>
<meta charset="utf-8">
<meta name="viewport" content="width=device-width,initial-scale=1">
<title id="pt" data-suffix="">Horloge</title>
<style>
  :root { color-scheme: dark; --clock-font: '7seg'; }
  @font-face { font-family:'7seg';   src:url('/font.ttf')        format('truetype'); }
  @font-face { font-family:'7seg-i'; src:url('/font-italic.ttf') format('truetype'); }
  * { box-sizing: border-box; }
  body { margin:0; font-family: system-ui, -apple-system, Segoe UI, Roboto, sans-serif;
         background:#0e1726; color:#e6edf3; }
  header { background:#1f6feb; padding:14px 18px; font-size:20px; font-weight:600;
           letter-spacing:.5px; }
  main { max-width: 520px; margin: 0 auto; padding: 16px; }
  .card { background:#161f33; border:1px solid #243049; border-radius:10px;
          padding:16px; margin-bottom:14px; }
  h2 { margin:0 0 12px 0; font-size:16px; color:#9fb3d1; font-weight:600;
       text-transform:uppercase; letter-spacing:1px; }
  button { padding:10px; border-radius:8px; border:1px solid #2c3a5a;
           background:#0e1726; color:#e6edf3; font-size:15px; cursor:pointer;
           width:100%; }
  button.primary { background:#1f6feb; border-color:#1f6feb; color:white; }
  .time { text-align:center; padding:12px 0; display:flex; justify-content:center; align-items:baseline; gap:0; }
  .time .d { font-family:var(--clock-font),'7seg',monospace; font-size:64px; display:inline-block;
             width:0.75em; text-align:right; position:relative; color:transparent;
             --fg:#7ee787; --dim:rgba(126,231,135,0.15); }
  .time .d::before { content:'8'; position:absolute; top:0; right:0;
             color:var(--dim); pointer-events:none; }
  .time .d::after { content:attr(data-v); position:absolute; top:0; right:0;
             color:var(--fg); }
  .time .colon { font-family:var(--clock-font),'7seg',monospace; font-size:64px; color:#7ee787; width:0.35em;
             text-align:center; display:inline-block; }
  .row { display:flex; align-items:center; gap:10px; margin:8px 0; }
  .row label { width:120px; color:#9fb3d1; flex-shrink:0; }
  .row input { flex:1; padding:8px; border-radius:6px;
        border:1px solid #2c3a5a; background:#0e1726; color:#e6edf3; font-size:15px; }
  a { color:#7ee787; }
  footer { font-size:12px; color:#7280a0; text-align:center; padding:12px; }
</style>
</head>
<body>
<header><span id="hn">Horloge</span> <a href="/debug" style="float:right;color:white;font-size:14px;opacity:0.7;text-decoration:none">Debug</a></header>
<main>

  <section class="card">
    <h2>Heure</h2>
    <div class="time" id="clock">
      <span class="d" id="d0" data-v="-">8</span><span class="d" id="d1" data-v="-">8</span><span class="colon">:</span><span class="d" id="d2" data-v="-">8</span><span class="d" id="d3" data-v="-">8</span><span class="colon">:</span><span class="d" id="d4" data-v="-">8</span><span class="d" id="d5" data-v="-">8</span>
    </div>
    <button class="primary" onclick="syncTime()">Synchroniser depuis le navigateur</button>
  </section>

  <section class="card">
    <h2>Couleurs d'affichage</h2>
    <div class="row">
      <label>Jour depuis</label>
      <input id="dayT" type="time" value="08:00">
    </div>
    <div class="row">
      <label>Couleur jour</label>
      <input id="dayC" type="color" value="#ff0000">
    </div>
    <div class="row">
      <label>Luminosit&#233; jour</label>
      <input id="dayBL" type="range" min="1" max="100" value="100"> <span id="dayBLv">100</span>%
    </div>
    <div class="row">
      <label>Nuit depuis</label>
      <input id="nightT" type="time" value="22:00">
    </div>
    <div class="row">
      <label>Couleur nuit</label>
      <input id="nightC" type="color" value="#0000ff">
    </div>
    <div class="row">
      <label>Luminosit&#233; nuit</label>
      <input id="nightBL" type="range" min="1" max="100" value="20"> <span id="nightBLv">20</span>%
    </div>
    <button class="primary" onclick="saveSchedule()">Enregistrer</button>
  </section>

  <section class="card">
    <h2>Affichage</h2>
    <div class="row">
      <label>Ic&#244;nes soleil/lune</label>
      <input id="icons" type="checkbox">
    </div>
    <div class="row">
      <label>Arc-en-ciel</label>
      <input id="rainbow" type="checkbox">
    </div>
    <div class="row">
      <label>Vitesse arc-en-ciel <span id="rbSpdV">1</span></label>
      <input id="rbSpd" type="range" min="1" max="32" step="1" value="1">
    </div>
    <div class="row">
      <label>Mode &#233;co (CPU 80MHz, WiFi PS)</label>
      <input id="eco" type="checkbox">
    </div>
    <div class="row">
      <label>Intensit&#233; dim <span id="dimLvlV">25</span>%</label>
      <input id="dimLvl" type="range" min="1" max="100" step="1" value="25">
    </div>
    <div class="row">
      <label>Rotation 180&#176;</label>
      <input id="rot180" type="checkbox">
    </div>
    <div class="row">
      <label>Italique</label>
      <input id="italic" type="checkbox">
    </div>
    <div class="row">
      <label>Secondes</label>
      <input id="showSec" type="checkbox">
    </div>
    <div class="row">
      <label>M&#233;t&#233;o</label>
      <input id="showWx" type="checkbox">
    </div>
    <div class="row">
      <label>Batterie</label>
      <input id="showBat" type="checkbox">
    </div>
    <div class="row">
      <label>Format 12h</label>
      <input id="h12" type="checkbox">
    </div>
    <div class="row">
      <label>Menu via A seul</label>
      <input id="menuA" type="checkbox">
    </div>
    <button class="primary" onclick="saveDisplay()">Enregistrer</button>
  </section>

  <section class="card">
    <h2>M&#233;t&#233;o</h2>
    <p style="font-size:13px;color:#9fb3d1;margin:4px 0 8px">Priorit&#233;&nbsp;: sonde ESPHome (si l&#39;URL est remplie), sinon OpenWeather.</p>
    <div class="row">
      <label>URL sonde ESPHome</label>
      <input id="espUrl" type="text" placeholder="http://10.0.1.40/sensor/t" autocomplete="off">
    </div>
    <div class="row">
      <label>Cl&#233; API OpenWeather</label>
      <input id="wKey" type="text" placeholder="votre cl&#233; API" autocomplete="off">
    </div>
    <div class="row">
      <label>Ville</label>
      <input id="wCity" type="text" placeholder="Montreal,CA" autocomplete="off">
    </div>
    <div id="wStatus" style="font-size:13px;color:#9fb3d1;margin:8px 0"></div>
    <button class="primary" onclick="saveWeather()">Enregistrer</button>
  </section>

  <section class="card">
    <h2>MQTT (mode jour/nuit)</h2>
    <div class="row">
      <label>Activer</label>
      <input id="mqEn" type="checkbox">
    </div>
    <div class="row">
      <label>H&#244;te</label>
      <input id="mqHost" type="text" placeholder="192.168.1.10" autocomplete="off">
    </div>
    <div class="row">
      <label>Port</label>
      <input id="mqPort" type="number" min="1" max="65535" value="1883">
    </div>
    <div class="row">
      <label>Utilisateur</label>
      <input id="mqUser" type="text" autocomplete="off">
    </div>
    <div class="row">
      <label>Mot de passe</label>
      <input id="mqPass" type="password" autocomplete="off">
    </div>
    <div class="row">
      <label>Client ID</label>
      <input id="mqCid" type="text" placeholder="horloge-xxxx" autocomplete="off">
    </div>
    <div class="row">
      <label>Topic commande</label>
      <input id="mqCmd" type="text" placeholder="horloge/mode/set" autocomplete="off">
    </div>
    <div class="row">
      <label>Topic &#233;tat</label>
      <input id="mqState" type="text" placeholder="horloge/mode" autocomplete="off">
    </div>
    <div class="row">
      <label>D&#233;couverte HA</label>
      <input id="mqDisc" type="checkbox">
    </div>
    <div class="row">
      <label>Pr&#233;fixe d&#233;couverte</label>
      <input id="mqDpfx" type="text" placeholder="homeassistant" autocomplete="off">
    </div>
    <div id="mqStatus" style="font-size:13px;color:#9fb3d1;margin:8px 0"></div>
    <button class="primary" onclick="saveMqtt()">Enregistrer</button>
    <div style="font-size:12px;color:#7280a0;margin-top:8px">
      Payload&nbsp;: <code>day</code> / <code>night</code> / <code>auto</code>
      (aussi <code>ON</code>/<code>OFF</code>, <code>0</code>/<code>1</code>).<br>
      D&#233;couverte&nbsp;: cr&#233;e dans Home Assistant un select
      <i>Mode</i> et un binary_sensor <i>Mode nuit</i>.
    </div>
  </section>

  <footer>
    <div style="margin-bottom:8px;color:#9fb3d1;font-size:13px" id="fwver"></div>
    <a href="/wifi">Configuration Wi-Fi</a> &nbsp;|&nbsp;
    <a href="/update">Mise &#224; jour firmware (OTA)</a>
  </footer>
</main>

<script>
function updateClock() {
  const now = new Date();
  const h = now.getHours(), m = now.getMinutes(), s = now.getSeconds();
  document.getElementById('d0').dataset.v = h >= 10 ? String(Math.floor(h/10)) : '';
  document.getElementById('d0').style.visibility = h >= 10 ? 'visible' : 'hidden';
  document.getElementById('d1').dataset.v = String(h % 10);
  document.getElementById('d2').dataset.v = String(Math.floor(m/10));
  document.getElementById('d3').dataset.v = String(m % 10);
  document.getElementById('d4').dataset.v = String(Math.floor(s/10));
  document.getElementById('d5').dataset.v = String(s % 10);
  updateClockColor();
}
var _dayMin=480, _nightMin=1320, _dayCol='#ff0000', _nightCol='#0000ff';
function isNight() {
  const now = new Date();
  const cur = now.getHours()*60 + now.getMinutes();
  if (_nightMin > _dayMin) return (cur >= _nightMin || cur < _dayMin);
  else return (cur >= _nightMin && cur < _dayMin);
}
function updateClockColor() {
  const col = isNight() ? _nightCol : _dayCol;
  const dimCol = col + '26';
  document.querySelectorAll('.time .d').forEach(el => {
    el.style.setProperty('--fg', col);
    el.style.setProperty('--dim', dimCol);
  });
  document.querySelectorAll('.time .colon').forEach(el => { el.style.color = col; });
}
updateClock();
setInterval(updateClock, 1000);

function syncTime() {
  const epoch = Math.floor(Date.now()/1000);
  const tz = -new Date().getTimezoneOffset();
  fetch('/api/time?epoch='+epoch+'&tz='+tz).then(()=>{
    alert('Heure synchronis\u00e9e\u00a0!');
  });
}
function rgb565to24(v) {
  let r = ((v >> 11) & 0x1F) << 3; r |= r >> 5;
  let g = ((v >> 5) & 0x3F) << 2; g |= g >> 6;
  let b = (v & 0x1F) << 3; b |= b >> 5;
  return '#' + [r,g,b].map(x=>x.toString(16).padStart(2,'0')).join('');
}
function hex24to565(h) {
  const r = parseInt(h.slice(1,3),16);
  const g = parseInt(h.slice(3,5),16);
  const b = parseInt(h.slice(5,7),16);
  return ((r >> 3) << 11) | ((g >> 2) << 5) | (b >> 3);
}
function minToTime(m) {
  return String(Math.floor(m/60)).padStart(2,'0')+':'+String(m%60).padStart(2,'0');
}
function timeToMin(t) {
  const p=t.split(':'); return parseInt(p[0])*60+parseInt(p[1]);
}
function saveSchedule() {
  const d = timeToMin(document.getElementById('dayT').value);
  const n = timeToMin(document.getElementById('nightT').value);
  const dc = hex24to565(document.getElementById('dayC').value);
  const nc = hex24to565(document.getElementById('nightC').value);
  const dbl = document.getElementById('dayBL').value;
  const nbl = document.getElementById('nightBL').value;
  fetch('/api/schedule?day='+d+'&night='+n+'&dayc='+dc+'&nightc='+nc+'&daybl='+dbl+'&nightbl='+nbl).then(()=>{
    _dayMin = d; _nightMin = n;
    _dayCol = document.getElementById('dayC').value;
    _nightCol = document.getElementById('nightC').value;
    updateClockColor();
    alert('Enregistr\u00e9\u00a0!');
  });
}
function loadSchedule() {
  fetch('/api/schedule').then(r=>r.json()).then(s=>{
    document.getElementById('dayT').value = minToTime(s.day);
    document.getElementById('nightT').value = minToTime(s.night);
    document.getElementById('dayC').value = rgb565to24(s.dayc);
    document.getElementById('nightC').value = rgb565to24(s.nightc);
    document.getElementById('dayBL').value = s.daybl;
    document.getElementById('dayBLv').textContent = s.daybl;
    document.getElementById('nightBL').value = s.nightbl;
    document.getElementById('nightBLv').textContent = s.nightbl;
    _dayMin = s.day; _nightMin = s.night;
    _dayCol = rgb565to24(s.dayc); _nightCol = rgb565to24(s.nightc);
    updateClockColor();
  }).catch(()=>{});
}
document.getElementById('dayBL').oninput = function(){ document.getElementById('dayBLv').textContent=this.value; };
document.getElementById('nightBL').oninput = function(){ document.getElementById('nightBLv').textContent=this.value; };
loadSchedule();

// Display options
function loadDisplay() {
  fetch('/api/display').then(r=>r.json()).then(d=>{
    document.getElementById('icons').checked = d.icons;
    document.getElementById('rainbow').checked = d.rainbow;
    document.getElementById('rbSpd').value = d.rb_spd;
    document.getElementById('rbSpdV').textContent = d.rb_spd;
    document.getElementById('eco').checked = d.eco;
    document.getElementById('dimLvl').value = d.dim_lvl;
    document.getElementById('dimLvlV').textContent = d.dim_lvl;
    document.getElementById('rot180').checked = d.rot180;
    document.getElementById('italic').checked = d.italic;
    document.getElementById('showSec').checked = d.showSec;
    document.getElementById('showWx').checked = d.showWx;
    document.getElementById('showBat').checked = d.showBat;
    document.getElementById('h12').checked = d.h12;
    document.getElementById('menuA').checked = d.menuA;
    document.documentElement.style.setProperty('--clock-font', d.italic ? "'7seg-i'" : "'7seg'");
  }).catch(()=>{});
}
function saveDisplay() {
  const icons = document.getElementById('icons').checked ? 1 : 0;
  const rainbow = document.getElementById('rainbow').checked ? 1 : 0;
  const rbSpd = document.getElementById('rbSpd').value;
  const eco = document.getElementById('eco').checked ? 1 : 0;
  const dimLvl = document.getElementById('dimLvl').value;
  const rot180 = document.getElementById('rot180').checked ? 1 : 0;
  const italic = document.getElementById('italic').checked ? 1 : 0;
  const showSec = document.getElementById('showSec').checked ? 1 : 0;
  const showWx = document.getElementById('showWx').checked ? 1 : 0;
  const showBat = document.getElementById('showBat').checked ? 1 : 0;
  const h12 = document.getElementById('h12').checked ? 1 : 0;
  const menuA = document.getElementById('menuA').checked ? 1 : 0;
  fetch('/api/display?icons='+icons+'&rainbow='+rainbow+'&eco='+eco+'&dim_lvl='+dimLvl+'&rot180='+rot180+'&italic='+italic+'&showSec='+showSec+'&showWx='+showWx+'&rb_spd='+rbSpd+'&h12='+h12+'&showBat='+showBat+'&menuA='+menuA).then(()=>{
    document.documentElement.style.setProperty('--clock-font', italic ? "'7seg-i'" : "'7seg'");
    alert('Enregistr\u00e9\u00a0!');
  });
}
document.getElementById('dimLvl').oninput = function(){ document.getElementById('dimLvlV').textContent=this.value; };
document.getElementById('rbSpd').oninput = function(){ document.getElementById('rbSpdV').textContent=this.value; };
loadDisplay();

// Weather config
function loadWeather() {
  fetch('/api/weather').then(r=>r.json()).then(d=>{
    document.getElementById('wKey').value = d.key||'';
    document.getElementById('wCity').value = d.city||'';
    document.getElementById('espUrl').value = d.espUrl||'';
    var src = 'Source: ' + (['OpenWeather','Sonde ESPHome'][d.src] || 'OpenWeather');
    if (d.temp !== null) {
      document.getElementById('wStatus').textContent = src + ' - Temp: ' + d.temp.toFixed(1) + '\u00b0C - ' + (d.desc||'');
    } else {
      document.getElementById('wStatus').textContent = src + ' - pas de lecture (code ' + d.code + ')';
    }
  }).catch(()=>{});
}
function saveWeather() {
  const key = document.getElementById('wKey').value.trim();
  const city = document.getElementById('wCity').value.trim();
  const fd = new URLSearchParams();
  fd.append('key', key);
  fd.append('city', city);
  fd.append('espUrl', document.getElementById('espUrl').value.trim());
  fetch('/api/weather', { method:'POST', body: fd }).then(()=>{
    alert('Enregistr\u00e9\u00a0!');
    loadWeather();
  });
}
loadWeather();

// MQTT config
var _mqLoaded = false;
function applyMqttStatus(d) {
  var st = d.connected ? '<span class="ok">connect\u00e9</span>' :
    (d.enabled ? ('<span class="err">d\u00e9connect\u00e9</span> '+(d.err||'')) : 'd\u00e9sactiv\u00e9');
  document.getElementById('mqStatus').innerHTML = 'Statut\u00a0: '+st;
}
function loadMqtt() {
  fetch('/api/mqtt').then(r=>r.json()).then(d=>{
    if (!_mqLoaded) {
      document.getElementById('mqEn').checked = !!d.enabled;
      document.getElementById('mqHost').value = d.host||'';
      document.getElementById('mqPort').value = d.port||1883;
      document.getElementById('mqUser').value = d.user||'';
      document.getElementById('mqPass').value = d.pass||'';
      document.getElementById('mqCid').value = d.cid||'';
      document.getElementById('mqCmd').value = d.cmd||'';
      document.getElementById('mqState').value = d.state||'';
      document.getElementById('mqDisc').checked = !!d.disc;
      document.getElementById('mqDpfx').value = d.dpfx||'';
      _mqLoaded = true;
    }
    applyMqttStatus(d);
  }).catch(()=>{});
}
function refreshMqttStatus() {
  fetch('/api/mqtt').then(r=>r.json()).then(applyMqttStatus).catch(()=>{});
}
function saveMqtt() {
  const fd = new URLSearchParams();
  fd.append('enabled', document.getElementById('mqEn').checked ? '1' : '0');
  fd.append('host',  document.getElementById('mqHost').value.trim());
  fd.append('port',  document.getElementById('mqPort').value || '1883');
  fd.append('user',  document.getElementById('mqUser').value);
  fd.append('pass',  document.getElementById('mqPass').value);
  fd.append('cid',   document.getElementById('mqCid').value.trim());
  fd.append('cmd',   document.getElementById('mqCmd').value.trim());
  fd.append('state', document.getElementById('mqState').value.trim());
  fd.append('disc',  document.getElementById('mqDisc').checked ? '1' : '0');
  fd.append('dpfx',  document.getElementById('mqDpfx').value.trim());
  fetch('/api/mqtt', { method:'POST', body: fd }).then(()=>{
    alert('Enregistr\u00e9\u00a0!');
    setTimeout(refreshMqttStatus, 1500);
  });
}
loadMqtt();
setInterval(refreshMqttStatus, 5000);

// Firmware version
fetch('/api/version').then(r=>r.json()).then(d=>{
  let txt = 'Firmware: ' + d.version;
  if (d.batt_v > 0) txt += ' | Batterie: ' + d.batt_pct + '% (' + d.batt_v.toFixed(2) + 'V)';
  if (d.rst) txt += ' | Reset: ' + d.rst + ' (#' + d.rst_n + ')';
  document.getElementById('fwver').textContent = txt;
}).catch(()=>{});

fetch('/api/wifi/hostname').then(r=>r.json()).then(d=>{
  if(!d.hostname) return;
  var e=document.getElementById('hn'); if(e) e.textContent=d.hostname;
  var t=document.getElementById('pt'); if(t) document.title=d.hostname+(t.dataset.suffix||'');
}).catch(()=>{});
</script>
</body>
</html>
)HTML";

// ---------------- Wi-Fi config page (captive portal) -------------------------
static const char WIFI_HTML[] PROGMEM = R"HTML(
<!doctype html>
<html lang="fr">
<head>
<meta charset="utf-8">
<meta name="viewport" content="width=device-width,initial-scale=1">
<title id="pt" data-suffix=" - Wi-Fi">Horloge - Wi-Fi</title>
<style>
  :root { color-scheme: dark; }
  body { margin:0; font-family: system-ui, sans-serif; background:#0e1726; color:#e6edf3; }
  header { background:#1f6feb; padding:14px 18px; font-size:20px; font-weight:600; }
  main { max-width: 520px; margin:0 auto; padding:16px; }
  .card { background:#161f33; border:1px solid #243049; border-radius:10px;
          padding:16px; margin-bottom:14px; }
  h2 { margin:0 0 12px 0; font-size:16px; color:#9fb3d1;
       text-transform:uppercase; letter-spacing:1px; }
  input, select, button { width:100%; padding:10px; border-radius:6px;
        border:1px solid #2c3a5a; background:#0e1726; color:#e6edf3;
        font-size:15px; box-sizing:border-box; margin:6px 0; }
  button { background:#1f6feb; border-color:#1f6feb; color:white;
           cursor:pointer; font-weight:600; }
  button.secondary { background:#3d2230; border-color:#6b2230; }
  ul { list-style:none; padding:0; margin:0; }
  li { padding:8px 10px; border-radius:6px; cursor:pointer;
       display:flex; justify-content:space-between; align-items:center;
       border:1px solid #243049; margin:4px 0; }
  li:hover { background:#1c2640; }
  li.lock::after { content:"\01F512"; }
  small { color:#9fb3d1; }
  a { color:#7ee787; }
  .ok  { color:#7ee787; }
  .err { color:#f08a8a; }
</style>
</head>
<body>
<header><span id="hn">Horloge</span> - Configuration Wi-Fi</header>
<main>

  <section class="card">
    <h2>Actuel</h2>
    <div id="cur"><small>chargement...</small></div>
  </section>

  <section class="card">
    <h2>R&#233;seaux disponibles</h2>
    <button onclick="scan()">Actualiser</button>
    <ul id="list"><li><small>recherche...</small></li></ul>
  </section>

  <section class="card">
    <h2>Connexion</h2>
    <input id="ssid"  type="text"     placeholder="SSID" autocomplete="off">
    <input id="pass"  type="password" placeholder="Mot de passe (vide si ouvert)">
    <button onclick="save()">Enregistrer et connecter</button>
    <div id="msg"></div>
  </section>

  <section class="card">
    <h2>Adresse IP</h2>
    <select id="ipmode" onchange="ipModeChanged()">
      <option value="dhcp">Automatique (DHCP)</option>
      <option value="static">Statique</option>
    </select>
    <div id="ipfields" style="display:none">
      <small>Adresse IP</small>
      <input id="ip_addr" type="text" placeholder="192.168.1.50" autocomplete="off" inputmode="decimal">
      <small>Passerelle</small>
      <input id="ip_gw"   type="text" placeholder="192.168.1.1" autocomplete="off" inputmode="decimal">
      <small>Masque de sous-r&#233;seau</small>
      <input id="ip_mask" type="text" placeholder="255.255.255.0" autocomplete="off" inputmode="decimal">
      <small>DNS primaire (vide = passerelle)</small>
      <input id="ip_dns1" type="text" placeholder="192.168.1.1" autocomplete="off" inputmode="decimal">
      <small>DNS secondaire (optionnel)</small>
      <input id="ip_dns2" type="text" placeholder="8.8.8.8" autocomplete="off" inputmode="decimal">
    </div>
    <button onclick="saveIp(true)">Enregistrer l'adresse IP</button>
    <div id="ipmsg"></div>
  </section>

  <section class="card">
    <h2>Nom d'h&#244;te</h2>
    <input id="hname" type="text" placeholder="horloge" maxlength="32" autocomplete="off">
    <button onclick="saveHostname()">Enregistrer le nom</button>
    <div id="hmsg"></div>
  </section>

  <section class="card">
    <h2>R&#233;initialisation</h2>
    <button class="secondary" onclick="reset()">Oublier le Wi-Fi et red&#233;marrer en AP</button>
  </section>

  <section class="card">
    <h2>Red&#233;marrage</h2>
    <button class="secondary" onclick="reboot()">Red&#233;marrer l'horloge</button>
    <div id="rmsg"></div>
  </section>

  <p><a href="/">&laquo; retour</a></p>
</main>

<script>
async function refresh() {
  try {
    const r = await fetch('/api/wifi/status');
    const s = await r.json();
    let html = `<div>Mode : <b>${s.mode}</b></div>`;
    if (s.mode === 'STA') {
      html += `<div>SSID\u00a0: <b>${s.ssid||''}</b></div>`;
      html += `<div>IP\u00a0: <b>${s.ip||''}</b> <small>(${s.ip_static?'statique':'DHCP'})</small></div>`;
      html += `<div>RSSI\u00a0: <b>${s.rssi} dBm</b></div>`;
    } else {
      html += `<div>AP SSID\u00a0: <b>${s.ap_ssid}</b></div>`;
      html += `<div>AP IP\u00a0: <b>${s.ap_ip}</b></div>`;
      if (s.saved_ssid) html += `<div>SSID STA enregistr\u00e9\u00a0: <b>${s.saved_ssid}</b></div>`;
    }
    document.getElementById('cur').innerHTML = html;
  } catch(e) {}
}

async function scan() {
  document.getElementById('list').innerHTML = '<li><small>recherche...</small></li>';
  try {
    const r = await fetch('/api/wifi/scan');
    const nets = await r.json();
    const ul = document.getElementById('list');
    ul.innerHTML = '';
    if (!nets.length) { ul.innerHTML = '<li><small>aucun r\u00e9seau trouv\u00e9</small></li>'; return; }
    nets.forEach(n => {
      const li = document.createElement('li');
      if (n.enc) li.classList.add('lock');
      li.innerHTML = `<span><b>${n.ssid||'(hidden)'}</b> <small>ch ${n.ch}</small></span>
                      <small>${n.rssi} dBm</small>`;
      li.onclick = () => {
        document.getElementById('ssid').value = n.ssid;
        document.getElementById('pass').focus();
      };
      ul.appendChild(li);
    });
  } catch(e) {
    document.getElementById('list').innerHTML = '<li><small class="err">\u00e9chec du scan</small></li>';
  }
}

async function save() {
  const ssid = document.getElementById('ssid').value.trim();
  const pass = document.getElementById('pass').value;
  const msg  = document.getElementById('msg');
  if (!ssid) { msg.innerHTML = '<span class="err">SSID requis</span>'; return; }
  if (!(await saveIp(false))) {
    msg.innerHTML = '<span class="err">Param\u00e8tres IP invalides (voir Adresse IP)</span>'; return;
  }
  msg.innerHTML = '<small>enregistrement et red\u00e9marrage en mode STA...</small>';
  const fd = new URLSearchParams();
  fd.append('ssid', ssid);
  fd.append('pass', pass);
  await fetch('/api/wifi/save', { method:'POST', body: fd });
  msg.innerHTML = '<span class="ok">Enregistr\u00e9. Red\u00e9marrage en cours. Reconnectez-vous \u00e0 votre Wi-Fi pour le retrouver.</span>';
}

async function reset() {
  if (!confirm('Oublier le Wi-Fi enregistr\u00e9 et red\u00e9marrer en mode AP\u00a0?')) return;
  await fetch('/api/wifi/reset', { method:'POST' });
  document.getElementById('msg').innerHTML = '<span class="ok">R\u00e9initialis\u00e9. Red\u00e9marrage en AP...</span>';
}

async function reboot() {
  if (!confirm('Red\u00e9marrer l\'horloge maintenant\u00a0?')) return;
  document.getElementById('rmsg').innerHTML = '<span class="ok">Red\u00e9marrage en cours...</span>';
  try { await fetch('/api/reboot', { method:'POST' }); } catch(e){}
}

const IP_KEYS = ['ip_addr','ip_gw','ip_mask','ip_dns1','ip_dns2'];
function ipModeChanged() {
  document.getElementById('ipfields').style.display =
    document.getElementById('ipmode').value === 'static' ? '' : 'none';
}
function validIp(v) {
  const p = v.split('.');
  return p.length === 4 && p.every(x => /^\d{1,3}$/.test(x) && +x <= 255);
}
async function saveIp(showMsg) {
  const m = document.getElementById('ipmsg');
  const fd = new URLSearchParams();
  const isStatic = document.getElementById('ipmode').value === 'static';
  fd.append('static', isStatic ? '1' : '0');
  if (isStatic) {
    for (const k of IP_KEYS) {
      const v = document.getElementById(k).value.trim();
      const optional = (k === 'ip_dns1' || k === 'ip_dns2');
      if ((v || !optional) && !validIp(v)) {
        m.innerHTML = '<span class="err">Adresse invalide\u00a0: ' + (v || '(vide)') + '</span>';
        return false;
      }
      fd.append(k, v);
    }
  }
  try {
    const r = await fetch('/api/wifi/ip', { method:'POST', body: fd });
    if (!r.ok) { m.innerHTML = '<span class="err">' + (await r.text()) + '</span>'; return false; }
  } catch(e) { m.innerHTML = '<span class="err">Erreur</span>'; return false; }
  if (showMsg) m.innerHTML = '<span class="ok">Enregistr\u00e9 (actif au red\u00e9marrage)</span>';
  return true;
}
fetch('/api/wifi/ip').then(r=>r.json()).then(d=>{
  document.getElementById('ipmode').value = d.static ? 'static' : 'dhcp';
  for (const k of IP_KEYS) document.getElementById(k).value = d[k]||'';
  ipModeChanged();
}).catch(()=>{});

refresh();
scan();
fetch('/api/wifi/hostname').then(r=>r.json()).then(d=>{
  document.getElementById('hname').value = d.hostname||'';
}).catch(()=>{});
async function saveHostname() {
  const h = document.getElementById('hname').value.trim();
  if (!h) { document.getElementById('hmsg').innerHTML='<span class="err">Nom requis</span>'; return; }
  const fd = new URLSearchParams(); fd.append('hostname', h);
  const r = await fetch('/api/wifi/hostname', { method:'POST', body: fd });
  if (r.ok) document.getElementById('hmsg').innerHTML='<span class="ok">Enregistr\u00e9 (actif au red\u00e9marrage)</span>';
  else document.getElementById('hmsg').innerHTML='<span class="err">Erreur</span>';
}

fetch('/api/wifi/hostname').then(r=>r.json()).then(d=>{
  if(!d.hostname) return;
  var e=document.getElementById('hn'); if(e) e.textContent=d.hostname;
  var t=document.getElementById('pt'); if(t) document.title=d.hostname+(t.dataset.suffix||'');
}).catch(()=>{});
</script>
</body>
</html>
)HTML";

// ---------------- Debug page -------------------------------------------------
static const char DEBUG_HTML[] PROGMEM = R"HTML(
<!doctype html>
<html lang="fr">
<head>
<meta charset="utf-8">
<meta name="viewport" content="width=device-width,initial-scale=1">
<title id="pt" data-suffix=" - Debug">Horloge - Debug</title>
<style>
  :root { color-scheme: dark; }
  * { box-sizing: border-box; margin: 0; padding: 0; }
  body { font-family: system-ui, -apple-system, sans-serif;
         background: #0e1726; color: #e6edf3; }
  header { background: #1f6feb; padding: 14px 18px; font-size: 20px; font-weight: 600; }
  header a { color: white; text-decoration: none; margin-left: 16px; font-size: 14px; opacity: 0.8; }
  main { max-width: 520px; margin: 0 auto; padding: 16px; }
  .card { background: #161f33; border: 1px solid #243049; border-radius: 10px;
          padding: 16px; margin-bottom: 14px; }
  h2 { margin: 0 0 12px; font-size: 16px; color: #9fb3d1; text-transform: uppercase; letter-spacing: 1px; }

  /* TFT screen simulation */
  .tft { background: #000; border: 3px solid #333; border-radius: 6px;
         width: 100%; aspect-ratio: 280/240; position: relative;
         font-family: monospace; overflow: hidden; padding: 8px; }
  .tft .title { color: #00ffff; font-size: 16px; font-weight: bold; margin-bottom: 6px; }
  .tft .item { padding: 3px 6px; margin: 1px 0; border-radius: 3px; font-size: 13px; }
  .tft .item.sel { background: #1a1a3a; }
  .tft .item .lbl { color: #aaa; font-size: 10px; display: block; }
  .tft .item.sel .lbl { color: #fff; }
  .tft .item .val { font-size: 14px; color: #ffcc00; font-weight: bold;
                    font-family: monospace; display: flex; align-items: center; }
  .tft .item.edit .val { color: #0f0; }
  .tft .item .arrow { color: #fff; margin-left: 8px; }
  .tft .swatch { display: inline-block; width: 14px; height: 14px; border: 1px solid #fff;
                 vertical-align: middle; margin-left: 6px; flex-shrink: 0; }
  .tft .hint { position: absolute; bottom: 6px; left: 8px; right: 8px;
               color: #888; font-size: 10px; }
  .tft .inactive { color: #555; font-size: 18px; text-align: center;
                   position: absolute; top: 50%; left: 50%; transform: translate(-50%, -50%); }

  /* Button pad */
  .pad { display: grid; grid-template-columns: 1fr 1fr 1fr 1fr 1fr 1fr;
         grid-template-rows: auto auto auto; gap: 8px; }
  .btn { padding: 14px 0; border-radius: 10px; border: 2px solid #2c3a5a;
         background: #1a2540; color: #e6edf3; font-size: 16px; font-weight: 700;
         cursor: pointer; text-align: center; user-select: none;
         transition: background 0.1s; }
  .btn:active, .btn.pressed { background: #1f6feb; border-color: #1f6feb; }
  .btn-up    { grid-column: 2; grid-row: 1; }
  .btn-down  { grid-column: 2; grid-row: 3; }
  .btn-left  { grid-column: 1; grid-row: 2; }
  .btn-right { grid-column: 3; grid-row: 2; }
  .btn-a     { grid-column: 5; grid-row: 1; background: #0d3b1e; border-color: #1a6b35; }
  .btn-b     { grid-column: 6; grid-row: 1; background: #3b0d0d; border-color: #6b1a1a; }
  .btn-a:active { background: #1a6b35; }
  .btn-b:active { background: #6b1a1a; }
  .label-dpad { grid-column: 1 / 4; grid-row: 2; display: flex; align-items: center;
                justify-content: center; pointer-events: none; }
  .status { font-size: 12px; color: #666; text-align: center; margin-top: 8px; }
</style>
</head>
<body>
<header><span id="hn">Horloge</span> - Debug <a href="/">Accueil</a> <a href="/wifi">WiFi</a> <a href="/update">OTA</a></header>
<main>

<section class="card">
  <h2>Ecran TFT (280x240)</h2>
  <div class="tft" id="tft"></div>
</section>

<section class="card">
  <h2>Boutons</h2>
  <div class="pad" id="pad">
    <div class="btn btn-up"    data-btn="up">&#9650; UP</div>
    <div class="btn btn-left"  data-btn="left">&#9664; L</div>
    <div class="btn btn-right" data-btn="right">R &#9654;</div>
    <div class="btn btn-down"  data-btn="down">&#9660; DN</div>
    <div class="btn btn-a"     data-btn="a">A</div>
    <div class="btn btn-b"     data-btn="b">B</div>
  </div>
  <div class="status" id="status">Pret</div>
</section>

</main>
<script>
let polling = null;

function renderTft(st) {
  const el = document.getElementById('tft');
  if (!st.active) {
    el.innerHTML = '<div class="inactive">Menu inactif<br><small>Appuyez sur A pour ouvrir</small></div>';
    return;
  }
  let html = '<div class="title">' + esc(st.title) + '</div>';
  if (st.level === 1) html += '<hr style="border-color:#333;margin:3px 0">';
  for (const it of st.items) {
    let cls = 'item';
    if (it.sel) cls += ' sel';
    if (it.edit) cls += ' edit';
    html += '<div class="' + cls + '">';
    if (it.value !== undefined && it.value !== '') {
      html += '<span class="lbl">' + esc(it.label) + '</span>';
      html += '<span class="val">' + esc(it.value);
      if (it.color) html += '<span class="swatch" style="background:' + it.color + '"></span>';
      html += '</span>';
    } else {
      html += '<span class="val" style="font-size:13px">' + esc(it.label);
      if (it.sel) html += ' <span class="arrow">&gt;</span>';
      html += '</span>';
    }
    html += '</div>';
  }
  html += '<div class="hint">' + esc(st.hint || '') + '</div>';
  el.innerHTML = html;
}

function esc(s) {
  const d = document.createElement('div');
  d.textContent = s;
  return d.innerHTML;
}

async function refresh() {
  try {
    const r = await fetch('/api/debug/state');
    const st = await r.json();
    renderTft(st);
  } catch(e) {}
}

let lastPress = 0;
const COOLDOWN = 300;

async function press(btn) {
  const now = Date.now();
  if (now - lastPress < COOLDOWN) return;
  lastPress = now;
  document.getElementById('status').textContent = 'Envoi: ' + btn.toUpperCase();
  try {
    const fd = new URLSearchParams();
    fd.append('btn', btn);
    await fetch('/api/debug/press', { method: 'POST', body: fd });
    setTimeout(refresh, 50);
  } catch(e) {
    document.getElementById('status').textContent = 'Erreur';
  }
}

// Button pad events (prevent touch+mouse double fire)
const pad = document.getElementById('pad');
pad.addEventListener('touchstart', function(e) {
  const b = e.target.closest('[data-btn]');
  if (b) { e.preventDefault(); press(b.dataset.btn); }
}, {passive:false});
pad.addEventListener('mousedown', function(e) {
  const b = e.target.closest('[data-btn]');
  if (b) press(b.dataset.btn);
});

// Keyboard shortcuts
document.addEventListener('keydown', function(e) {
  const map = { ArrowUp:'up', ArrowDown:'down', ArrowLeft:'left', ArrowRight:'right',
                a:'a', A:'a', Enter:'a', b:'b', B:'b', Escape:'b', Backspace:'b' };
  const btn = map[e.key];
  if (btn) { e.preventDefault(); press(btn); }
});

// Auto-refresh
refresh();
polling = setInterval(refresh, 500);

fetch('/api/wifi/hostname').then(r=>r.json()).then(d=>{
  if(!d.hostname) return;
  var e=document.getElementById('hn'); if(e) e.textContent=d.hostname;
  var t=document.getElementById('pt'); if(t) document.title=d.hostname+(t.dataset.suffix||'');
}).catch(()=>{});
</script>
</body>
</html>
)HTML";

// ---------------- OTA upload page --------------------------------------------
static const char OTA_HTML[] PROGMEM = R"HTML(
<!doctype html>
<html lang="fr">
<head>
<meta charset="utf-8">
<meta name="viewport" content="width=device-width,initial-scale=1">
<title id="pt" data-suffix=" - OTA">Horloge - OTA</title>
<style>
  :root { color-scheme: dark; }
  * { box-sizing: border-box; }
  body { margin:0; font-family: system-ui, -apple-system, Segoe UI, Roboto, sans-serif;
         background:#0e1726; color:#e6edf3; }
  header { background:#1f6feb; padding:14px 18px; font-size:20px; font-weight:600;
           letter-spacing:.5px; }
  main { max-width: 520px; margin:0 auto; padding:16px; }
  .card { background:#161f33; border:1px solid #243049; border-radius:10px;
          padding:16px; margin-bottom:14px; }
  h2 { margin:0 0 12px 0; font-size:16px; color:#9fb3d1; font-weight:600;
       text-transform:uppercase; letter-spacing:1px; }
  input[type=file] { display:none; }
  .filebtn { display:block; width:100%; padding:10px; border-radius:6px;
             border:1px solid #2c3a5a; background:#0e1726; color:#e6edf3;
             font-size:15px; box-sizing:border-box; margin:6px 0;
             cursor:pointer; text-align:center; }
  button { width:100%; padding:10px; border-radius:8px; border:1px solid #2c3a5a;
           background:#0e1726; color:#e6edf3; font-size:15px; cursor:pointer; margin:6px 0; }
  button.primary { background:#1f6feb; border-color:#1f6feb; color:white; font-weight:600; }
  button.upload { background:#c85000; border-color:#c85000; color:white; font-weight:600; }
  .bar { height:14px; background:#243049; border-radius:7px; overflow:hidden; margin-top:14px; }
  .bar>div { height:100%; background:#7ee787; width:0%; transition:width 0.2s; }
  pre { color:#9fb3d1; white-space:pre-wrap; word-break:break-word; }
  a { color:#7ee787; }
  footer { font-size:12px; color:#7280a0; text-align:center; padding:12px; }
</style>
</head>
<body>
<header><span id="hn">Horloge</span> - Mise &agrave; jour firmware</header>
<main>
  <section class="card">
    <h2>V&eacute;rifier les mises &agrave; jour</h2>
    <button class="primary" type="button" onclick="checkUpdate()">V&eacute;rifier sur GitHub</button>
    <span id="curVer" style="display:none"></span>
    <div id="updStatus" style="margin-top:10px;color:#9fb3d1;font-size:14px"></div>
  </section>
  <section class="card">
    <h2>T&eacute;l&eacute;verser le firmware</h2>
    <p style="color:#9fb3d1;font-size:13px;margin:0 0 8px 0">S&eacute;lectionnez un fichier <code>.bin</code> compil&eacute; et envoyez-le.</p>
    <form id="f" enctype="multipart/form-data" method="POST" action="/update">
      <input type="file" id="fw" name="firmware" accept=".bin" required>
      <label class="filebtn" for="fw" id="fl">Choisir un fichier</label>
      <button class="upload" type="submit">Envoyer le firmware</button>
    </form>
    <div class="bar"><div id="p"></div></div>
    <pre id="log"></pre>
  </section>
  <p><a href="/">&laquo; retour</a></p>
</main>
<script>
document.getElementById('fw').addEventListener('change',function(){
  document.getElementById('fl').textContent=this.files[0]?this.files[0].name:'Choisir un fichier';
});
function checkUpdate(){
  const s=document.getElementById('updStatus');
  s.textContent='V\u00e9rification...';
  s.style.color='#9fb3d1';
  const curRelease=document.getElementById('curVer').dataset.release||'';
  const curBuild=document.getElementById('curVer').textContent;
  fetch('https://api.github.com/repos/morinf12/horloge/releases/latest')
  .then(r=>{if(!r.ok)throw new Error('HTTP '+r.status);return r.json();})
  .then(d=>{
    const tag=d.tag_name||'?';
    const isUpToDate=(curRelease===tag);
    s.innerHTML='<b>Install\u00e9:</b> '+curRelease+' ('+curBuild+')<br><b>Disponible:</b> '+tag;
    if(isUpToDate){
      s.innerHTML+='<br><span style="color:#7ee787;font-size:16px">&#x2714; Votre firmware est \u00e0 jour</span>';
      s.style.color='#7ee787';
    } else {
      s.innerHTML+='<br><span style="color:#f0883e;font-size:16px;font-weight:bold">&#x26A0; Une nouvelle version est disponible!</span>';
      s.innerHTML+='<br><a href="'+d.html_url+'" target="_blank" style="color:#58a6ff">Notes de version</a>';
      s.style.color='#d29922';
      const bin=d.assets&&d.assets.find(a=>a.name.endsWith('.bin'));
      if(bin){
        s.innerHTML+='<br><a href="'+bin.browser_download_url+'" style="display:inline-block;margin-top:8px;padding:10px 16px;background:#238636;color:white;border-radius:6px;text-decoration:none;font-weight:bold">&#x2B07; T\u00e9l\u00e9charger '+tag+'</a>';
        s.innerHTML+='<br><small style="color:#9fb3d1">Puis utilisez le formulaire ci-dessous pour l\'envoyer</small>';
      }
    }
  }).catch(e=>{s.textContent='Erreur: '+e.name+': '+e.message;s.style.color='#f85149';});
}
fetch('/api/version').then(r=>r.json()).then(d=>{
  const el=document.getElementById('curVer');
  el.textContent=d.version;
  el.dataset.release=d.release||'';
});
const f=document.getElementById('f'),p=document.getElementById('p'),l=document.getElementById('log');
f.addEventListener('submit',e=>{
  e.preventDefault();
  const fd=new FormData(f);
  const x=new XMLHttpRequest();
  x.upload.onprogress=ev=>{ if(ev.lengthComputable){
    p.style.width=(ev.loaded/ev.total*100).toFixed(1)+'%'; }};
  x.onload=()=>{ l.textContent=x.status+' '+x.responseText;
    if(x.status===200){ l.textContent+='\nRed\u00e9marrage en cours...'; }};
  x.onerror=()=>{ l.textContent='Erreur d\'envoi'; };
  x.open('POST','/update'); x.send(fd);
});

fetch('/api/wifi/hostname').then(r=>r.json()).then(d=>{
  if(!d.hostname) return;
  var e=document.getElementById('hn'); if(e) e.textContent=d.hostname;
  var t=document.getElementById('pt'); if(t) document.title=d.hostname+(t.dataset.suffix||'');
}).catch(()=>{});
</script>
</body>
</html>
)HTML";

// ---------------- Handlers ----------------------------------------------------
static void hRoot()    { s_server.send_P(200, "text/html", INDEX_HTML); }
static void hOtaPage() { s_server.send_P(200, "text/html", OTA_HTML); }

static void hVersion() {
  // Use a fresh, short-lived Preferences handle here. The long-lived
  // s_prefs handle is shared with other modules (menu.cpp) that re-open
  // the same "wifi" namespace; an internal NVS state mismatch can panic
  // on the next read via s_prefs. A local handle sidesteps that.
  uint8_t rstReason = 0;
  uint16_t rstCount = 0;
  {
    Preferences p;
    if (p.begin("wifi", true)) {
      rstReason = p.getUChar("rst_last", 0);
      rstCount  = p.getUShort("rst_cnt", 0);
      p.end();
    }
  }
  static const char* RST_NAMES[] = {
    "UNKNOWN","POWERON","EXT","SW","PANIC","INT_WDT","TASK_WDT","WDT",
    "DEEPSLEEP","BROWNOUT","SDIO"
  };
  const char* rstName = (rstReason < sizeof(RST_NAMES)/sizeof(RST_NAMES[0]))
                       ? RST_NAMES[rstReason] : "?";
  char buf[384];
  snprintf(buf, sizeof(buf),
    "{\"version\":\"%s\",\"release\":\"%s\",\"batt_v\":%.2f,\"batt_pct\":%d,"
    "\"rst\":\"%s\",\"rst_n\":%u,\"heap\":%u,\"heap_max\":%u,"
    "\"fw_state\":%u,\"fw_msg\":\"%s\",\"fw_dbg\":\"%s\"}",
    FW_VERSION, FW_RELEASE,
    battery_voltage(), battery_percent(),
    rstName, (unsigned)rstCount,
    (unsigned)ESP.getFreeHeap(),
    (unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_8BIT),
    (unsigned)fwupdate_state(), fwupdate_message(), fwupdate_debug());
  s_server.send(200, "application/json", buf);
}

static void hFont() {
  s_server.sendHeader("Cache-Control", "public, max-age=86400");
  s_server.send_P(200, "font/ttf", (const char*)FONT_TTF, FONT_TTF_LEN);
}

static void hFontItalic() {
  s_server.sendHeader("Cache-Control", "public, max-age=86400");
  s_server.send_P(200, "font/ttf", (const char*)FONT_TTF_ITALIC, FONT_TTF_ITALIC_LEN);
}

static void hTime() {
  if (s_server.hasArg("epoch")) {
    time_t epoch = (time_t)s_server.arg("epoch").toInt();
    struct timeval tv = { epoch, 0 };
    settimeofday(&tv, nullptr);
  }
  if (s_server.hasArg("tz")) {
    int tz = s_server.arg("tz").toInt();
    prefs_putInt("tz_off", tz);
    configTime(tz * 60L, 0, "pool.ntp.org", "time.nist.gov");
  }
  s_server.send(200, "application/json", "{\"ok\":true}");
}

static void hSchedule() {
  if (s_server.hasArg("day") && s_server.hasArg("night")) {
    int d = s_server.arg("day").toInt();
    int n = s_server.arg("night").toInt();
    if (d < 0) d = 0; if (d > 1439) d = 1439;
    if (n < 0) n = 0; if (n > 1439) n = 1439;
    prefs_putUShort("day_m", (uint16_t)d);
    prefs_putUShort("night_m", (uint16_t)n);
    display_setSchedule((uint16_t)d, (uint16_t)n);
  }
  if (s_server.hasArg("dayc") && s_server.hasArg("nightc")) {
    uint16_t dc = (uint16_t)s_server.arg("dayc").toInt();
    uint16_t nc = (uint16_t)s_server.arg("nightc").toInt();
    prefs_putUShort("day_c", dc);
    prefs_putUShort("night_c", nc);
    display_setColors(dc, nc);
  }
  if (s_server.hasArg("daybl") && s_server.hasArg("nightbl")) {
    int dbl = s_server.arg("daybl").toInt();
    int nbl = s_server.arg("nightbl").toInt();
    if (dbl < 1) dbl = 1; if (dbl > 100) dbl = 100;
    if (nbl < 1) nbl = 1; if (nbl > 100) nbl = 100;
    prefs_putUChar("day_bl", (uint8_t)dbl);
    prefs_putUChar("night_bl", (uint8_t)nbl);
    display_setBacklight((uint8_t)dbl, (uint8_t)nbl);
  }
  uint16_t d = s_prefs.getUShort("day_m", DEFAULT_DAY_MIN);
  uint16_t n = s_prefs.getUShort("night_m", DEFAULT_NIGHT_MIN);
  uint16_t dc = s_prefs.getUShort("day_c", DEFAULT_DAY_FG);
  uint16_t nc = s_prefs.getUShort("night_c", DEFAULT_NIGHT_FG);
  uint8_t dbl = s_prefs.getUChar("day_bl", DEFAULT_DAY_BL);
  uint8_t nbl = s_prefs.getUChar("night_bl", DEFAULT_NIGHT_BL);
  String j = "{\"day\":" + String(d) + ",\"night\":" + String(n)
           + ",\"dayc\":" + String(dc) + ",\"nightc\":" + String(nc)
           + ",\"daybl\":" + String(dbl) + ",\"nightbl\":" + String(nbl) + "}";
  s_server.send(200, "application/json", j);
}

static void hDisplay() {
  if (s_server.hasArg("icons")) {
    bool v = s_server.arg("icons").toInt() != 0;
    prefs_putBool("icons", v);
    display_setShowIcons(v);
  }
  if (s_server.hasArg("rainbow")) {
    bool v = s_server.arg("rainbow").toInt() != 0;
    prefs_putBool("rainbow", v);
    display_setRainbow(v);
  }
  if (s_server.hasArg("rb_spd")) {
    int v = s_server.arg("rb_spd").toInt();
    if (v < 1) v = 1; if (v > 32) v = 32;
    prefs_putUChar("rb_spd", (uint8_t)v);
    display_setRainbowSpeed((uint8_t)v);
  }
  if (s_server.hasArg("eco")) {
    bool v = s_server.arg("eco").toInt() != 0;
    prefs_putBool("eco", v);
    display_setEcoMode(v);
  }
  if (s_server.hasArg("dim_lvl")) {
    uint8_t v = (uint8_t)s_server.arg("dim_lvl").toInt();
    if (v < 1) v = 1; if (v > 100) v = 100;
    prefs_putUChar("dim_lvl", v);
    display_setDimLevel(v);
  }
  if (s_server.hasArg("rot180")) {
    bool v = s_server.arg("rot180").toInt() != 0;
    prefs_putBool("rot180", v);
    display_setRotation180(v);
  }
  if (s_server.hasArg("italic")) {
    bool v = s_server.arg("italic").toInt() != 0;
    prefs_putBool("italic", v);
    display_setItalic(v);
  }
  if (s_server.hasArg("showSec")) {
    bool v = s_server.arg("showSec").toInt() != 0;
    prefs_putBool("showSec", v);
    display_setShowSeconds(v);
  }
  if (s_server.hasArg("showWx")) {
    bool v = s_server.arg("showWx").toInt() != 0;
    prefs_putBool("showWx", v);
    display_setShowWeather(v);
  }
  if (s_server.hasArg("h12")) {
    bool v = s_server.arg("h12").toInt() != 0;
    prefs_putBool("h12", v);
    display_set12h(v);
  }
  if (s_server.hasArg("showBat")) {
    bool v = s_server.arg("showBat").toInt() != 0;
    prefs_putBool("showBat", v);
    display_setShowBattery(v);
  }
  if (s_server.hasArg("menuA")) {
    bool v = s_server.arg("menuA").toInt() != 0;
    prefs_putBool("menuA", v);
    menu_setOpenWithA(v);
  }
  bool icons = s_prefs.getBool("icons", true);
  bool rainbow = s_prefs.getBool("rainbow", false);
  uint8_t rbSpd = s_prefs.getUChar("rb_spd", 1);
  bool eco = s_prefs.getBool("eco", false);
  uint8_t dimLvl = s_prefs.getUChar("dim_lvl", 25);
  bool rot180 = s_prefs.getBool("rot180", false);
  bool showSec = s_prefs.getBool("showSec", true);
  bool showWx = s_prefs.getBool("showWx", true);
  bool italic = s_prefs.getBool("italic", false);
  bool h12 = s_prefs.getBool("h12", false);
  bool showBat = s_prefs.getBool("showBat", true);
  bool menuA = s_prefs.getBool("menuA", false);
  String j = "{\"icons\":" + String(icons ? "true" : "false")
           + ",\"rainbow\":" + String(rainbow ? "true" : "false")
           + ",\"rb_spd\":" + String(rbSpd)
           + ",\"eco\":" + String(eco ? "true" : "false")
           + ",\"dim_lvl\":" + String(dimLvl)
           + ",\"rot180\":" + String(rot180 ? "true" : "false")
           + ",\"showSec\":" + String(showSec ? "true" : "false")
           + ",\"showWx\":" + String(showWx ? "true" : "false")
           + ",\"italic\":" + String(italic ? "true" : "false")
           + ",\"h12\":" + String(h12 ? "true" : "false")
           + ",\"showBat\":" + String(showBat ? "true" : "false")
           + ",\"menuA\":" + String(menuA ? "true" : "false") + "}";
  s_server.send(200, "application/json", j);
}

static String jsonEscape(const String& s);  // forward decl (defined below)

// ---------------- Weather config handler -------------------------------------
static void hWeather() {
  if (s_server.method() == HTTP_POST) {
    String key  = s_server.hasArg("key")  ? s_server.arg("key")  : "";
    String city = s_server.hasArg("city") ? s_server.arg("city") : "";
    key.trim(); city.trim();
    prefs_putString("w_key", key.c_str());
    prefs_putString("w_city", city.c_str());
    if (s_server.hasArg("espUrl")) {
      String espUrl = s_server.arg("espUrl");
      espUrl.trim();
      prefs_putString("esp_url", espUrl.c_str());
    }
    // Reload weather module config
    // The fetch itself happens in loop(): doing it inside the HTTP handler
    // was too heavy and could crash the device.
    weather_begin();
    s_server.send(200, "application/json", "{\"ok\":true}");
    return;
  }
  // GET: return current config + last reading.
  // Short-lived handle, same reason as in hVersion().
  String key, city, espUrl;
  {
    Preferences p;
    if (p.begin("wifi", true)) {
      key      = p.getString("w_key", "");
      city     = p.getString("w_city", "");
      espUrl   = p.getString("esp_url", "");
      p.end();
    }
  }
  String j = "{\"key\":\"" + jsonEscape(key) + "\",\"city\":\"" + jsonEscape(city) + "\"";
  j += ",\"espUrl\":\"" + jsonEscape(espUrl) + "\"";
  int src = weather_source();
  j += ",\"src\":" + String(src);
  j += ",\"code\":" + String(weather_lastCode());
  if (weather_valid()) {
    j += ",\"temp\":" + String(weather_temp(), 1);
    j += ",\"desc\":\"" + String(weather_desc()) + "\"";
  } else {
    j += ",\"temp\":null,\"desc\":\"\"";
  }
  j += "}";
  s_server.send(200, "application/json", j);
}

// ---------------- MQTT config handler ----------------------------------------
static void hMqtt() {
  if (s_server.method() == HTTP_POST) {
    MqttConfig c;
    mqtt_getConfig(c);
    if (s_server.hasArg("enabled")) c.enabled = (s_server.arg("enabled") == "1");
    if (s_server.hasArg("host"))    c.host = s_server.arg("host");
    if (s_server.hasArg("port"))    c.port = (uint16_t)s_server.arg("port").toInt();
    if (s_server.hasArg("user"))    c.user = s_server.arg("user");
    if (s_server.hasArg("pass"))    c.pass = s_server.arg("pass");
    if (s_server.hasArg("cid"))     c.clientId = s_server.arg("cid");
    if (s_server.hasArg("cmd"))     c.cmdTopic = s_server.arg("cmd");
    if (s_server.hasArg("state"))   c.stateTopic = s_server.arg("state");
    if (s_server.hasArg("disc"))    c.discovery = (s_server.arg("disc") == "1");
    if (s_server.hasArg("dpfx"))    c.discoveryPrefix = s_server.arg("dpfx");
    c.host.trim(); c.user.trim(); c.clientId.trim();
    c.cmdTopic.trim(); c.stateTopic.trim();
    c.discoveryPrefix.trim();
    if (c.port == 0) c.port = 1883;
    if (c.discoveryPrefix.length() == 0) c.discoveryPrefix = "homeassistant";
    mqtt_setConfig(c);
    s_server.send(200, "application/json", "{\"ok\":true}");
    return;
  }
  MqttConfig c;
  mqtt_getConfig(c);
  String j = "{";
  j += "\"enabled\":"; j += c.enabled ? "true" : "false";
  j += ",\"host\":\""  + jsonEscape(c.host) + "\"";
  j += ",\"port\":"    + String(c.port);
  j += ",\"user\":\""  + jsonEscape(c.user) + "\"";
  j += ",\"pass\":\""  + jsonEscape(c.pass) + "\"";
  j += ",\"cid\":\""   + jsonEscape(c.clientId) + "\"";
  j += ",\"cmd\":\""   + jsonEscape(c.cmdTopic) + "\"";
  j += ",\"state\":\"" + jsonEscape(c.stateTopic) + "\"";
  j += ",\"disc\":";   j += c.discovery ? "true" : "false";
  j += ",\"dpfx\":\""  + jsonEscape(c.discoveryPrefix) + "\"";
  j += ",\"connected\":"; j += mqtt_isConnected() ? "true" : "false";
  j += ",\"err\":\""   + jsonEscape(String(mqtt_lastError())) + "\"";
  j += "}";
  s_server.send(200, "application/json", j);
}

// ---------------- Wi-Fi config / captive portal ------------------------------
static void hWifiPage() { s_server.send_P(200, "text/html", WIFI_HTML); }

static void hWifiStatus() {
  String j = "{";
  if (s_apMode) {
    j += "\"mode\":\"AP\",";
    j += "\"ap_ssid\":\"" + String(WIFI_AP_SSID) + "\",";
    j += "\"ap_ip\":\""   + WiFi.softAPIP().toString() + "\",";
    String saved = s_prefs.getString("ssid", "");
    j += "\"saved_ssid\":\"" + saved + "\"";
  } else {
    j += "\"mode\":\"STA\",";
    j += "\"ssid\":\"" + WiFi.SSID() + "\",";
    j += "\"ip\":\""   + WiFi.localIP().toString() + "\",";
    j += "\"ip_static\":"; j += s_prefs.getBool("ip_static", false) ? "true," : "false,";
    j += "\"rssi\":"   + String(WiFi.RSSI());
  }
  j += "}";
  s_server.send(200, "application/json", j);
}

static String jsonEscape(const String& s) {
  String o; o.reserve(s.length() + 4);
  for (size_t i = 0; i < s.length(); ++i) {
    char c = s[i];
    if      (c == '"')  o += "\\\"";
    else if (c == '\\') o += "\\\\";
    else if (c < 0x20)  { char b[8]; snprintf(b,sizeof(b),"\\u%04x",c); o += b; }
    else                o += c;
  }
  return o;
}

static void hWifiScan() {
  int n = WiFi.scanNetworks(false, false);  // sync, skip hidden
  String j = "[";
  bool first = true;
  for (int i = 0; i < n; ++i) {
    if (WiFi.SSID(i).isEmpty()) continue;   // skip hidden networks
    if (!first) j += ",";
    first = false;
    j += "{\"ssid\":\"" + jsonEscape(WiFi.SSID(i)) + "\",";
    j += "\"rssi\":"    + String(WiFi.RSSI(i)) + ",";
    j += "\"ch\":"      + String(WiFi.channel(i)) + ",";
    j += "\"enc\":"     + String(WiFi.encryptionType(i) == WIFI_AUTH_OPEN ? "false" : "true");
    j += "}";
  }
  j += "]";
  WiFi.scanDelete();
  s_server.send(200, "application/json", j);
}

static void hWifiSave() {
  if (!s_server.hasArg("ssid")) { s_server.send(400, "text/plain", "missing ssid"); return; }
  String ssid = s_server.arg("ssid");
  String pass = s_server.hasArg("pass") ? s_server.arg("pass") : String();
  // WiFi credentials are committed to NVS immediately (no deferred write),
  // unlike regular user settings which are batched in prefs_cache.
  prefs_putString("ssid", ssid.c_str());
  prefs_putString("pass", pass.c_str());
  prefs_flush();
  s_server.send(200, "application/json", "{\"ok\":true}");
  delay(500);
  ESP.restart();
}

static void hWifiReset() {
  // Erase WiFi credentials and commit immediately.
  prefs_remove("ssid");
  prefs_remove("pass");
  // Static IP is tied to the forgotten network: fall back to DHCP.
  prefs_remove("ip_static");
  prefs_remove("ip_addr");
  prefs_remove("ip_gw");
  prefs_remove("ip_mask");
  prefs_remove("ip_dns1");
  prefs_remove("ip_dns2");
  prefs_flush();
  s_server.send(200, "application/json", "{\"ok\":true}");
  delay(500);
  ESP.restart();
}

static void hReboot() {
  s_server.send(200, "application/json", "{\"ok\":true}");
  prefs_flush();
  delay(500);
  ESP.restart();
}

static void hWifiHostname() {
  if (s_server.method() == HTTP_GET) {
    String h = s_prefs.getString("hostname", "horloge");
    s_server.send(200, "application/json", "{\"hostname\":\"" + h + "\"}");
  } else {
    if (!s_server.hasArg("hostname")) { s_server.send(400, "text/plain", "missing hostname"); return; }
    String h = s_server.arg("hostname");
    h.trim();
    if (h.length() == 0 || h.length() > 32) { s_server.send(400, "text/plain", "invalid hostname"); return; }
    s_prefs.putString("hostname", h);
    WiFi.setHostname(h.c_str());
    s_server.send(200, "application/json", "{\"ok\":true}");
  }
}

// Static IP settings ("ip_static" + "ip_addr"/"ip_gw"/"ip_mask"/"ip_dns1"/"ip_dns2"
// strings in the "wifi" namespace). Applied at the next STA connection.
static const char* const IP_KEYS[] = { "ip_addr", "ip_gw", "ip_mask", "ip_dns1", "ip_dns2" };

static bool isValidMask(const IPAddress& m) {
  uint32_t v = ((uint32_t)m[0] << 24) | ((uint32_t)m[1] << 16) | ((uint32_t)m[2] << 8) | m[3];
  if (v == 0) return false;
  uint32_t inv = ~v;
  return (inv & (inv + 1)) == 0;   // contiguous ones followed by zeros
}

static void hWifiIp() {
  if (s_server.method() == HTTP_GET) {
    // Short-lived handle, same reason as in hVersion().
    Preferences p;
    p.begin("wifi", true);
    String j = "{\"static\":";
    j += p.getBool("ip_static", false) ? "true" : "false";
    for (const char* k : IP_KEYS) {
      j += ",\""; j += k; j += "\":\"" + jsonEscape(p.getString(k, "")) + "\"";
    }
    p.end();
    j += "}";
    s_server.send(200, "application/json", j);
    return;
  }
  bool st = s_server.arg("static") == "1";
  if (!st) {
    // Back to DHCP. Keep the last static values so the form stays pre-filled.
    prefs_putBool("ip_static", false);
    prefs_flush();
    s_server.send(200, "application/json", "{\"ok\":true}");
    return;
  }
  IPAddress ip, gw, mask, d1, d2;
  String sIp   = s_server.arg("ip_addr"); sIp.trim();
  String sGw   = s_server.arg("ip_gw");   sGw.trim();
  String sMask = s_server.arg("ip_mask"); sMask.trim();
  String sD1   = s_server.arg("ip_dns1"); sD1.trim();
  String sD2   = s_server.arg("ip_dns2"); sD2.trim();
  if (!ip.fromString(sIp))     { s_server.send(400, "text/plain", "Adresse IP invalide"); return; }
  if (!gw.fromString(sGw))     { s_server.send(400, "text/plain", "Passerelle invalide"); return; }
  if (!mask.fromString(sMask) || !isValidMask(mask)) { s_server.send(400, "text/plain", "Masque invalide"); return; }
  if (sD1.length() && !d1.fromString(sD1)) { s_server.send(400, "text/plain", "DNS primaire invalide"); return; }
  if (sD2.length() && !d2.fromString(sD2)) { s_server.send(400, "text/plain", "DNS secondaire invalide"); return; }
  if ((uint32_t)ip == 0 || (((uint32_t)ip ^ (uint32_t)gw) & (uint32_t)mask) != 0) {
    s_server.send(400, "text/plain", "La passerelle n'est pas dans le m\u00eame sous-r\u00e9seau");
    return;
  }
  // Settings are committed immediately, like the WiFi credentials.
  prefs_putString("ip_addr", sIp.c_str());
  prefs_putString("ip_gw",   sGw.c_str());
  prefs_putString("ip_mask", sMask.c_str());
  prefs_putString("ip_dns1", sD1.c_str());
  prefs_putString("ip_dns2", sD2.c_str());
  prefs_putBool("ip_static", true);
  prefs_flush();
  s_server.send(200, "application/json", "{\"ok\":true}");
}

// Apply the saved static IP (if enabled) to the STA interface. Must be called
// after WiFi.mode(WIFI_STA) and before WiFi.begin(). Returns true if a static
// configuration was applied, false when DHCP is used.
bool webui_applyStaticIp() {
  Preferences p;
  if (!p.begin("wifi", true)) return false;
  bool st = p.getBool("ip_static", false);
  IPAddress ip, gw, mask, d1, d2;
  bool ok = st
         && ip.fromString(p.getString("ip_addr", ""))
         && gw.fromString(p.getString("ip_gw", ""))
         && mask.fromString(p.getString("ip_mask", ""));
  if (ok) {
    if (!d1.fromString(p.getString("ip_dns1", ""))) d1 = gw;   // default DNS = gateway
    if (!d2.fromString(p.getString("ip_dns2", ""))) d2 = IPAddress((uint32_t)0);
  }
  p.end();
  if (!ok) {
    // DHCP: clear any static config left from earlier in this session.
    WiFi.config(INADDR_NONE, INADDR_NONE, INADDR_NONE);
    return false;
  }
  if (!WiFi.config(ip, gw, mask, d1, d2)) {
    Serial.println(F("[WiFi] static IP config failed, using DHCP"));
    return false;
  }
  Serial.printf("[WiFi] static IP %s gw %s mask %s dns %s\n",
                ip.toString().c_str(), gw.toString().c_str(),
                mask.toString().c_str(), d1.toString().c_str());
  return true;
}

// ---------------- Debug handlers ---------------------------------------------
static void hDebugPage() {
  s_server.send_P(200, "text/html", DEBUG_HTML);
}

static void hDebugState() {
  String json;
  menu_getStateJson(json);
  s_server.send(200, "application/json", json);
}

static void hDebugPress() {
  if (!s_server.hasArg("btn")) { s_server.send(400, "text/plain", "missing btn"); return; }
  String b = s_server.arg("btn");
  Button btn = BTN_NONE;
  if      (b == "up")    btn = BTN_UP;
  else if (b == "down")  btn = BTN_DOWN;
  else if (b == "left")  btn = BTN_LEFT;
  else if (b == "right") btn = BTN_RIGHT;
  else if (b == "a")     btn = BTN_A;
  else if (b == "b")     btn = BTN_B;
  if (btn != BTN_NONE) {
    // On the debug page, treat a lone "A" press as a menu shortcut so the
    // user doesn't need to simulate the DOWN+A chord required on the device.
    if (!menu_isActive() && btn == BTN_A) {
      menu_open();
    } else if (!menu_isActive() && btn == BTN_UP) {
      // Mirror device behavior: UP outside the menu toggles day/night override.
      display_toggleNightOverride();
    } else if (!menu_isActive() && btn == BTN_LEFT) {
      bool v = !display_getShowIcons();
      display_setShowIcons(v);
      prefs_putBool("icons", v);
    } else if (!menu_isActive() && btn == BTN_RIGHT) {
      bool v = !display_getShowSeconds();
      display_setShowSeconds(v);
      prefs_putBool("showSec", v);
    } else if (!menu_isActive() && btn == BTN_DOWN) {
      bool v = !display_getShowWeather();
      display_setShowWeather(v);
      prefs_putBool("showWx", v);
    } else if (!menu_isActive() && btn == BTN_B) {
      bool v = !display_get12h();
      display_set12h(v);
      prefs_putBool("h12", v);
    } else {
      menu_handleButton(btn);
    }
    if (menu_isActive()) menu_draw();
  }
  s_server.send(200, "application/json", "{\"ok\":true}");
}

// Captive-portal: redirect every unknown URL to the root so phones/laptops
// auto-pop the Wi-Fi setup page.
static void hCaptive() {
  if (s_apMode) {
    s_server.sendHeader("Location", String("http://") + WiFi.softAPIP().toString() + "/wifi", true);
    s_server.send(302, "text/plain", "");
  } else {
    s_server.send(404, "text/plain", "not found");
  }
}

// ---------------- OTA via Update.h -------------------------------------------
static void hOtaResult() {
  bool ok = !Update.hasError();
  s_server.sendHeader("Connection", "close");
  s_server.send(ok ? 200 : 500, "text/plain", ok ? "OK" : Update.errorString());
  if (ok) {
    prefs_flush();
    delay(500);
    ESP.restart();
  }
}
static void hOtaUpload() {
  HTTPUpload& up = s_server.upload();
  if (up.status == UPLOAD_FILE_START) {
    Serial.printf("[OTA] start: %s\n", up.filename.c_str());
    // A previous upload cut mid-transfer leaves Update running with its byte
    // count; without this the next begin() fails and writes overflow
    // ("Not Enough Space") until reboot.
    if (Update.isRunning()) Update.abort();
    // Free the clock canvases (~68 KB) for the upload. The whole upload is
    // handled inside this handleClient() call, so the clock does not redraw
    // meanwhile; on abort, the next display_showClock() re-allocates them.
    display_releaseBuffers();
    if (!Update.begin(UPDATE_SIZE_UNKNOWN)) Update.printError(Serial);
  } else if (up.status == UPLOAD_FILE_WRITE) {
    if (Update.write(up.buf, up.currentSize) != up.currentSize) Update.printError(Serial);
  } else if (up.status == UPLOAD_FILE_END) {
    if (Update.end(true)) Serial.printf("[OTA] done: %u bytes\n", up.totalSize);
    else                  Update.printError(Serial);
  } else if (up.status == UPLOAD_FILE_ABORTED) {
    Serial.println(F("[OTA] aborted"));
    Update.abort();
  }
}

// ---------------- Setup -------------------------------------------------------
static bool tryStation(const String& ssid, const String& pass) {
  Serial.printf("[WiFi] STA -> %s\n", ssid.c_str());
  WiFi.mode(WIFI_STA);
  WiFi.setAutoReconnect(true);
  webui_applyStaticIp();
  WiFi.begin(ssid.c_str(), pass.length() ? pass.c_str() : (const char*)nullptr);
  uint32_t t0 = millis();
  while (millis() - t0 < 15000) {
    if (WiFi.status() == WL_CONNECTED) {
      Serial.print(F("[WiFi] STA IP: "));
      Serial.println(WiFi.localIP());
      return true;
    }
    delay(250);
  }
  Serial.println(F("[WiFi] STA connect failed"));
  WiFi.disconnect(true, true);
  return false;
}

static void startAccessPoint() {
  WiFi.mode(WIFI_AP);
  WiFi.softAP(WIFI_AP_SSID, WIFI_AP_PASS, WIFI_AP_CHAN);
  Serial.print(F("[WiFi] AP IP: "));
  Serial.println(WiFi.softAPIP());
  // DNS server -> redirect every hostname to ourselves (captive portal)
  s_dns.setErrorReplyCode(DNSReplyCode::NoError);
  s_dns.start(53, "*", WiFi.softAPIP());
  s_apMode = true;
}

void webui_begin() {
  s_prefs.begin("wifi", false);

  String ssid = s_prefs.getString("ssid", "");
  String pass = s_prefs.getString("pass", "");

  // Apply hostname before WiFi starts
  String hostname = s_prefs.getString("hostname", "horloge");
  WiFi.setHostname(hostname.c_str());

  bool sta = false;
  if (ssid.length()) sta = tryStation(ssid, pass);
  if (!sta)          startAccessPoint();
  else               s_apMode = false;

  // Start mDNS responder (hostname.local)
  MDNS.begin(hostname.c_str());

  // Configure timezone + NTP
  int tz = s_prefs.getInt("tz_off", 0);   // saved tz offset in minutes
  configTime(tz * 60L, 0, "pool.ntp.org", "time.nist.gov");

  // Restore saved schedule + colors
  uint16_t dayM   = s_prefs.getUShort("day_m", DEFAULT_DAY_MIN);
  uint16_t nightM = s_prefs.getUShort("night_m", DEFAULT_NIGHT_MIN);
  display_setSchedule(dayM, nightM);
  uint16_t dayC   = s_prefs.getUShort("day_c", DEFAULT_DAY_FG);
  uint16_t nightC = s_prefs.getUShort("night_c", DEFAULT_NIGHT_FG);
  display_setColors(dayC, nightC);
  uint8_t dayBl   = s_prefs.getUChar("day_bl", DEFAULT_DAY_BL);
  uint8_t nightBl = s_prefs.getUChar("night_bl", DEFAULT_NIGHT_BL);
  display_setBacklight(dayBl, nightBl);
  bool icons = s_prefs.getBool("icons", true);
  display_setShowIcons(icons);
  bool rainbow = s_prefs.getBool("rainbow", false);
  display_setRainbow(rainbow);
  uint8_t rbSpd = s_prefs.getUChar("rb_spd", 1);
  display_setRainbowSpeed(rbSpd);
  bool eco = s_prefs.getBool("eco", false);
  display_setEcoMode(eco);
  uint8_t dimLvl = s_prefs.getUChar("dim_lvl", 25);
  display_setDimLevel(dimLvl);
  bool rot180 = s_prefs.getBool("rot180", false);
  display_setRotation180(rot180);
  bool showSec = s_prefs.getBool("showSec", true);
  display_setShowSeconds(showSec);
  bool showWx = s_prefs.getBool("showWx", true);
  display_setShowWeather(showWx);
  bool italic = s_prefs.getBool("italic", false);
  display_setItalic(italic);
  bool h12 = s_prefs.getBool("h12", false);
  display_set12h(h12);
  bool showBat = s_prefs.getBool("showBat", true);
  display_setShowBattery(showBat);

  // Routes
  s_server.on("/",            HTTP_GET,  hRoot);
  s_server.on("/font.ttf",    HTTP_GET,  hFont);
  s_server.on("/font-italic.ttf", HTTP_GET, hFontItalic);
  s_server.on("/api/version", HTTP_GET,  hVersion);
  s_server.on("/api/time",    HTTP_GET,  hTime);
  s_server.on("/api/schedule",HTTP_GET,  hSchedule);
  s_server.on("/api/display", HTTP_GET,  hDisplay);
  s_server.on("/api/weather", HTTP_GET,  hWeather);
  s_server.on("/api/weather", HTTP_POST, hWeather);
  s_server.on("/api/mqtt",    HTTP_GET,  hMqtt);
  s_server.on("/api/mqtt",    HTTP_POST, hMqtt);

  s_server.on("/wifi",            HTTP_GET,  hWifiPage);
  s_server.on("/api/wifi/status", HTTP_GET,  hWifiStatus);
  s_server.on("/api/wifi/scan",   HTTP_GET,  hWifiScan);
  s_server.on("/api/wifi/save",   HTTP_POST, hWifiSave);
  s_server.on("/api/wifi/reset",  HTTP_POST, hWifiReset);
  s_server.on("/api/wifi/hostname", HTTP_GET,  hWifiHostname);
  s_server.on("/api/wifi/hostname", HTTP_POST, hWifiHostname);
  s_server.on("/api/wifi/ip",     HTTP_GET,  hWifiIp);
  s_server.on("/api/wifi/ip",     HTTP_POST, hWifiIp);
  s_server.on("/api/reboot",      HTTP_POST, hReboot);

  s_server.on("/debug",             HTTP_GET,  hDebugPage);
  s_server.on("/api/debug/state",   HTTP_GET,  hDebugState);
  s_server.on("/api/debug/press",   HTTP_POST, hDebugPress);

  // Captive-portal probe URLs (Apple, Microsoft, Android, etc.)
  s_server.on("/generate_204",      HTTP_GET, hCaptive);
  s_server.on("/gen_204",           HTTP_GET, hCaptive);
  s_server.on("/hotspot-detect.html", HTTP_GET, hCaptive);
  s_server.on("/connecttest.txt",   HTTP_GET, hCaptive);
  s_server.on("/ncsi.txt",          HTTP_GET, hCaptive);
  s_server.on("/redirect",          HTTP_GET, hCaptive);
  s_server.on("/success.txt",       HTTP_GET, hCaptive);

  s_server.on("/update",      HTTP_GET,  hOtaPage);
  s_server.on("/update",      HTTP_POST, hOtaResult, hOtaUpload);

  s_server.onNotFound([]() {
    if (s_apMode) hCaptive();
    else          s_server.send(404, "text/plain", "not found");
  });
  s_server.begin();
  Serial.println(F("[HTTP] server started"));
}

void webui_loop() {
  if (s_apMode) s_dns.processNextRequest();
  s_server.handleClient();
}
