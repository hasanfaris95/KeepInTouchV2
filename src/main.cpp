#include <Arduino.h>
#include <stdlib.h>
#include <WiFi.h>
#include <Wire.h>
#include <TinyGPSPlus.h>
#include <Adafruit_GFX.h>
#include <Adafruit_SSD1306.h>
#include <SoftwareSerial.h>
#include "esp_https_server.h"
#include "config.h"
#include "server_credentials.h"
#include "web_assets.h"
#include "local_config.h"
static constexpr size_t MAX_MESSAGE_LEN = 216;
static constexpr size_t MESSAGE_QUEUE_SIZE = 8;
static constexpr size_t MAX_RADIO_PAYLOAD = 216; // 14-byte addressed KT header + payload fits the module's 230-byte FIFO
static constexpr size_t MAX_RADIO_FRAME = 14 + MAX_RADIO_PAYLOAD;
// Half-duplex DX-LR02: stop-and-wait ACKs prevent radio collisions.
// 5s allows slower air-rate configurations without a 10s dead wait.
static constexpr uint32_t PEER_TIMEOUT_MS = 8000;
static constexpr uint32_t HEARTBEAT_INTERVAL_MS = 2500;
static constexpr uint32_t TEXT_ACK_TIMEOUT_MS = 3000;
static constexpr uint8_t MAX_TEXT_ATTEMPTS = 3;
static uint32_t nextHeartbeatTxMs=0;
static uint16_t heartbeatSequence=0;
static uint16_t lastHeartbeatReplySequence=0;
static uint32_t heartbeatSentAtMs=0;
static uint32_t lastHeartbeatRttMs=0xFFFFFFFFUL;
static uint32_t lastPeerHeartbeatMs=0;
static constexpr uint8_t RADIO_BROADCAST_ADDRESS = 0xFF;
static uint16_t nextTextId=1, activeTextId=0;
static volatile bool textTxActive=false;
static volatile bool textAcked=false;
static uint16_t rxTextIds[8]={0}, rxTextChecksums[8]={0};
static uint8_t rxTextCacheNext=0;
static uint32_t lastPeerSeenMs=0;
static uint32_t peerFramesRx=0;
static uint8_t lastPeerPacketType=0;
static uint32_t radioFramesRx=0, radioFramesTx=0, radioCrcErrors=0;
static uint32_t radioBytesRx=0, radioBytesTx=0, radioAcksRx=0;
static uint8_t radioFrame[MAX_RADIO_FRAME];
static size_t radioFrameUsed=0, radioFrameExpected=0;

static void sendRadioFrame(uint8_t type,uint16_t id,uint16_t seq,uint16_t total,const uint8_t *payload,uint8_t len);

// Control frames (ACKs and heartbeat replies) are queued from RX handling and
// transmitted by the main-loop scheduler, never directly from the RX parser.
struct PendingControlFrame { uint8_t type; uint16_t id, seq, total; };
static constexpr uint8_t CONTROL_QUEUE_SIZE=8;
static PendingControlFrame controlQueue[CONTROL_QUEUE_SIZE];
static uint8_t controlHead=0, controlCount=0;
static uint32_t nextControlTxMs=0;
static constexpr uint32_t RADIO_TURNAROUND_GAP_MS=150;
static bool queueControlFrame(uint8_t type,uint16_t id,uint16_t seq,uint16_t total) {
  if(controlCount>=CONTROL_QUEUE_SIZE) return false;
  uint8_t tail=(controlHead+controlCount)%CONTROL_QUEUE_SIZE;
  controlQueue[tail]={type,id,seq,total};
  controlCount++;
  return true;
}
static void serviceControlQueue() {
  if(!controlCount || (int32_t)(millis()-nextControlTxMs)<0) return;
  PendingControlFrame f=controlQueue[controlHead];
  controlHead=(controlHead+1)%CONTROL_QUEUE_SIZE;
  controlCount--;
  sendRadioFrame(f.type,f.id,f.seq,f.total,nullptr,0);
  nextControlTxMs=millis()+RADIO_TURNAROUND_GAP_MS; // allow the half-duplex radio to turn around
}

HardwareSerial LoRaSerial(1);
HardwareSerial gpsSerial(0); // Dedicated ESP32-C3 UART; USB CDC remains on Serial.
TinyGPSPlus gps;
Adafruit_SSD1306 display(Settings::OLED_WIDTH, Settings::OLED_HEIGHT, &Wire, -1);
bool oledReady = false;
String radioLine;
struct QueuedMessage { uint16_t id; String text; };
QueuedMessage messageQueue[MESSAGE_QUEUE_SIZE];
size_t queueHead = 0, queueCount = 0;
uint32_t lastRadioByte=0, lastScreen=0, lastStatus=0;
uint32_t gpsCharacters=0, gpsLastCharMs=0;
httpd_handle_t httpsServer=nullptr;
static uint8_t txJobType=0, txJobStatus=0, txJobAttempt=0;
static uint16_t txJobId=0;
static uint32_t txJobDeadline=0;
static char txTextBuffer[MAX_MESSAGE_LEN+1];
static uint8_t txTextLength=0;
void serviceRadio();
static void serviceRadioJob();
static void sendRadioFrame(uint8_t type,uint16_t id,uint16_t seq,uint16_t total,const uint8_t *payload,uint8_t len);

static esp_err_t sendText(httpd_req_t *req, const char *type, const String &body) {
  httpd_resp_set_type(req, type);
  httpd_resp_set_hdr(req, "Cache-Control", "no-store");
  return httpd_resp_send(req, body.c_str(), body.length());
}
static esp_err_t sendAsset(httpd_req_t *req,const char *type,const char *body) {
  httpd_resp_set_type(req,type);
  httpd_resp_set_hdr(req,"Cache-Control","no-store");
  return httpd_resp_send(req,body,HTTPD_RESP_USE_STRLEN);
}
static esp_err_t rootHandler(httpd_req_t *req) { return sendAsset(req,"text/html; charset=utf-8",KIT_INDEX_HTML); }
static esp_err_t cssHandler(httpd_req_t *req) { return sendAsset(req,"text/css; charset=utf-8",KIT_STYLE_CSS); }
static esp_err_t appJsHandler(httpd_req_t *req) { return sendAsset(req,"application/javascript; charset=utf-8",KIT_APP_JS); }
void queueIncomingMessage(const String &message,uint16_t id) {
  if (!message.length()) return;
  size_t index;
  if (queueCount < MESSAGE_QUEUE_SIZE) {
    index = (queueHead + queueCount) % MESSAGE_QUEUE_SIZE;
    queueCount++;
  } else {
    index = queueHead;
    queueHead = (queueHead + 1) % MESSAGE_QUEUE_SIZE;
  }
  messageQueue[index].id = id;
  messageQueue[index].text = message;
}

String jsonEscape(const String &input) {
  String out; out.reserve(input.length() + 8);
  for (size_t i=0; i<input.length(); ++i) {
    char c=input[i];
    if (c=='\\' || c=='"') { out += '\\'; out += c; }
    else if (c=='\n') out += "\\n";
    else if (c=='\r') out += "\\r";
    else if ((uint8_t)c >= 0x20) out += c;
  }
  return out;
}

static esp_err_t statusHandler(httpd_req_t *req) {
  const bool fix = gps.location.isValid() && gps.location.age() < 10000;
  const uint32_t fixAge = gps.location.isValid() ? gps.location.age() : 0xFFFFFFFFUL;
  String body = String("{\"device\":\"") + KEEPINTOUCH_DEVICE_ID +
    "\",\"wifiClients\":" + String(WiFi.softAPgetStationNum()) +
    ",\"gpsFix\":" + (fix?"true":"false") +
    ",\"latitude\":" + (fix?String(gps.location.lat(),6):String("null")) +
    ",\"longitude\":" + (fix?String(gps.location.lng(),6):String("null")) +
    ",\"satellites\":" + String(gps.satellites.isValid()?gps.satellites.value():0) +
    ",\"gpsCharacters\":" + String(gpsCharacters) +
    ",\"gpsAgeMs\":" + String(fixAge) +
    ",\"gpsCharsSeen\":" + String(gpsLastCharMs ? "true" : "false") +
    ",\"gpsSentencesWithFix\":" + String(gps.sentencesWithFix()) +
    ",\"gpsChecksumErrors\":" + String(gps.failedChecksum()) +
    ",\"gpsCharsProcessed\":" + String(gps.charsProcessed()) +
    ",\"radioRx\":" + String(radioFramesRx) +
    ",\"radioRxBytes\":" + String(radioBytesRx) +
    ",\"radioTxBytes\":" + String(radioBytesTx) +
    ",\"radioTx\":" + String(radioFramesTx) +
    ",\"radioCrcErrors\":" + String(radioCrcErrors) +
    ",\"radioAcksRx\":" + String(radioAcksRx) +
    ",\"peerOnline\":" + String(lastPeerHeartbeatMs && millis()-lastPeerHeartbeatMs<PEER_TIMEOUT_MS ? "true" : "false") +
    ",\"peerLastSeenMs\":" + String(lastPeerHeartbeatMs ? millis()-lastPeerHeartbeatMs : 0xFFFFFFFFUL) +
    ",\"peerRxFrames\":" + String(peerFramesRx) +
    ",\"peerLastPacketType\":" + String(lastPeerPacketType) +
    ",\"peer\":\""+(String(KEEPINTOUCH_DEVICE_ID)=="KIT-001"?"KIT-002":"KIT-001")+"\"}";
  return sendText(req,"application/json; charset=utf-8",body);
}

static esp_err_t shareLocationHandler(httpd_req_t *req) {
  const bool fix = gps.location.isValid() && gps.location.age() < 10000;
  if (!fix) {
    httpd_resp_set_status(req,"409 Conflict");
    return sendText(req,"application/json; charset=utf-8","{\"ok\":false,\"error\":\"No current GPS fix. Wait for the GPS module to acquire satellites.\"}");
  }
  if (textTxActive) {
    httpd_resp_set_status(req,"409 Conflict");
    return sendText(req,"application/json; charset=utf-8","{\"ok\":false,\"error\":\"Radio is busy; try again in a moment\"}");
  }
  const double lat=gps.location.lat(), lon=gps.location.lng();
  // Location shares use the same CRC-protected KT frame as text.
  char payload[48];
  const int payloadLen=snprintf(payload,sizeof(payload),"%.6f,%.6f",lat,lon);
  if(payloadLen<=0 || payloadLen>MAX_RADIO_PAYLOAD) {
    httpd_resp_send_err(req,HTTPD_500_INTERNAL_SERVER_ERROR,"Could not encode location"); return ESP_FAIL;
  }
  const uint16_t locationId=nextTextId++;
  if(!nextTextId) nextTextId=1;
  textTxActive=true;
  sendRadioFrame(5,locationId,0,1,(const uint8_t*)payload,(uint8_t)payloadLen);
  textTxActive=false;
  String response=String("{\"ok\":true,\"latitude\":")+String(lat,6)+",\"longitude\":"+String(lon,6)+"}";
  return sendText(req,"application/json; charset=utf-8",response);
}

static esp_err_t sendMessageHandler(httpd_req_t *req) {
  if(req->content_len==0||req->content_len>MAX_MESSAGE_LEN){httpd_resp_send_err(req,HTTPD_400_BAD_REQUEST,"Message must be 1-216 bytes");return ESP_FAIL;}
  char body[MAX_MESSAGE_LEN+1];size_t received=0;
  while(received<req->content_len){int n=httpd_req_recv(req,body+received,req->content_len-received);if(n<=0){httpd_resp_send_err(req,HTTPD_500_INTERNAL_SERVER_ERROR,"Receive failed");return ESP_FAIL;}received+=(size_t)n;}
  body[received]='\0';String message(body);message.trim();
  if(!message.length()){httpd_resp_send_err(req,HTTPD_400_BAD_REQUEST,"Empty message");return ESP_FAIL;}
  for(size_t i=0;i<message.length();++i)if(message[i]=='\n'||message[i]=='\r')message.setCharAt(i,' ');
  if(message.length()>MAX_RADIO_PAYLOAD){httpd_resp_send_err(req,HTTPD_400_BAD_REQUEST,"Message exceeds 216 bytes");return ESP_FAIL;}
  if(txJobType||textTxActive){httpd_resp_set_status(req,"409 Conflict");return sendText(req,"application/json; charset=utf-8","{\"ok\":false,\"error\":\"Radio is busy\"}");}
  txJobId=nextTextId++;if(!nextTextId)nextTextId=1;activeTextId=txJobId;textAcked=false;
  txTextLength=(uint8_t)message.length();memcpy(txTextBuffer,message.c_str(),txTextLength);txTextBuffer[txTextLength]='\0';
  txJobType=1;txJobStatus=1;txJobAttempt=0;textTxActive=true;
  httpd_resp_set_status(req,"202 Accepted");
  return sendText(req,"application/json; charset=utf-8",String("{\"ok\":true,\"queued\":true,\"jobId\":")+txJobId+"}");
}
static esp_err_t txStatusHandler(httpd_req_t *req){
  const char *state=txJobStatus==1?"queued":txJobStatus==2?"sending":txJobStatus==3?"delivered":txJobStatus==4?"failed":txJobStatus==5?"read":"idle";
  const uint16_t total=txJobId?1:0;
  const uint16_t completed=(txJobStatus==3||txJobStatus==5)?1:0;
  const uint8_t percent=total?(uint8_t)min((uint32_t)100,(uint32_t)completed*100/total):(completed?100:0);
  String body=String("{\"jobId\":")+txJobId+",\"state\":\""+state+"\",\"ok\":"+(completed?"true":"false")+",\"type\":\""+(txJobType==1?"text":"none")+"\",\"progress\":"+percent+",\"sentChunks\":"+completed+",\"totalChunks\":"+total+",\"attempt\":"+txJobAttempt+"}";
  return sendText(req,"application/json; charset=utf-8",body);
}

static esp_err_t readReceiptHandler(httpd_req_t *req){
  if(req->content_len==0 || req->content_len>=7){
    httpd_resp_send_err(req,HTTPD_400_BAD_REQUEST,"Invalid message ID"); return ESP_FAIL;
  }
  char body[8]={0};
  size_t received=0;
  while(received<req->content_len){
    const int n=httpd_req_recv(req,body+received,req->content_len-received);
    if(n<=0){httpd_resp_send_err(req,HTTPD_400_BAD_REQUEST,"Invalid message ID");return ESP_FAIL;}
    received+=(size_t)n;
  }
  char *end=nullptr;
  const unsigned long parsed=strtoul(body,&end,10);
  if(end==body || *end!='\0' || parsed==0 || parsed>65535){
    httpd_resp_send_err(req,HTTPD_400_BAD_REQUEST,"Invalid message ID"); return ESP_FAIL;
  }
  if(!queueControlFrame(8,(uint16_t)parsed,0,1)){
    httpd_resp_set_status(req,"503 Service Unavailable");
    return sendText(req,"application/json; charset=utf-8","{\"ok\":false,\"error\":\"Radio control queue is full\"}");
  }
  return sendText(req,"application/json; charset=utf-8","{\"ok\":true,\"queued\":true}");
}

static uint16_t messageChecksum(const uint8_t *data,size_t len) {
  uint16_t crc=0xFFFF;
  for(size_t i=0;i<len;i++) {
    crc^=(uint16_t)data[i]<<8;
    for(uint8_t b=0;b<8;b++) crc=(crc&0x8000)?(crc<<1)^0x1021:(crc<<1);
  }
  return crc;
}
static bool wasTextReceived(uint16_t id,uint16_t checksum) {
  for(uint8_t i=0;i<8;i++) if(rxTextIds[i]==id && rxTextChecksums[i]==checksum) return true;
  return false;
}
static void rememberTextReceived(uint16_t id,uint16_t checksum) {
  rxTextIds[rxTextCacheNext]=id; rxTextChecksums[rxTextCacheNext]=checksum;
  rxTextCacheNext=(rxTextCacheNext+1)%8;
}

static esp_err_t messagesHandler(httpd_req_t *req) {
  String body="{\"messages\":[";
  for (size_t i=0; i<queueCount; ++i) {
    if (i) body += ',';
    const QueuedMessage &message=messageQueue[(queueHead+i)%MESSAGE_QUEUE_SIZE];
    body += "{\"id\":" + String(message.id) + ",\"text\":\"" + jsonEscape(message.text) + "\"}";
  }
  body += "]}";
  queueHead=0; queueCount=0;
  return sendText(req,"application/json; charset=utf-8",body);
}

static uint16_t crc16Update(uint16_t crc,const uint8_t *data,size_t len){
  for(size_t i=0;i<len;i++){
    crc^=(uint16_t)data[i]<<8;
    for(uint8_t b=0;b<8;b++) crc=(crc&0x8000)?(crc<<1)^0x1021:crc<<1;
  }
  return crc;
}
static uint16_t frameCrc16(const uint8_t *frame){
  // CRC covers the 10-byte addressed header (type through payload length),
  // then the payload. Bytes 12-13 hold the CRC and are excluded.
  uint16_t crc=crc16Update(0xFFFF,frame+2,10);
  return crc16Update(crc,frame+14,frame[11]);
}
static void sendRadioFrame(uint8_t type,uint16_t id,uint16_t seq,uint16_t total,const uint8_t *payload,uint8_t len){
  if (len > MAX_RADIO_PAYLOAD || (len && payload==nullptr)) return;
  uint8_t frame[MAX_RADIO_FRAME] = {};
  frame[0]=0x4B; frame[1]=0x54; frame[2]=type;
  // Transparent-mode DX-LR32 modules do not provide a hardware address layer.
  // Use a software broadcast destination so two boards flashed with the same
  // PlatformIO environment can still discover and exchange packets.
  frame[3]=RADIO_BROADCAST_ADDRESS; frame[4]=KEEPINTOUCH_DEVICE_NUM;
  frame[5]=id>>8; frame[6]=id&255; frame[7]=seq>>8; frame[8]=seq&255;
  frame[9]=total>>8; frame[10]=total&255; frame[11]=len;
  if(len) memcpy(frame+14,payload,len);
  uint16_t crc=frameCrc16(frame); frame[12]=crc>>8; frame[13]=crc&255;
  LoRaSerial.write(frame,14+len); LoRaSerial.flush();
  radioBytesTx += 14 + len;
  radioFramesTx++;
}
static void handleRadioFrame(const uint8_t *f,size_t n){
  if(n<14)return;
  uint8_t type=f[2],len=f[11];
  uint16_t id=((uint16_t)f[5]<<8)|f[6],seq=((uint16_t)f[7]<<8)|f[8],total=((uint16_t)f[9]<<8)|f[10];
  uint16_t got=((uint16_t)f[12]<<8)|f[13];
  if(n!=14+len)return;
  if(frameCrc16(f)!=got){radioCrcErrors++;return;}
  // Transparent-mode radios broadcast at RF level. The source byte still
  // identifies the other kit and rejects our own radio echo.
  if(f[3]!=RADIO_BROADCAST_ADDRESS)return;
  if(f[4]!=KEEPINTOUCH_PEER_NUM)return;
  radioFramesRx++;
  peerFramesRx++;
  lastPeerSeenMs=millis();
  lastPeerPacketType=type;
  if(type==6){
    if(len==0 && total==1){
      // KIT-001 is the sole heartbeat initiator. KIT-002 replies to avoid
      // simultaneous transparent-mode transmissions colliding on air.
      lastPeerHeartbeatMs=millis();
      Serial.printf("[PEER] Heartbeat %u received; queuing pong\\n",seq);
      if(!queueControlFrame(7,id,seq,1)) Serial.println("[RADIO] Control queue full; heartbeat reply dropped");
      return;
    }
  }
  if(type==7){
    if(len==0 && total==1){
      lastPeerHeartbeatMs=millis();
      if(seq==heartbeatSequence && heartbeatSentAtMs){
        lastHeartbeatRttMs=millis()-heartbeatSentAtMs;
        lastHeartbeatReplySequence=seq;
        Serial.printf("[PEER] Pong %u received; RTT=%lu ms\\n",seq,(unsigned long)lastHeartbeatRttMs);
      } else {
        Serial.printf("[PEER] Heartbeat reply %u received\\n",seq);
      }
      return;
    }
  }
  if(type==4){ if(id==activeTextId && seq==0 && total==1 && len==0) { textAcked=true; radioAcksRx++; } return; }
  if(type==8){
    if(len==0 && seq==0 && total==1 && id==txJobId && txJobStatus==3){
      txJobStatus=5;
      Serial.printf("[TEXT] Read receipt received for message %u\\n",id);
    }
    return;
  }
  if(type==5){
    if(!len || total!=1 || seq!=0) return;
    String location="LOC|";
    for(uint8_t i=0;i<len;i++) location+=(char)f[14+i];
    queueIncomingMessage(location,id);
    Serial.printf("[LOCATION] Received location packet %u\\n",id);
    return;
  }
  if(type==3){
    if(len==0 || len>MAX_RADIO_PAYLOAD || total!=1 || seq!=0)return;
    const uint16_t checksum=messageChecksum(f+14,len);
    if(!wasTextReceived(id,checksum)) {
      String message; message.reserve(len);
      for(uint8_t i=0;i<len;i++) message+=(char)f[14+i];
      queueIncomingMessage(message,id); rememberTextReceived(id,checksum);
      Serial.printf("[TEXT] Received and queued %u (%u bytes)\\n",id,len);
    } else Serial.printf("[TEXT] Duplicate %u ignored; re-ACKing\\n",id);
    // ACK both new and duplicate packets so a lost ACK does not duplicate chat bubbles.
    if(!queueControlFrame(4,id,0,1)) Serial.printf("[RADIO] Control queue full; text ACK %u dropped\\n",id);
    return;
  }
}
void startAccessPoint() {
  WiFi.setSleep(false); // Keep the local access point responsive during sustained phone traffic.
  WiFi.mode(WIFI_AP);
  IPAddress ip(192,168,4,1), gateway(192,168,4,1), subnet(255,255,255,0);
  WiFi.softAPConfig(ip,gateway,subnet);
  String ssid=String("KeepInTouch-")+KEEPINTOUCH_DEVICE_ID;
  bool ok=WiFi.softAP(ssid.c_str(),AP_PASSWORD,6,false,4);
  Serial.printf("[WIFI] AP %s: %s\n",ssid.c_str(),ok?"started":"FAILED");
  Serial.printf("[WIFI] Join network; open https://%s\n",WiFi.softAPIP().toString().c_str());
}

void startHttpsServer() {
  httpd_ssl_config_t conf=HTTPD_SSL_CONFIG_DEFAULT();
  conf.servercert=(const uint8_t*)SERVER_CERT_PEM;
  conf.servercert_len=sizeof(SERVER_CERT_PEM);
  conf.prvtkey_pem=(const uint8_t*)SERVER_KEY_PEM;
  conf.prvtkey_len=sizeof(SERVER_KEY_PEM);
  conf.httpd.max_uri_handlers=16;
  conf.httpd.stack_size=8192;
  esp_err_t err=httpd_ssl_start(&httpsServer,&conf);
  if(err!=ESP_OK) { Serial.printf("[HTTPS] start failed: 0x%x\n",err); return; }
  httpd_uri_t uri={}; uri.method=HTTP_GET;
  uri.uri="/"; uri.handler=rootHandler; httpd_register_uri_handler(httpsServer,&uri);
  uri.uri="/index.html"; httpd_register_uri_handler(httpsServer,&uri);
  uri.uri="/css/style.css"; uri.handler=cssHandler; httpd_register_uri_handler(httpsServer,&uri);
  uri.uri="/js/app.js"; uri.handler=appJsHandler; httpd_register_uri_handler(httpsServer,&uri);
  uri.uri="/api/status"; uri.handler=statusHandler; httpd_register_uri_handler(httpsServer,&uri);
  uri.uri="/api/messages"; uri.handler=messagesHandler; httpd_register_uri_handler(httpsServer,&uri);
  uri.uri="/api/tx/status"; uri.handler=txStatusHandler; httpd_register_uri_handler(httpsServer,&uri);
  httpd_uri_t post={}; post.method=HTTP_POST;
  post.uri="/api/message"; post.handler=sendMessageHandler; httpd_register_uri_handler(httpsServer,&post);
  post.uri="/api/location/share"; post.handler=shareLocationHandler; httpd_register_uri_handler(httpsServer,&post);
  post.uri="/api/message/read"; post.handler=readReceiptHandler; httpd_register_uri_handler(httpsServer,&post);
  Serial.println("[HTTPS] Local web server ready at https://192.168.4.1");
}

void initRadio() {
  // Keep the DX-LR32 in its existing transparent mode. Do not send +++ or
  // alter channel/air-rate settings during normal boot.
  pinMode(Pins::LORA_M0,INPUT);
  pinMode(Pins::LORA_M1,INPUT);
  LoRaSerial.setRxBufferSize(1024);
  LoRaSerial.begin(Settings::LORA_UART_BAUD,SERIAL_8N1,Pins::LORA_RX,Pins::LORA_TX);
  delay(50);
  while(LoRaSerial.available()) LoRaSerial.read();
  Serial.printf("[LORA] Transparent UART ready at %lu baud; module RF settings left unchanged\\n",(unsigned long)Settings::LORA_UART_BAUD);
}
void initGps() {
  gpsSerial.setRxBufferSize(1024);
  gpsSerial.begin(Settings::GPS_BAUD,SERIAL_8N1,Pins::GPS_RX,Pins::GPS_TX);
  Serial.printf("[GPS] Hardware UART0 started at %lu baud; GPS TX -> XIAO D0/GPIO%d, GPS RX <- XIAO D1/GPIO%d\\n",Settings::GPS_BAUD,Pins::GPS_RX,Pins::GPS_TX);
}
void initDisplay() {
  Wire.begin(Pins::OLED_SDA,Pins::OLED_SCL);
  oledReady=display.begin(SSD1306_SWITCHCAPVCC,Settings::OLED_ADDRESS);
  if(!oledReady) return;
  display.clearDisplay(); display.setTextColor(SSD1306_WHITE); display.setTextSize(1); display.setCursor(0,0);
  display.println("KEEP IN TOUCH"); display.println("HTTPS + LORA");
  display.print("ID: "); display.println(KEEPINTOUCH_DEVICE_ID); display.display();
}
void serviceRadio() {
  // Only addressed, CRC-checked binary KT frames are accepted.
  // Legacy printable passthrough is disabled to prevent unaddressed traffic.
  while (LoRaSerial.available()) {
    const uint8_t b = (uint8_t)LoRaSerial.read();
    ++radioBytesRx;
    lastRadioByte = millis();

    if (radioFrameUsed == 0) {
      if (b == 0x4B) { radioFrame[0] = b; radioFrameUsed = 1; }
      continue;
    }

    if (radioFrameUsed == 1) {
      if (b == 0x54) {
        radioFrame[radioFrameUsed++] = b;
      } else {
        // Resynchronize on a new possible frame start; never print binary bytes.
        radioFrameUsed = 0;
        radioFrameExpected = 0;
        if (b == 0x4B) {
          radioFrame[0] = b;
          radioFrameUsed = 1;
        }
      }
      continue;
    }

    if (radioFrameUsed < sizeof(radioFrame)) {
      radioFrame[radioFrameUsed++] = b;
    } else {
      radioFrameUsed = 0;
      radioFrameExpected = 0;
      continue;
    }

    if (radioFrameUsed == 12) {
      if (radioFrame[11] > MAX_RADIO_PAYLOAD) {
        radioFrameUsed = 0;
        radioFrameExpected = 0;
      } else {
        radioFrameExpected = 14 + radioFrame[11];
      }
    }

    if (radioFrameExpected && radioFrameUsed == radioFrameExpected) {
      handleRadioFrame(radioFrame, radioFrameUsed);
      radioFrameUsed = 0;
      radioFrameExpected = 0;
    }
  }

}
static void serviceRadioJob(){
  serviceControlQueue();
  if(controlCount || (int32_t)(millis()-nextControlTxMs)<0)return;
  if(!txJobType)return;
  const uint32_t now=millis();
  if(txJobStatus==1){txJobAttempt=1;textAcked=false;sendRadioFrame(3,txJobId,0,1,(const uint8_t*)txTextBuffer,txTextLength);txJobStatus=2;txJobDeadline=now+TEXT_ACK_TIMEOUT_MS;return;}
  if(txJobStatus!=2)return;
  if(textAcked){txJobStatus=3;txJobType=0;textTxActive=false;return;}
  if((int32_t)(now-txJobDeadline)>=0){if(txJobAttempt>=MAX_TEXT_ATTEMPTS){txJobStatus=4;txJobType=0;textTxActive=false;return;}txJobAttempt++;textAcked=false;sendRadioFrame(3,txJobId,0,1,(const uint8_t*)txTextBuffer,txTextLength);txJobDeadline=now+TEXT_ACK_TIMEOUT_MS;}
}

void serviceGps() {
  while(gpsSerial.available()) {
    const char c = (char)gpsSerial.read();
    gps.encode(c);
    ++gpsCharacters;
    gpsLastCharMs = millis();
  }
}
void updateDisplay() {
  if(!oledReady || millis()-lastScreen<1000) return;
  lastScreen=millis();
  const bool fix = gps.location.isValid() && gps.location.age() < 10000;
  display.clearDisplay();
  display.setCursor(0,0);
  display.setTextSize(1);
  display.println("KEEP IN TOUCH / GPS");
  display.println("--------------------");
  display.print("GPS: "); display.println(fix ? "FIX ACTIVE" : "SEARCHING");
  display.print("SAT: ");
  display.println(gps.satellites.isValid() ? String(gps.satellites.value()) : String("--"));
  if (fix) {
    display.print("LAT: "); display.println(gps.location.lat(),5);
    display.print("LON: "); display.println(gps.location.lng(),5);
  } else {
    display.println("Waiting for GPS...");
    display.print("Chars: "); display.println(gpsCharacters);
  }
  display.display();
}
void setup() {
  Serial.begin(Settings::USB_BAUD);
  uint32_t started=millis(); while(!Serial && millis()-started<2500) delay(10);
  nextTextId=(uint16_t)(esp_random() & 0xFFFF); if(!nextTextId) nextTextId=1;
  Serial.println(); Serial.println("=== KEEP IN TOUCH / HTTPS + WIFI + LORA ===");
  Serial.print("Device: "); Serial.println(KEEPINTOUCH_DEVICE_ID);
  initDisplay(); initGps(); initRadio(); startAccessPoint(); startHttpsServer();
  Serial.println("[READY] Join device WiFi and open https://192.168.4.1 in Safari.");
}
void loop() {
  serviceGps();
  serviceRadio();
  serviceRadioJob();
  updateDisplay();
  // KIT-001 owns the ping schedule; KIT-002 only answers. This prevents
  // two transparent-mode radios from transmitting at the same time.
  if(KEEPINTOUCH_DEVICE_NUM==1 && !nextHeartbeatTxMs)
    nextHeartbeatTxMs=millis()+500;
  if(KEEPINTOUCH_DEVICE_NUM==1 && !txJobType && !textTxActive &&
     controlCount==0 && (int32_t)(millis()-nextControlTxMs)>=0 &&
     (int32_t)(millis()-nextHeartbeatTxMs)>=0) {
    heartbeatSequence++;
    if(!heartbeatSequence) heartbeatSequence=1;
    heartbeatSentAtMs=millis();
    sendRadioFrame(6,0,heartbeatSequence,1,nullptr,0);
    nextHeartbeatTxMs=millis()+HEARTBEAT_INTERVAL_MS;
    Serial.printf("[PEER] Ping %u sent by KIT-001\\n",heartbeatSequence);
  }
  if(millis()-lastStatus>5000) {
    lastStatus=millis(); Serial.print("[STATUS] AP clients="); Serial.print(WiFi.softAPgetStationNum());
    const bool gpsFix = gps.location.isValid() && gps.location.age() < 10000;
    Serial.print(" GPS="); Serial.print(gpsFix ? "FIX" : "NO FIX");
    Serial.print(" SAT="); Serial.print(gps.satellites.isValid() ? gps.satellites.value() : 0);
    Serial.print(" GPSchars="); Serial.print(gpsCharacters);
    Serial.print(" GPSageMs="); Serial.println(gps.location.isValid() ? gps.location.age() : 0xFFFFFFFFUL);
  }
  delay(2);
}
