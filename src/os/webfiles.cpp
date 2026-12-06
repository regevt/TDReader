#include "webfiles.h"

#include <ESPmDNS.h>
#include <SD.h>
#include <WebServer.h>
#include <WiFi.h>
#include <esp_random.h>
#include <lvgl.h>

#include "net.h"
#include "storage.h"

namespace os::webfiles {

namespace {

constexpr const char *kUser = "tdeck";
constexpr const char *kHost = "tdeck";
constexpr uint32_t kIdleMs = 15 * 60 * 1000;

WebServer *server = nullptr;
String pass;
uint32_t lastRequest = 0;
File upload;
String uploadError;

// The page: plain HTML and JavaScript talking to the /api/ endpoints.
const char kPage[] PROGMEM = R"HTML(<!DOCTYPE html>
<html><head><meta charset="utf-8"><meta name="viewport" content="width=device-width,initial-scale=1">
<title>T-Deck files</title>
<style>
body{font-family:system-ui,sans-serif;max-width:760px;margin:0 auto;padding:12px;color:#111}
h1{font-size:1.3em;margin:.2em 0}
#path a{color:#06c;text-decoration:none}
table{width:100%;border-collapse:collapse;margin-top:8px}
td{padding:6px 4px;border-bottom:1px solid #ddd}
td.s{text-align:right;color:#666;white-space:nowrap}
td.a{text-align:right;white-space:nowrap}
td.n a{color:#111;text-decoration:none}
button{margin-left:4px;padding:4px 10px;border:1px solid #888;border-radius:6px;background:#f4f4f4;cursor:pointer}
.bar{display:flex;gap:8px;flex-wrap:wrap;align-items:center;margin:8px 0}
#msg{color:#555;min-height:1.2em}
#drop{border:2px dashed #aaa;border-radius:8px;padding:14px;text-align:center;color:#666}
#drop.on{border-color:#06c;color:#06c}
</style></head><body>
<h1>T-Deck SD card</h1>
<div id="path"></div>
<div class="bar"><button onclick="mkdir()">New folder</button>
<label><button onclick="document.getElementById('f').click()">Upload files</button></label>
<input type="file" id="f" multiple style="display:none" onchange="send(this.files)"><span id="usage"></span></div>
<div id="drop">Drop files here to upload them to this folder</div>
<div id="msg"></div>
<table id="list"></table>
<script>
let cwd='/';
const $=id=>document.getElementById(id);
const join=(d,n)=>(d.endsWith('/')?d:d+'/')+n;
const size=b=>b<1024?b+' B':b<1048576?(b/1024).toFixed(1)+' KB':(b/1048576).toFixed(1)+' MB';
const esc=s=>s.replace(/[&<>"']/g,c=>({'&':'&amp;','<':'&lt;','>':'&gt;','"':'&quot;',"'":'&#39;'}[c]));
async function api(path,opt){const r=await fetch(path,opt);if(!r.ok)throw new Error(await r.text()||r.status);return r;}
async function load(dir){
  cwd=dir;const r=await api('/api/list?path='+encodeURIComponent(dir));const items=await r.json();
  let crumbs='<a href="#" onclick="load(\'/\');return false">SD</a>',acc='';
  for(const p of dir.split('/').filter(x=>x)){acc+='/'+p;crumbs+=' / <a href="#" onclick="load(\''+esc(acc).replace(/'/g,"\\'")+'\');return false">'+esc(p)+'</a>';}
  $('path').innerHTML=crumbs;
  items.sort((a,b)=>(b.dir-a.dir)||a.name.localeCompare(b.name));
  let h='';
  if(dir!=='/')h+='<tr><td class="n" colspan="3"><a href="#" onclick="up();return false">&#8593; ..</a></td></tr>';
  for(const it of items){
    const full=join(dir,it.name),q=encodeURIComponent(full),j=JSON.stringify(full).replace(/"/g,'&quot;');
    h+='<tr><td class="n">'+(it.dir?'&#128193; <a href="#" onclick="load('+j+');return false">'+esc(it.name)+'</a>'
      :'<a href="/api/download?path='+q+'">'+esc(it.name)+'</a>')+'</td><td class="s">'+(it.dir?'':size(it.size))+
      '</td><td class="a"><button onclick="ren('+j+')">Rename</button><button onclick="del('+j+','+it.dir+')">Delete</button></td></tr>';
  }
  if(!items.length)h+='<tr><td colspan="3" style="color:#888">Empty folder</td></tr>';
  $('list').innerHTML=h;
  const u=await (await api('/api/info')).json();$('usage').textContent=size(u.used)+' used of '+size(u.total);
}
function up(){const p=cwd.replace(/\/[^\/]*$/,'');load(p||'/');}
async function mkdir(){const n=prompt('Folder name');if(!n)return;await api('/api/mkdir?path='+encodeURIComponent(join(cwd,n)),{method:'POST'});load(cwd);}
async function ren(p){const old=p.split('/').pop();const n=prompt('New name',old);if(!n||n===old)return;
  await api('/api/rename?from='+encodeURIComponent(p)+'&to='+encodeURIComponent(join(p.slice(0,p.lastIndexOf('/'))||'/',n)),{method:'POST'});load(cwd);}
async function del(p,dir){if(!confirm('Delete '+p+(dir?' and everything in it':'')+'?'))return;
  $('msg').textContent='Deleting...';await api('/api/delete?path='+encodeURIComponent(p),{method:'POST'});$('msg').textContent='';load(cwd);}
function send(files){
  const list=[...files];let i=0;
  const next=()=>{
    if(i>=list.length){$('msg').textContent=list.length+' file(s) uploaded.';load(cwd);return;}
    const f=list[i++],fd=new FormData();fd.append('file',f,f.name);
    const x=new XMLHttpRequest();x.open('POST','/api/upload?dir='+encodeURIComponent(cwd));
    x.upload.onprogress=e=>{$('msg').textContent='Uploading '+f.name+' ('+i+'/'+list.length+'): '+Math.round(e.loaded*100/e.total)+'%';};
    x.onload=()=>{if(x.status!==200){$('msg').textContent='Upload failed: '+x.responseText;return;}next();};
    x.onerror=()=>{$('msg').textContent='Upload failed (connection).';};
    x.send(fd);
  };next();
}
const d=$('drop');
d.ondragover=e=>{e.preventDefault();d.classList.add('on');};
d.ondragleave=()=>d.classList.remove('on');
d.ondrop=e=>{e.preventDefault();d.classList.remove('on');send(e.dataTransfer.files);};
load('/').catch(e=>$('msg').textContent=e.message);
</script></body></html>)HTML";

// Paths from the browser: absolute, no "..", no empty parts.
bool cleanPath(String p, String &out) {
    if (!p.startsWith("/")) return false;
    while (p.length() > 1 && p.endsWith("/")) p.remove(p.length() - 1);
    if (p.indexOf("/../") >= 0 || p.endsWith("/..") || p.indexOf("//") >= 0 || p.indexOf('\\') >= 0) return false;
    out = p;
    return true;
}

bool allowed() {
    lastRequest = millis();
    if (server->authenticate(kUser, pass.c_str())) return true;
    server->requestAuthentication(BASIC_AUTH, "T-Deck", "Password: see Settings on the device");
    return false;
}

bool cardReady() {
    if (storage::sdAvailable()) return true;
    server->send(503, "text/plain", "No SD card in the device");
    return false;
}

bool pathArg(const char *name, String &out) {
    if (cleanPath(server->arg(name), out)) return true;
    server->send(400, "text/plain", "Bad path");
    return false;
}

String jsonEscape(const String &s) {
    String o;
    for (size_t i = 0; i < s.length(); i++) {
        const char c = s[i];
        if (c == '"' || c == '\\') o += '\\';
        if ((uint8_t)c < 0x20) continue;
        o += c;
    }
    return o;
}

void onPage() {
    if (!allowed()) return;
    server->send_P(200, "text/html", kPage);
}

void onList() {
    String path;
    if (!allowed() || !cardReady() || !pathArg("path", path)) return;
    File dir = SD.open(path);
    if (!dir || !dir.isDirectory()) {
        server->send(404, "text/plain", "Not a folder");
        return;
    }
    // Stream the JSON: folders can be long.
    server->setContentLength(CONTENT_LENGTH_UNKNOWN);
    server->send(200, "application/json", "[");
    bool first = true;
    for (File f = dir.openNextFile(); f; f = dir.openNextFile()) {
        String name = f.name();
        name = name.substring(name.lastIndexOf('/') + 1);
        String item = String(first ? "" : ",") + "{\"name\":\"" + jsonEscape(name) + "\",\"dir\":" +
                      (f.isDirectory() ? "true" : "false") + ",\"size\":" + String((uint32_t)f.size()) + "}";
        server->sendContent(item);
        first = false;
    }
    server->sendContent("]");
    server->sendContent("");
}

void onInfo() {
    if (!allowed() || !cardReady()) return;
    server->send(200, "application/json",
                 "{\"used\":" + String((double)SD.usedBytes(), 0) + ",\"total\":" + String((double)SD.totalBytes(), 0) + "}");
}

void onDownload() {
    String path;
    if (!allowed() || !cardReady() || !pathArg("path", path)) return;
    File f = SD.open(path);
    if (!f || f.isDirectory()) {
        server->send(404, "text/plain", "Not found");
        return;
    }
    const String name = path.substring(path.lastIndexOf('/') + 1);
    server->sendHeader("Content-Disposition", "attachment; filename=\"" + name + "\"");
    server->streamFile(f, "application/octet-stream");
    f.close();
}

void onMkdir() {
    String path;
    if (!allowed() || !cardReady() || !pathArg("path", path)) return;
    if (SD.mkdir(path)) server->send(200, "text/plain", "ok");
    else server->send(500, "text/plain", "Could not create the folder");
}

void onRename() {
    String from, to;
    if (!allowed() || !cardReady() || !pathArg("from", from) || !pathArg("to", to)) return;
    if (SD.exists(to)) {
        server->send(409, "text/plain", "That name is taken");
        return;
    }
    if (SD.rename(from, to)) server->send(200, "text/plain", "ok");
    else server->send(500, "text/plain", "Could not rename");
}

bool removeAll(const String &path) {
    File f = SD.open(path);
    if (!f) return false;
    if (!f.isDirectory()) {
        f.close();
        return SD.remove(path);
    }
    std::vector<String> children;
    for (File c = f.openNextFile(); c; c = f.openNextFile()) {
        String name = c.name();
        children.push_back(path + "/" + name.substring(name.lastIndexOf('/') + 1));
    }
    f.close();
    for (const String &c : children)
        if (!removeAll(c)) return false;
    return SD.rmdir(path);
}

void onDelete() {
    String path;
    if (!allowed() || !cardReady() || !pathArg("path", path)) return;
    if (path == "/") {
        server->send(400, "text/plain", "Not the whole card");
        return;
    }
    if (removeAll(path)) server->send(200, "text/plain", "ok");
    else server->send(500, "text/plain", "Could not delete everything");
}

// Upload: the file arrives in pieces (the handler runs once per piece).
void onUploadData() {
    HTTPUpload &u = server->upload();
    if (u.status == UPLOAD_FILE_START) {
        uploadError = "";
        String dir, path;
        if (!server->authenticate(kUser, pass.c_str())) {
            uploadError = "Not allowed";
            return;
        }
        String name = u.filename;
        name = name.substring(name.lastIndexOf('/') + 1);
        if (!storage::sdAvailable() || !cleanPath(server->arg("dir"), dir) || name.isEmpty() || name == "." ||
            name == ".." || !cleanPath((dir == "/" ? "" : dir) + "/" + name, path)) {
            uploadError = "Bad path or no SD card";
            return;
        }
        upload = SD.open(path, FILE_WRITE);
        if (!upload) uploadError = "Could not create the file";
        Serial.printf("webfiles: upload %s\n", path.c_str());
    } else if (u.status == UPLOAD_FILE_WRITE) {
        if (upload && upload.write(u.buf, u.currentSize) != u.currentSize) {
            uploadError = "Write failed (card full?)";
            upload.close();
        }
    } else if (u.status == UPLOAD_FILE_END || u.status == UPLOAD_FILE_ABORTED) {
        if (upload) upload.close();
        if (u.status == UPLOAD_FILE_ABORTED) uploadError = "Upload aborted";
    }
    lastRequest = millis();
}

void onUploadDone() {
    if (!allowed()) return;
    if (uploadError.length()) server->send(500, "text/plain", uploadError);
    else server->send(200, "text/plain", "ok");
}

}  // namespace

bool start() {
    if (server) return true;
    if (!net::connected()) return false;
    char buf[8];
    snprintf(buf, sizeof buf, "%06lu", (unsigned long)(esp_random() % 1000000));
    pass = buf;
    server = new WebServer(80);
    server->on("/", HTTP_GET, onPage);
    server->on("/api/list", HTTP_GET, onList);
    server->on("/api/info", HTTP_GET, onInfo);
    server->on("/api/download", HTTP_GET, onDownload);
    server->on("/api/mkdir", HTTP_POST, onMkdir);
    server->on("/api/rename", HTTP_POST, onRename);
    server->on("/api/delete", HTTP_POST, onDelete);
    server->on("/api/upload", HTTP_POST, onUploadDone, onUploadData);
    server->begin();
    if (MDNS.begin(kHost)) MDNS.addService("http", "tcp", 80);
    lastRequest = millis();
    net::acquire();  // keeps Wi-Fi up after Settings closes
    Serial.printf("webfiles: on at %s\n", ip().c_str());
    return true;
}

void stop() {
    if (!server) return;
    server->stop();
    delete server;
    server = nullptr;
    MDNS.end();
    if (upload) upload.close();
    net::release();
    Serial.println("webfiles: off");
}

bool active() { return server != nullptr; }

void loop() {
    if (!server) return;
    if (!net::connected() || millis() - lastRequest > kIdleMs) {
        stop();
        return;
    }
    server->handleClient();
    static uint32_t lastKeepAwake = 0;
    if (millis() - lastKeepAwake > 5000) {  // no sleep while it runs (sleep turns Wi-Fi off)
        lastKeepAwake = millis();
        lv_disp_trig_activity(nullptr);
    }
}

String address() { return String("http://") + kHost + ".local"; }
String ip() { return "http://" + WiFi.localIP().toString(); }
String password() { return pass; }

}  // namespace os::webfiles
