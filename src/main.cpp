#include <Arduino.h>
#include <WiFi.h>
#include <ESPmDNS.h>
#include <WiFiUdp.h>
#include <ArduinoOTA.h>
#include <WebServer.h>
#include <Update.h>
#include <LittleFS.h>
#include <WiFiManager.h>

// WiFiManager will handle credentials automatically

// OTA settings
const char* otaHostname = "printer";
const char* otaPassword = "admin";

// UART pins for Ender3 communication (ESP32-C3 to ATmega1284P)
#define UART_TX_PIN 21  // ESP32 TX -> Ender3 RX
#define UART_RX_PIN 20  // ESP32 RX -> Ender3 TX
#define UART_BAUD 115200

// Web server on port 80
WebServer server(80);

// G-code file upload buffer
String uploadedFileName = "";
bool uploadingGcode = false;
File uploadFile; // Global file handle for uploads to LittleFS
String lineBuffer = ""; // Bufor dla parsowania linii podczas uploadu

// Print streaming state
bool isPrinting = false;
String printingFileName = "";
File printFile;
unsigned long totalLines = 0;
unsigned long currentLine = 0;
unsigned long printStartTime = 0;
bool printPaused = false;
float currentZ = 0.0;
float layerHeight = 0.0;
int currentLayer = 0;
float bedTemp = 0.0;
float bedTarget = 0.0;
float nozzleTemp = 0.0;
float nozzleTarget = 0.0;

// Forward declarations
void handleDownloadFile();
void handleDeleteFile();
void handleStorageInfo();
void handleStartPrint();
void handlePrintStatus();
void handlePausePrint();
void handleStopPrint();
void handleMoveAxis();
void handleSetTemp();
void handleGetTemp();
void handleRestartPrinter();

// Log buffer dla debugowania (ostatnie 50 linii)
String debugLog = "";
int debugLogLines = 0;
const int MAX_LOG_LINES = 50;

void addToLog(String msg) {
  debugLog += msg + "\n";
  debugLogLines++;
  
  // Ogranicz do ostatnich 50 linii
  if(debugLogLines > MAX_LOG_LINES) {
    int firstNewline = debugLog.indexOf('\n');
    if(firstNewline > 0) {
      debugLog = debugLog.substring(firstNewline + 1);
      debugLogLines--;
    }
  }
}

// HTML page
const char* mainPage = R"rawliteral(
<!DOCTYPE html>
<html>
<head>
  <meta name="viewport" content="width=device-width, initial-scale=1">
  <title>Ender3 Web Controller</title>
  <style>
    body {font-family:Arial;text-align:center;margin:20px;background:#1a1a1a;color:white;}
    .container{max-width:800px;margin:0 auto;padding:20px;background:#2a2a2a;border-radius:10px;}
    h1{color:#4CAF50;}
    h2{color:#888;margin-top:30px;}
    .info{background:#333;padding:15px;border-radius:5px;margin:20px 0;text-align:left;}
    .upload-section{margin:20px 0;padding:20px;background:#333;border-radius:5px;}
    .gcode-section{margin:20px 0;padding:20px;background:#333;border-radius:5px;}
    input[type="file"]{margin:10px 0;padding:10px;background:#444;color:white;border:none;border-radius:5px;width:100%;}
    input[type="text"]{margin:10px 0;padding:10px;background:#444;color:white;border:1px solid #555;border-radius:5px;width:80%;font-family:monospace;}
    button{background-color:#4CAF50;border:none;color:white;padding:15px 32px;font-size:16px;margin:10px;cursor:pointer;border-radius:5px;min-width:200px;}
    button:hover{background-color:#45a049;}
    button:disabled{background-color:#666;cursor:not-allowed;}
    .btn-danger{background-color:#f44336;}
    .btn-danger:hover{background-color:#da190b;}
    .btn-blue{background-color:#2196F3;}
    .btn-blue:hover{background-color:#0b7dda;}
    .progress{width:100%;height:30px;background:#444;border-radius:5px;margin:10px 0;overflow:hidden;display:none;}
    .progress-bar{height:100%;background:#4CAF50;width:0%;transition:width 0.3s;text-align:center;line-height:30px;color:white;}
    .status{margin:10px 0;padding:10px;border-radius:5px;display:none;}
    .status.success{background:#4CAF50;display:block;}
    .status.error{background:#f44336;display:block;}
    .status.info{background:#2196F3;display:block;}
    .console{background:#000;color:#0f0;font-family:monospace;padding:15px;border-radius:5px;text-align:left;height:200px;overflow-y:auto;margin:10px 0;font-size:12px;}
    .file-list{text-align:left;max-height:300px;overflow-y:auto;}
    .file-item{padding:10px;margin:5px 0;background:#444;border-radius:5px;display:flex;justify-content:space-between;align-items:center;}
    .file-item:hover{background:#555;}
  </style>
</head>
<body>
  <div class="container">
    <h1>Ender3 Web Controller</h1>

    <div class="info">
      <b>Device Information:</b><br>
      ESP32-C3: <span id="hostname">--</span><br>
      IP: <span id="ip">--</span><br>
      Uptime: <span id="uptime">--</span><br>
      Status: <span id="printerstatus">Ready</span>
    </div>
    
    <h2>Upload G-code File</h2>
    <div class="upload-section">
      <p style="color:#888;">Files are stored in ESP32 flash memory. Download them to your computer, then copy to printer SD card manually.</p>
      <form id="uploadForm">
        <input type="file" id="gcodeFile" accept=".gcode,.g,.gco" required><br>
        <button type="submit" id="uploadBtn">Upload to SD Card</button>
      </form>
      
      <div class="progress" id="progressContainer">
        <div class="progress-bar" id="progressBar">0%</div>
      </div>
      
      <div class="status" id="status"></div>
    </div>
    
    <h2>Stored Files (ESP32 Flash)</h2>
    <div class="gcode-section">
      <div id="storageInfo" style="margin-bottom:10px;padding:10px;background:#444;border-radius:5px;"></div>
      <button class="btn-blue" onclick="listFiles()">Refresh File List</button>
      <div class="file-list" id="fileList">
        <div style="color:#888;">Click "Refresh" to load files</div>
      </div>
    </div>
    
    <h2>Print Control</h2>
    <div class="gcode-section">
      <button onclick="pausePrint()" class="btn-blue">Pause/Resume Print</button>
      <button onclick="stopPrint()" class="btn-danger">Stop Print</button>
      <div id="printDetails" style="margin-top:15px;padding:10px;background:#444;border-radius:5px;font-size:14px;line-height:1.8;"></div>
    </div>
    
    <h2>Temperature Control</h2>
    <div class="gcode-section">
      <div style="display:grid;grid-template-columns:1fr 1fr;gap:15px;">
        <div>
          <h3 style="margin-top:0;">Nozzle</h3>
          <div id="nozzleTemp" style="font-size:20px;color:#0f0;margin:10px 0;">-- °C</div>
          <input type="number" id="nozzleTarget" placeholder="Target (°C)" style="width:100%;padding:8px;margin-bottom:5px;">
          <button class="btn-blue" onclick="setNozzleTemp()">Set Nozzle</button>
          <button class="btn-blue" onclick="setNozzleTemp(200)">Preheat (200°C)</button>
          <button class="btn-danger" onclick="setNozzleTemp(0)">Cool Down</button>
        </div>
        <div>
          <h3 style="margin-top:0;">Bed</h3>
          <div id="bedTemp" style="font-size:20px;color:#0f0;margin:10px 0;">-- °C</div>
          <input type="number" id="bedTarget" placeholder="Target (°C)" style="width:100%;padding:8px;margin-bottom:5px;">
          <button class="btn-blue" onclick="setBedTemp()">Set Bed</button>
          <button class="btn-blue" onclick="setBedTemp(60)">Preheat (60°C)</button>
          <button class="btn-danger" onclick="setBedTemp(0)">Cool Down</button>
        </div>
      </div>
      <button onclick="updateTemp()" class="btn-blue" style="width:100%;margin-top:10px;">Refresh Temperature</button>
    </div>
    
    <h2>Axis Control</h2>
    <div class="gcode-section">
      <div style="text-align:center;margin-bottom:15px;">
        <h3 style="margin:5px 0;">Z Axis</h3>
        <button onclick="moveAxis('Z',10)" class="btn-blue">Z +10</button>
        <button onclick="moveAxis('Z',1)" class="btn-blue">Z +1</button>
        <button onclick="moveAxis('Z',0.1)" class="btn-blue">Z +0.1</button><br>
        <button onclick="moveAxis('Z',-0.1)" class="btn-blue">Z -0.1</button>
        <button onclick="moveAxis('Z',-1)" class="btn-blue">Z -1</button>
        <button onclick="moveAxis('Z',-10)" class="btn-blue">Z -10</button>
      </div>
      <div style="display:grid;grid-template-columns:1fr 1fr;gap:15px;margin-bottom:15px;">
        <div style="text-align:center;">
          <h3 style="margin:5px 0;">X Axis</h3>
          <button onclick="moveAxis('X',10)" class="btn-blue">X +10</button>
          <button onclick="moveAxis('X',1)" class="btn-blue">X +1</button><br>
          <button onclick="moveAxis('X',-1)" class="btn-blue">X -1</button>
          <button onclick="moveAxis('X',-10)" class="btn-blue">X -10</button>
        </div>
        <div style="text-align:center;">
          <h3 style="margin:5px 0;">Y Axis</h3>
          <button onclick="moveAxis('Y',10)" class="btn-blue">Y +10</button>
          <button onclick="moveAxis('Y',1)" class="btn-blue">Y +1</button><br>
          <button onclick="moveAxis('Y',-1)" class="btn-blue">Y -1</button>
          <button onclick="moveAxis('Y',-10)" class="btn-blue">Y -10</button>
        </div>
      </div>
      <button onclick="homeAll()" class="btn-blue" style="width:100%;">Home All Axes</button>
      <button onclick="disableMotors()" class="btn-danger" style="width:100%;margin-top:5px;">Disable Motors</button>
    </div>
    
    <h2>Manual G-code</h2>
    <div class="gcode-section">
      <input type="text" id="gcodeCommand" placeholder="G-code command (e.g., M105)">
      <button class="btn-blue" onclick="sendCommand()" id="sendBtn">Send</button><br>
      <button onclick="sendGcode('M105')" id="tempBtn">Temperature</button>
      <button onclick="sendGcode('M20')" id="listBtn">List Files</button>
      <button class="btn-danger" onclick="sendGcode('M524')" id="abortBtn">Abort Print</button>
      
      <div class="console" id="console">
        <div style="color:#888;">Console output...</div>
      </div>
    </div>
    
    <h2>System</h2>
    <div class="upload-section">
      <button class="btn-blue" onclick="viewLogs()">View Debug Logs</button>
      <button class="btn-blue" onclick="testUART()">Test UART Connection</button>
      <button class="btn-blue" onclick="reinitUART()">Re-init UART</button>
      <button class="btn-danger" onclick="resetWiFi()">Reset WiFi Settings</button>
      <button class="btn-danger" onclick="restartPrinter()">Reset UART Connection</button>
      <button class="btn-danger" onclick="restartESP()">Restart ESP32</button>
    </div>
  </div>
  
  <script>
    function viewLogs(){
      fetch('/get-logs').then(r=>r.text()).then(logs=>{
        const consoleDiv=document.getElementById('console');
        consoleDiv.innerHTML='<pre style="color:#0f0;text-align:left;white-space:pre-wrap;">'+logs+'</pre>';
      });
    }
    
    function testUART(){
      addConsole('Testing UART connection...');
      fetch('/test-uart').then(r=>r.text()).then(result=>{
        addConsole(result);
      });
    }
    
    function reinitUART(){
      addConsole('Re-initializing UART...');
      fetch('/reinit-uart').then(r=>r.text()).then(result=>{
        addConsole(result);
      });
    }
    
    function updateInfo(){
      fetch('/status').then(r=>r.json()).then(data=>{
        document.getElementById('hostname').innerText=data.hostname;
        document.getElementById('ip').innerText=data.ip;
        document.getElementById('uptime').innerText=data.uptime;
        document.getElementById('printerstatus').innerText=data.printerStatus;
      }).catch(()=>{});
    }
    
    document.getElementById('uploadForm').addEventListener('submit',function(e){
      e.preventDefault();
      const fileInput=document.getElementById('gcodeFile');
      const file=fileInput.files[0];
      if(!file){showStatus('Select a file','error');return;}
      
      const formData=new FormData();
      formData.append('gcode',file);
      
      const uploadBtn=document.getElementById('uploadBtn');
      const progressContainer=document.getElementById('progressContainer');
      const progressBar=document.getElementById('progressBar');
      
      uploadBtn.disabled=true;
      progressContainer.style.display='block';
      hideStatus();
      
      const xhr=new XMLHttpRequest();
      xhr.upload.addEventListener('progress',function(e){
        if(e.lengthComputable){
          const percent=Math.round((e.loaded/e.total)*100);
          progressBar.style.width=percent+'%';
          progressBar.innerText=percent+'%';
        }
      });
      
      xhr.addEventListener('load',function(){
        if(xhr.status===200){
          progressBar.style.width='100%';
          progressBar.innerText='100%';
          showStatus('Uploaded to SD!','success');
          uploadBtn.disabled=false;
          fileInput.value='';
          setTimeout(()=>{
            progressContainer.style.display='none';
            progressBar.style.width='0%';
            listFiles();
          },2000);
        }else{
          showStatus('Upload failed: '+xhr.responseText,'error');
          uploadBtn.disabled=false;
        }
      });
      
      xhr.addEventListener('error',function(){
        showStatus('Network error','error');
        uploadBtn.disabled=false;
      });
      
      xhr.open('POST','/upload-gcode',true);
      xhr.send(formData);
    });
    
    function sendCommand(){
      const cmd=document.getElementById('gcodeCommand').value;
      if(cmd.trim()){
        sendGcode(cmd);
        document.getElementById('gcodeCommand').value='';
      }
    }
    
    function sendGcode(command){
      fetch('/send-gcode?cmd='+encodeURIComponent(command))
        .then(r=>r.text())
        .then(response=>{
          addConsoleLog('> '+command);
          addConsoleLog(response);
        })
        .catch(err=>{addConsoleLog('Error: '+err);});
    }
    
    function listFiles(){
      showStatus('Loading...','info');
      
      // Load storage info
      fetch('/storage-info')
        .then(r=>r.json())
        .then(data=>{
          const storageDiv=document.getElementById('storageInfo');
          const usedPercent = ((data.used/data.total)*100).toFixed(1);
          storageDiv.innerHTML='<b>Storage:</b> '+data.usedKB+' KB / '+data.totalKB+' KB used ('+usedPercent+'%) | '+data.freeKB+' KB free';
        })
        .catch(err=>{console.log('Storage info error:',err);});
      
      // Load file list
      fetch('/list-files')
        .then(r=>r.json())
        .then(data=>{
          const fileList=document.getElementById('fileList');
          if(data.files&&data.files.length>0){
            fileList.innerHTML='';
            data.files.forEach(file=>{
              const div=document.createElement('div');
              div.className='file-item';
              const sizeKB = (file.size/1024).toFixed(1);
              div.innerHTML='<span>'+file.name+' <small>('+sizeKB+' KB)</small></span>'+
                '<div>'+
                '<button onclick="startPrint(\''+file.name+'\')">Print</button> '+
                '<button class="btn-blue" onclick="downloadFile(\''+file.name+'\')">Download</button> '+
                '<button class="btn-danger" onclick="deleteFile(\''+file.name+'\')">Delete</button>'+
                '</div>';
              fileList.appendChild(div);
            });
            hideStatus();
          }else{
            fileList.innerHTML='<div style="color:#888;">No files</div>';
            showStatus('No files found','info');
          }
        })
        .catch(err=>{showStatus('Failed: '+err,'error');});
    }
    
    function downloadFile(filename){
      window.location.href = '/download?file='+encodeURIComponent(filename);
      showStatus('Downloading: '+filename,'success');
    }
    
    function deleteFile(filename){
      if(confirm('Delete file: '+filename+'?')){
        fetch('/delete?file='+encodeURIComponent(filename))
          .then(r=>r.text())
          .then(response=>{
            showStatus('Deleted: '+filename,'success');
            addConsoleLog('Deleted: '+filename);
            setTimeout(listFiles, 500);
          })
          .catch(err=>{showStatus('Failed: '+err,'error');});
      }
    }
    
    function startPrint(filename){
      if(confirm('Start printing: '+filename+'?')){
        fetch('/start-print?file='+encodeURIComponent(filename))
          .then(r=>r.text())
          .then(response=>{
            showStatus('Print started: '+filename,'success');
            addConsoleLog('Print started: '+filename);
            startPrintMonitor();
          })
          .catch(err=>{showStatus('Failed: '+err,'error');});
      }
    }
    
    function startPrintMonitor(){
      if(window.printMonitorInterval) clearInterval(window.printMonitorInterval);
      window.printMonitorInterval = setInterval(updatePrintStatus, 2000);
      updatePrintStatus();
    }
    
    function updatePrintStatus(){
      fetch('/print-status')
        .then(r=>r.json())
        .then(data=>{
          if(data.printing){
            const status = data.paused ? 'PAUSED' : 'PRINTING';
            document.getElementById('printerstatus').innerHTML = 
              status + ': ' + data.filename + ' (' + data.progress + '% - ' + 
              data.currentLine + '/' + data.totalLines + ' lines)';
            
            // Update detailed print info
            let details = '<strong>File:</strong> ' + data.filename + '<br>';
            details += '<strong>Progress:</strong> ' + data.progress + '% (' + data.currentLine + '/' + data.totalLines + ' lines)<br>';
            details += '<strong>Z Height:</strong> ' + data.zHeight.toFixed(2) + ' mm<br>';
            details += '<strong>Layer:</strong> ' + data.currentLayer + '<br>';
            details += '<strong>Elapsed:</strong> ' + formatTime(data.elapsedSeconds) + '<br>';
            if(data.estimatedRemaining > 0){
              details += '<strong>Est. Remaining:</strong> ' + formatTime(data.estimatedRemaining) + '<br>';
            }
            details += '<strong>Bed:</strong> ' + data.bedTemp.toFixed(1) + '/' + data.bedTarget.toFixed(0) + '°C | ';
            details += '<strong>Nozzle:</strong> ' + data.nozzleTemp.toFixed(1) + '/' + data.nozzleTarget.toFixed(0) + '°C';
            document.getElementById('printDetails').innerHTML = details;
            
            // Update temperature displays
            document.getElementById('nozzleTemp').innerHTML = data.nozzleTemp.toFixed(1) + ' / ' + data.nozzleTarget.toFixed(0) + ' °C';
            document.getElementById('bedTemp').innerHTML = data.bedTemp.toFixed(1) + ' / ' + data.bedTarget.toFixed(0) + ' °C';
            
            // Disable ONLY manual G-code controls during printing
            document.getElementById('gcodeCommand').disabled = true;
            document.getElementById('sendBtn').disabled = true;
            document.getElementById('tempBtn').disabled = true;
            document.getElementById('listBtn').disabled = true;
            // Keep axis controls and temp controls ENABLED
          } else {
            document.getElementById('printerstatus').textContent = 'Ready';
            document.getElementById('printDetails').innerHTML = '<span style="color:#888;">No active print</span>';
            
            // Re-enable manual controls
            document.getElementById('gcodeCommand').disabled = false;
            document.getElementById('sendBtn').disabled = false;
            document.getElementById('tempBtn').disabled = false;
            document.getElementById('listBtn').disabled = false;
            
            if(window.printMonitorInterval){
              clearInterval(window.printMonitorInterval);
              window.printMonitorInterval = null;
            }
          }
        })
        .catch(err=>{console.log('Print status error:',err);});
    }
    
    function formatTime(seconds){
      const h = Math.floor(seconds / 3600);
      const m = Math.floor((seconds % 3600) / 60);
      const s = Math.floor(seconds % 60);
      return h + 'h ' + m + 'm ' + s + 's';
    }
    
    function pausePrint(){
      fetch('/pause-print')
        .then(r=>r.text())
        .then(response=>{
          showStatus(response,'info');
          addConsoleLog(response);
        })
        .catch(err=>{showStatus('Failed: '+err,'error');});
    }
    
    function stopPrint(){
      if(confirm('Stop current print?')){
        fetch('/stop-print')
          .then(r=>r.text())
          .then(response=>{
            showStatus(response,'info');
            addConsoleLog(response);
          })
          .catch(err=>{showStatus('Failed: '+err,'error');});
      }
    }
    
    function printFile(filename){
      if(confirm('Start printing: '+filename+'?')){
        fetch('/print-file?file='+encodeURIComponent(filename))
          .then(r=>r.text())
          .then(response=>{
            showStatus('Print started: '+filename,'success');
            addConsoleLog('Print started: '+filename);
            addConsoleLog(response);
          })
          .catch(err=>{showStatus('Failed: '+err,'error');});
      }
    }
    
    function addConsoleLog(message){
      const console=document.getElementById('console');
      const line=document.createElement('div');
      line.textContent=new Date().toLocaleTimeString()+' '+message;
      console.appendChild(line);
      console.scrollTop=console.scrollHeight;
    }
    
    function showStatus(message,type){
      const status=document.getElementById('status');
      status.innerText=message;
      status.className='status '+type;
    }
    
    function hideStatus(){
      document.getElementById('status').style.display='none';
    }
    
    function restartESP(){
      if(confirm('Restart ESP32?')){
        fetch('/restart').then(()=>{
          showStatus('Restarting...','success');
          setTimeout(()=>{window.location.reload();},5000);
        });
      }
    }
    
    function resetWiFi(){
      if(confirm('Reset WiFi settings? ESP32 will create config portal \"Ender3-Config\" on next boot.')){
        fetch('/reset-wifi').then(r=>r.text()).then(result=>{
          alert(result);
          setTimeout(()=>{
            if(confirm('Restart ESP32 now to enter config mode?')){
              restartESP();
            }
          }, 1000);
        });
      }
    }
    
    function moveAxis(axis, distance){
      fetch('/move-axis?axis=' + axis + '&distance=' + distance)
        .then(r=>r.text())
        .then(result=>{
          addConsoleLog('Move ' + axis + ' ' + (distance > 0 ? '+' : '') + distance + ': ' + result);
        });
    }
    
    function homeAll(){
      if(confirm('Home all axes?')){
        sendGcode('G28');
      }
    }
    
    function disableMotors(){
      if(confirm('Disable stepper motors?')){
        sendGcode('M84');
      }
    }
    
    function restartPrinter(){
      if(confirm('Reset UART connection? This will re-initialize communication with printer.')){
        addConsole('Attempting printer restart...');
        fetch('/restart-printer')
          .then(r=>r.text())
          .then(result=>{
            addConsole(result);
            addConsole('Wait 10 seconds for printer to boot...');
          });
      }
    }
    
    function setNozzleTemp(temp){
      if(temp === undefined){
        temp = document.getElementById('nozzleTarget').value;
      }
      if(temp === '' || temp < 0) return;
      fetch('/set-temp?type=nozzle&temp=' + temp)
        .then(r=>r.text())
        .then(result=>{
          addConsoleLog('Set nozzle: ' + result);
          setTimeout(updateTemp, 1000);
        });
    }
    
    function setBedTemp(temp){
      if(temp === undefined){
        temp = document.getElementById('bedTarget').value;
      }
      if(temp === '' || temp < 0) return;
      fetch('/set-temp?type=bed&temp=' + temp)
        .then(r=>r.text())
        .then(result=>{
          addConsoleLog('Set bed: ' + result);
          setTimeout(updateTemp, 1000);
        });
    }
    
    function updateTemp(){
      fetch('/get-temp')
        .then(r=>r.json())
        .then(data=>{
          document.getElementById('nozzleTemp').innerHTML = data.nozzle.toFixed(1) + ' / ' + data.nozzleTarget.toFixed(0) + ' °C';
          document.getElementById('bedTemp').innerHTML = data.bed.toFixed(1) + ' / ' + data.bedTarget.toFixed(0) + ' °C';
        });
    }
    
    // Auto-update temperature every 5 seconds (only when NOT printing)
    setInterval(function(){
      fetch('/print-status')
        .then(r=>r.json())
        .then(data=>{
          if(!data.printing){
            updateTemp();
          }
        });
    }, 5000);
    updateTemp();
    
    document.getElementById('gcodeCommand').addEventListener('keypress',function(e){
      if(e.key==='Enter')sendCommand();
    });
    
    updateInfo();
    listFiles();
    setInterval(updateInfo,5000);
  </script>
</body>
</html>
)rawliteral";

String sendToPrinter(String command){
  String logMsg = ">> " + command;
  Serial.println(logMsg);
  addToLog(logMsg);
  
  Serial1.println(command);
  
  // Extend timeout for long commands
  unsigned long timeout = 3000;
  if(command.startsWith("G28") || command.startsWith("G29")){
    timeout = 60000; // 60 seconds for homing/bed leveling
  }
  // M109 (heat and wait nozzle) and M190 (heat and wait bed) can take minutes
  if(command.startsWith("M109") || command.startsWith("M190")){
    timeout = 300000; // 5 minutes for heating
  }
  
  unsigned long start=millis();
  String response="";
  bool gotOk = false;
  
  while(millis()-start<timeout && !gotOk){
    if(Serial1.available()){
      char c=Serial1.read();
      response+=c;
      Serial.write(c); // Echo do Serial monitora
      
      // Sprawdź czy mamy "ok" na końcu linii
      if(response.endsWith("ok\n") || response.endsWith("ok\r\n")){
        gotOk = true;
        break;
      }
      
      // Jeśli mamy "error" to też kończymy
      if(response.endsWith("error\n") || response.endsWith("error\r\n")){
        gotOk = true;
        break;
      }
    }
    delay(10);
  }
  
  String respLog = "<< " + (response.length()>0 ? response : "No response");
  Serial.println(respLog);
  addToLog(respLog);
  
  return response.length()>0?response:"No response";
}

void handleRoot(){
  server.send(200,"text/html",mainPage);
}

void handleStatus(){
  String json="{";
  json+="\"hostname\":\""+String(otaHostname)+"\",";
  json+="\"ip\":\""+WiFi.localIP().toString()+"\",";
  json+="\"uptime\":\""+String(millis()/1000)+"s\",";
  json+="\"printerStatus\":\"Ready\"";
  json+="}";
  server.send(200,"application/json",json);
}

// Global variable for file upload

void handleUploadGcode(){
  HTTPUpload& upload = server.upload();
  
  if(upload.status == UPLOAD_FILE_START){
    uploadingGcode = true;
    uploadedFileName = upload.filename;
    
    // Sanitize filename - remove path separators
    uploadedFileName.replace("/", "_");
    uploadedFileName.replace("\\", "_");
    
    String filepath = "/gcode/" + uploadedFileName;
    addToLog("[UPLOAD] Starting: " + uploadedFileName);
    
    // Create /gcode directory if it doesn't exist
    if(!LittleFS.exists("/gcode")){
      LittleFS.mkdir("/gcode");
      addToLog("[INFO] Created /gcode directory");
    }
    
    // Open file for writing
    uploadFile = LittleFS.open(filepath, "w");
    if(!uploadFile){
      addToLog("[ERROR] Failed to create file: " + filepath);
      uploadingGcode = false;
      return;
    }
    addToLog("[INFO] File opened for writing");
  }
  else if(upload.status == UPLOAD_FILE_WRITE){
    // Write data to file
    if(uploadFile){
      size_t written = uploadFile.write(upload.buf, upload.currentSize);
      if(written != upload.currentSize){
        addToLog("[ERROR] Write failed: " + String(written) + "/" + String(upload.currentSize) + " bytes");
      }
    }
  }
  else if(upload.status == UPLOAD_FILE_END){
    if(uploadFile){
      uploadFile.close();
      addToLog("[SUCCESS] File saved: " + uploadedFileName + " (" + String(upload.totalSize) + " bytes)");
      
      // Show storage info
      size_t totalBytes = LittleFS.totalBytes();
      size_t usedBytes = LittleFS.usedBytes();
      addToLog("[INFO] Storage: " + String(usedBytes/1024) + " KB / " + String(totalBytes/1024) + " KB used");
    }
    uploadingGcode = false;
  }
  else if(upload.status == UPLOAD_FILE_ABORTED){
    if(uploadFile){
      uploadFile.close();
    }
    addToLog("[ERROR] Upload aborted");
    uploadingGcode = false;
  }
}

void handleUploadGcodeDone(){
  if(uploadingGcode){
    server.send(500,"text/plain","Upload still in progress...");
  }else{
    String msg = "Upload complete: " + uploadedFileName + "\n";
    msg += "Check Serial Monitor or web console for M28/M29 responses.\n";
    msg += "File should appear in SD card list.";
    server.send(200,"text/plain",msg);
  }
}

void handleSendGcode(){
  if(server.hasArg("cmd")){
    String cmd=server.arg("cmd");
    String response=sendToPrinter(cmd);
    server.send(200,"text/plain",response);
  }else{
    server.send(400,"text/plain","Missing cmd");
  }
}

void handleListFiles(){
  String json = "{\"files\":[";
  bool firstFile = true;
  
  // Open /gcode directory
  File root = LittleFS.open("/gcode");
  if(!root || !root.isDirectory()){
    json += "]}";
    server.send(200, "application/json", json);
    return;
  }
  
  // List all files in directory
  File file = root.openNextFile();
  while(file){
    if(!file.isDirectory()){
      String filename = String(file.name());
      // Remove /gcode/ prefix if present
      if(filename.startsWith("/gcode/")){
        filename = filename.substring(7);
      }
      
      if(!firstFile) json += ",";
      json += "{";
      json += "\"name\":\"" + filename + "\",";
      json += "\"size\":" + String(file.size());
      json += "}";
      firstFile = false;
    }
    file = root.openNextFile();
  }
  
  json += "]}";
  server.send(200, "application/json", json);
}


void handlePrintFile(){
  if(server.hasArg("file")){
    String filename=server.arg("file");
    String response=sendToPrinter("M23 "+filename);
    delay(100);
    response+=sendToPrinter("M24");
    server.send(200,"text/plain",response);
  }else{
    server.send(400,"text/plain","Missing file");
  }
}

void handleRestart(){
  server.send(200,"text/plain","Restarting...");
  delay(500);
  ESP.restart();
}

void handleResetWiFi(){
  WiFiManager wifiManager;
  wifiManager.resetSettings();
  addToLog("[SYSTEM] WiFi settings cleared");
  server.send(200, "text/plain", "WiFi settings cleared! Restart ESP32 to enter config mode.");
}

void handleGetLogs(){
  server.send(200,"text/plain",debugLog);
}

void handleReinitUART(){
  String result = "Re-initializing UART...\n";
  
  // Zamknij UART
  Serial1.end();
  delay(500);
  
  // Wyczyść bufory
  while(Serial1.available()) Serial1.read();
  
  // Reinicjalizuj z oryginalną prędkością
  Serial1.begin(UART_BAUD, SERIAL_8N1, UART_RX_PIN, UART_TX_PIN);
  delay(1000);
  
  result += "UART restarted at " + String(UART_BAUD) + " baud\n";
  result += "Testing with M105...\n\n";
  
  // Test prostej komendy
  Serial1.println("M105");
  delay(1000);
  
  String response = "";
  while(Serial1.available()){
    response += (char)Serial1.read();
  }
  
  if(response.length() > 0){
    result += "SUCCESS! Got response:\n" + response;
  } else {
    result += "FAILED: Still no response\n";
    result += "Try:\n";
    result += "1. Reset printer power\n";
    result += "2. Check TX/RX wires (must be crossed)\n";
    result += "3. Check GND connection\n";
  }
  
  server.send(200,"text/plain",result);
}

void handleTestUART(){
  String result = "UART Diagnostic Test\n";
  result += "====================\n\n";
  result += "Config: TX=" + String(UART_TX_PIN) + ", RX=" + String(UART_RX_PIN) + "\n\n";
  
  // Test różnych baudrate
  int baudrates[] = {115200, 250000, 230400, 57600, 38400, 19200, 9600};
  
  for(int i=0; i<7; i++){
    int baud = baudrates[i];
    result += "Testing " + String(baud) + " baud... ";
    
    Serial1.end();
    delay(100);
    Serial1.begin(baud, SERIAL_8N1, UART_RX_PIN, UART_TX_PIN);
    delay(500);
    
    // Wyczyść bufor
    while(Serial1.available()) Serial1.read();
    
    // Wyślij M105 (prosty test)
    Serial1.println("M105");
    delay(1000);
    
    String response = "";
    while(Serial1.available()){
      response += (char)Serial1.read();
    }
    
    if(response.length() > 0){
      result += "RESPONSE! \"" + response + "\"\n";
      break;
    } else {
      result += "No response\n";
    }
  }
  
  // Przywróć oryginalną prędkość
  Serial1.end();
  Serial1.begin(UART_BAUD, SERIAL_8N1, UART_RX_PIN, UART_TX_PIN);
  
  result += "\n====================\n";
  result += "Check:\n";
  result += "1. TX/RX wires connected (cross: ESP TX->Printer RX, ESP RX->Printer TX)\n";
  result += "2. Common ground (GND) connected\n";
  result += "3. Printer powered on\n";
  result += "4. USB cable NOT connected to printer (conflicts with UART)\n";
  
  server.send(200,"text/plain",result);
}

void setup(){
  Serial.begin(115200);
  delay(1000);
  
  Serial1.begin(UART_BAUD,SERIAL_8N1,UART_RX_PIN,UART_TX_PIN);
  Serial.println("\n=== ESP32-C3 Ender3 Web Controller ===");
  Serial.printf("UART: TX=%d, RX=%d, Baud=%d\n", UART_TX_PIN, UART_RX_PIN, UART_BAUD);

  // Initialize LittleFS filesystem
  Serial.print("Mounting LittleFS... ");
  if(!LittleFS.begin(true)){
    Serial.println("FAILED!");
    addToLog("[ERROR] LittleFS Mount Failed");
  } else {
    Serial.println("OK");
    size_t totalBytes = LittleFS.totalBytes();
    size_t usedBytes = LittleFS.usedBytes();
    Serial.printf("Storage: %u KB used / %u KB total\n", usedBytes/1024, totalBytes/1024);
    addToLog("[INFO] LittleFS mounted: " + String(usedBytes/1024) + "KB / " + String(totalBytes/1024) + "KB");
  }
  
  // WiFiManager - auto-connects to saved network or creates config portal
  WiFiManager wifiManager;
  
  // TESTING DISABLED: Only reset when needed via web button
  // Serial.println("Clearing saved WiFi settings for testing...");
  // wifiManager.resetSettings();
  
  // Set custom AP name and timeout
  wifiManager.setConfigPortalTimeout(180); // 3 minutes timeout
  
  Serial.println("Connecting to WiFi...");
  Serial.println("If no saved network found, will create hotspot: Ender3-Config");
  
  // Try to connect, if fails - create AP "Ender3-Config" with no password
  if(!wifiManager.autoConnect("Ender3-Config")) {
    Serial.println("Failed to connect and hit timeout");
    delay(3000);
    ESP.restart();
  }
  
  Serial.println("\nWiFi connected!");
  Serial.print("SSID: ");
  Serial.println(WiFi.SSID());
  Serial.print("IP: ");
  Serial.println(WiFi.localIP());
  
  if(MDNS.begin(otaHostname)){
    Serial.println("mDNS started");
    Serial.printf("Access: http://%s.local\n",otaHostname);
  }
  
  ArduinoOTA.setHostname(otaHostname);
  ArduinoOTA.setPassword(otaPassword);
  ArduinoOTA.onStart([](){ Serial.println("OTA starting..."); });
  ArduinoOTA.onEnd([](){ Serial.println("\nOTA complete!"); });
  ArduinoOTA.onProgress([](unsigned int progress,unsigned int total){
    Serial.printf("OTA: %u%%\r",(progress*100)/total);
  });
  ArduinoOTA.onError([](ota_error_t error){
    Serial.printf("OTA Error[%u]: ",error);
  });
  ArduinoOTA.begin();
  Serial.println("OTA ready");
  
  server.on("/",HTTP_GET,handleRoot);
  server.on("/status",HTTP_GET,handleStatus);
  server.on("/upload-gcode",HTTP_POST,handleUploadGcodeDone,handleUploadGcode);
  server.on("/send-gcode",HTTP_GET,handleSendGcode);
  server.on("/list-files",HTTP_GET,handleListFiles);
  server.on("/print-file",HTTP_GET,handlePrintFile);
  server.on("/get-logs",HTTP_GET,handleGetLogs);
  server.on("/test-uart",HTTP_GET,handleTestUART);
  server.on("/reinit-uart",HTTP_GET,handleReinitUART);
  server.on("/restart",HTTP_GET,handleRestart);
  server.on("/reset-wifi",HTTP_GET,handleResetWiFi);
  server.on("/download",HTTP_GET,handleDownloadFile);
  server.on("/delete",HTTP_GET,handleDeleteFile);
  server.on("/storage-info",HTTP_GET,handleStorageInfo);
  server.on("/start-print",HTTP_GET,handleStartPrint);
  server.on("/print-status",HTTP_GET,handlePrintStatus);
  server.on("/pause-print",HTTP_GET,handlePausePrint);
  server.on("/stop-print",HTTP_GET,handleStopPrint);
  server.on("/move-axis",HTTP_GET,handleMoveAxis);
  server.on("/set-temp",HTTP_GET,handleSetTemp);
  server.on("/get-temp",HTTP_GET,handleGetTemp);
  server.on("/restart-printer",HTTP_GET,handleRestartPrinter);
  
  server.begin();
  Serial.println("Web server started");
  Serial.printf("URL: http://%s/\n",WiFi.localIP().toString().c_str());
  Serial.println("================================");
  
  Serial.println("\n--- Testing Printer Connection ---");
  Serial.println("Waiting for printer to be ready...");
  delay(5000); // Dłuższe opóźnienie - drukarka może bootować
  
  // Test 1: Firmware info
  Serial.println("Test 1: M115 (Get firmware info)");
  String m115 = sendToPrinter("M115");
  
  // Test 2: Temperature
  Serial.println("\nTest 2: M105 (Get temperature)");
  String m105 = sendToPrinter("M105");
  
  // Test 3: SD Card init
  Serial.println("\nTest 3: M21 (Init SD card)");
  String m21 = sendToPrinter("M21");
  
  // Test 4: List SD files
  Serial.println("\nTest 4: M20 (List SD files)");
  String m20 = sendToPrinter("M20");
  
  Serial.println("-----------------------------------\n");
}

// New endpoint: Download file from LittleFS
void handleDownloadFile(){
  if(!server.hasArg("file")){
    server.send(400, "text/plain", "Missing file parameter");
    return;
  }
  
  String filename = server.arg("file");
  String filepath = "/gcode/" + filename;
  
  if(!LittleFS.exists(filepath)){
    server.send(404, "text/plain", "File not found: " + filename);
    addToLog("[ERROR] Download failed - file not found: " + filename);
    return;
  }
  
  File file = LittleFS.open(filepath, "r");
  if(!file){
    server.send(500, "text/plain", "Failed to open file");
    return;
  }
  
  server.sendHeader("Content-Disposition", "attachment; filename=\"" + filename + "\"");
  server.streamFile(file, "application/octet-stream");
  file.close();
  
  addToLog("[DOWNLOAD] File: " + filename + " (" + String(file.size()) + " bytes)");
}

// New endpoint: Delete file from LittleFS
void handleDeleteFile(){
  if(!server.hasArg("file")){
    server.send(400, "text/plain", "Missing file parameter");
    return;
  }
  
  String filename = server.arg("file");
  String filepath = "/gcode/" + filename;
  
  if(!LittleFS.exists(filepath)){
    server.send(404, "text/plain", "File not found");
    return;
  }
  
  if(LittleFS.remove(filepath)){
    server.send(200, "text/plain", "File deleted: " + filename);
    addToLog("[DELETE] File removed: " + filename);
  } else {
    server.send(500, "text/plain", "Failed to delete file");
    addToLog("[ERROR] Failed to delete: " + filename);
  }
}

// New endpoint: Get storage info
void handleStorageInfo(){
  size_t totalBytes = LittleFS.totalBytes();
  size_t usedBytes = LittleFS.usedBytes();
  size_t freeBytes = totalBytes - usedBytes;
  
  String json = "{";
  json += "\"total\":" + String(totalBytes) + ",";
  json += "\"used\":" + String(usedBytes) + ",";
  json += "\"free\":" + String(freeBytes) + ",";
  json += "\"totalKB\":" + String(totalBytes/1024) + ",";
  json += "\"usedKB\":" + String(usedBytes/1024) + ",";
  json += "\"freeKB\":" + String(freeBytes/1024);
  json += "}";
  
  server.send(200, "application/json", json);
}

// Start printing a file from LittleFS
void handleStartPrint(){
  if(!server.hasArg("file")){
    server.send(400, "text/plain", "Missing file parameter");
    return;
  }
  
  if(isPrinting){
    server.send(409, "text/plain", "Already printing: " + printingFileName);
    return;
  }
  
  String filename = server.arg("file");
  String filepath = "/gcode/" + filename;
  
  if(!LittleFS.exists(filepath)){
    server.send(404, "text/plain", "File not found: " + filename);
    return;
  }
  
  // Open file and count lines
  printFile = LittleFS.open(filepath, "r");
  if(!printFile){
    server.send(500, "text/plain", "Failed to open file");
    return;
  }
  
  // Count total lines
  totalLines = 0;
  while(printFile.available()){
    String line = printFile.readStringUntil('\n');
    line.trim();
    if(line.length() > 0 && !line.startsWith(";")){
      totalLines++;
    }
  }
  printFile.close();
  
  // Reopen for printing
  printFile = LittleFS.open(filepath, "r");
  if(!printFile){
    server.send(500, "text/plain", "Failed to reopen file");
    return;
  }
  
  isPrinting = true;
  printingFileName = filename;
  currentLine = 0;
  printStartTime = millis();
  printPaused = false;
  currentLayer = 0;
  layerHeight = 0.0;
  currentZ = 0.0;
  
  addToLog("[PRINT] Starting: " + filename + " (" + String(totalLines) + " lines)");
  server.send(200, "text/plain", "Print started: " + filename);
}

// Get print status
void handlePrintStatus(){
  String json = "{";
  json += "\"printing\":" + String(isPrinting ? "true" : "false") + ",";
  json += "\"paused\":" + String(printPaused ? "true" : "false") + ",";
  json += "\"filename\":\"" + printingFileName + "\",";
  json += "\"currentLine\":" + String(currentLine) + ",";
  json += "\"totalLines\":" + String(totalLines) + ",";
  json += "\"zHeight\":" + String(currentZ) + ",";
  json += "\"currentLayer\":" + String(currentLayer) + ",";
  json += "\"bedTemp\":" + String(bedTemp) + ",";
  json += "\"bedTarget\":" + String(bedTarget) + ",";
  json += "\"nozzleTemp\":" + String(nozzleTemp) + ",";
  json += "\"nozzleTarget\":" + String(nozzleTarget) + ",";
  
  if(totalLines > 0){
    int progress = (currentLine * 100) / totalLines;
    json += "\"progress\":" + String(progress) + ",";
  } else {
    json += "\"progress\":0,";
  }
  
  if(isPrinting && printStartTime > 0){
    unsigned long elapsed = (millis() - printStartTime) / 1000;
    json += "\"elapsedSeconds\":" + String(elapsed) + ",";
    
    // Estimate remaining time
    if(currentLine > 0 && totalLines > 0){
      unsigned long avgTimePerLine = elapsed / currentLine;
      unsigned long remainingLines = totalLines - currentLine;
      unsigned long estimatedRemaining = avgTimePerLine * remainingLines;
      json += "\"estimatedRemaining\":" + String(estimatedRemaining);
    } else {
      json += "\"estimatedRemaining\":0";
    }
  } else {
    json += "\"elapsedSeconds\":0,";
    json += "\"estimatedRemaining\":0";
  }
  
  json += "}";
  server.send(200, "application/json", json);
}

// Pause print
void handlePausePrint(){
  if(!isPrinting){
    server.send(400, "text/plain", "Not printing");
    return;
  }
  
  printPaused = !printPaused;
  String status = printPaused ? "paused" : "resumed";
  addToLog("[PRINT] " + status);
  server.send(200, "text/plain", "Print " + status);
}

// Stop print
void handleStopPrint(){
  if(!isPrinting){
    server.send(400, "text/plain", "Not printing");
    return;
  }
  
  if(printFile){
    printFile.close();
  }
  
  isPrinting = false;
  printPaused = false;
  addToLog("[PRINT] Stopped: " + printingFileName + " at line " + String(currentLine) + "/" + String(totalLines));
  
  // Note: M524 not supported by Marlin V1, just stop streaming
  // User can manually clear printer state if needed
  
  server.send(200, "text/plain", "Print stopped");
}

// Move axis endpoint
void handleMoveAxis(){
  if(!server.hasArg("axis") || !server.hasArg("distance")){
    server.send(400, "text/plain", "Missing parameters");
    return;
  }
  
  String axis = server.arg("axis");
  float distance = server.arg("distance").toFloat();
  
  // G91 = relative positioning, G1 = move
  String cmd = "G91";
  sendToPrinter(cmd);
  
  cmd = "G1 " + axis + String(distance, 3) + " F3000";
  String response = sendToPrinter(cmd);
  
  // G90 = absolute positioning
  sendToPrinter("G90");
  
  server.send(200, "text/plain", response);
}

// Set temperature endpoint
void handleSetTemp(){
  if(!server.hasArg("type") || !server.hasArg("temp")){
    server.send(400, "text/plain", "Missing parameters");
    return;
  }
  
  String type = server.arg("type");
  int temp = server.arg("temp").toInt();
  
  String cmd;
  if(type == "nozzle"){
    cmd = "M104 S" + String(temp);  // Set nozzle temp
    nozzleTarget = temp;
  } else if(type == "bed"){
    cmd = "M140 S" + String(temp);  // Set bed temp
    bedTarget = temp;
  } else {
    server.send(400, "text/plain", "Invalid type");
    return;
  }
  
  String response = sendToPrinter(cmd);
  addToLog("[TEMP] Set " + type + " to " + String(temp) + "°C");
  server.send(200, "text/plain", response);
}

// Get temperature endpoint
void handleGetTemp(){
  String response = sendToPrinter("M105");
  
  // Parse: "ok T:25.0 /0.0 B:24.0 /0.0 T0:25.0 /0.0 @:0 B@:0"
  int tPos = response.indexOf("T:");
  int bPos = response.indexOf("B:");
  
  if(tPos >= 0){
    int slashPos = response.indexOf("/", tPos);
    if(slashPos > tPos){
      nozzleTemp = response.substring(tPos + 2, slashPos).toFloat();
      int spacePos = response.indexOf(" ", slashPos);
      if(spacePos > slashPos){
        nozzleTarget = response.substring(slashPos + 1, spacePos).toFloat();
      }
    }
  }
  
  if(bPos >= 0){
    int slashPos = response.indexOf("/", bPos);
    if(slashPos > bPos){
      bedTemp = response.substring(bPos + 2, slashPos).toFloat();
      int spacePos = response.indexOf(" ", slashPos);
      if(spacePos > slashPos){
        bedTarget = response.substring(slashPos + 1, spacePos).toFloat();
      }
    }
  }
  
  String json = "{";
  json += "\"nozzle\":" + String(nozzleTemp) + ",";
  json += "\"nozzleTarget\":" + String(nozzleTarget) + ",";
  json += "\"bed\":" + String(bedTemp) + ",";
  json += "\"bedTarget\":" + String(bedTarget);
  json += "}";
  server.send(200, "application/json", json);
}

// Reset UART connection
void handleRestartPrinter(){
  addToLog("[SYSTEM] Re-initializing UART connection...");
  
  // Close UART
  Serial1.end();
  delay(500);
  
  // Re-initialize UART
  Serial1.begin(UART_BAUD, SERIAL_8N1, UART_RX_PIN, UART_TX_PIN);
  delay(1000);
  
  // Clear any pending data
  while(Serial1.available()){
    Serial1.read();
  }
  
  // Test connection with M105
  String testResponse = sendToPrinter("M105");
  
  if(testResponse.indexOf("ok") >= 0 || testResponse.indexOf("T:") >= 0){
    addToLog("[SYSTEM] UART re-initialized successfully");
    server.send(200, "text/plain", "UART connection reset successfully!");
  } else {
    addToLog("[SYSTEM] UART re-init may have failed - try power cycling printer");
    server.send(200, "text/plain", "UART reset attempted. If still not working, power cycle the printer.");
  }
}

void loop(){
  ArduinoOTA.handle();
  server.handleClient();
  
  // Handle print streaming
  if(isPrinting && !printPaused && printFile && printFile.available()){
    String line = printFile.readStringUntil('\n');
    line.trim();
    
    // Remove inline comments (after semicolon)
    int commentPos = line.indexOf(';');
    if(commentPos >= 0){
      line = line.substring(0, commentPos);
      line.trim();
    }
    
    // Skip empty lines and comment-only lines
    if(line.length() > 0){
      // Track Z height and layers
      if(line.startsWith("G0 ") || line.startsWith("G1 ")){
        int zPos = line.indexOf(" Z");
        if(zPos >= 0){
          float newZ = line.substring(zPos + 2).toFloat();
          
          // Detect layer change (Z increased)
          if(newZ > currentZ + 0.01){ // 0.01mm tolerance
            if(layerHeight == 0.0 && currentZ > 0.0){
              layerHeight = newZ - currentZ; // First layer height
            }
            currentLayer++;
          }
          currentZ = newZ;
        }
      }
      
      String response = sendToPrinter(line);
      currentLine++;
      
      // Log every 100 lines
      if(currentLine % 100 == 0){
        addToLog("[PRINT] Progress: " + String(currentLine) + "/" + String(totalLines) + " (" + String((currentLine*100)/totalLines) + "%)");
      }
      
      // Check for errors
      if(response.indexOf("error") >= 0 || response.indexOf("Error") >= 0){
        addToLog("[ERROR] Print error at line " + String(currentLine) + ": " + response);
        isPrinting = false;
        printFile.close();
      }
    }
  }
  
  // Check if print finished
  if(isPrinting && !printFile.available()){
    printFile.close();
    isPrinting = false;
    printPaused = false;
    
    // Calculate print time
    unsigned long printTime = (millis() - printStartTime) / 1000;
    int hours = printTime / 3600;
    int minutes = (printTime % 3600) / 60;
    int seconds = printTime % 60;
    
    String summary = "[PRINT] ===== PRINT COMPLETED =====";
    summary += "\n[PRINT] File: " + printingFileName;
    summary += "\n[PRINT] Lines: " + String(currentLine) + "/" + String(totalLines);
    summary += "\n[PRINT] Layers: " + String(currentLayer);
    summary += "\n[PRINT] Max Z Height: " + String(currentZ, 2) + " mm";
    summary += "\n[PRINT] Print Time: " + String(hours) + "h " + String(minutes) + "m " + String(seconds) + "s";
    summary += "\n[PRINT] ===========================";
    
    addToLog(summary);
    Serial.println(summary);
    
    // Reset layer tracking
    currentLayer = 0;
    layerHeight = 0.0;
    currentZ = 0.0;
  }
  
  if(Serial1.available()){
    String data=Serial1.readStringUntil('\n');
    if(data.length()>0){
      Serial.println("Printer: "+data);
    }
  }
  
  delay(10);
}



