#include <HardwareSerial.h>
#include <TinyGPS++.h>
#include "WiFi.h"
#include <HTTPClient.h>
#include <ArduinoJson.h>

// Communication with USB-Serial module
HardwareSerial comPC(0);
// Communication with AE-GPS
HardwareSerial gpsSer(1);
// gps data parser
TinyGPSPlus gps;

// OSM Nomitnatim is used for reverse geocoding
String server_name="https://nominatim.openstreetmap.org/reverse";
String request_str=server_name;

// GPS logging
// replace with your website
String gps_logger="https://<yoururl>/gps";
String request_gpslog=gps_logger;

// state machine 
typedef enum 
{
  init_state,           // initial state
  periodic_gps_save,    // periodical gps logger
  check_gps,            // check gps and start reverse geocoding
  get_reverse_geocode,  // get http response and parse data
  send_data,            // send data to USB-Serial module
}STATE_;

// current status
STATE_ currentState;

// send data for USB-Serial module
// data will be sent to USB-Serial module MAX_CHUNKS time.
#define MAX_CHUNKS 50
String chunkStr[MAX_CHUNKS];
// chunk number
int chunknum = 0;
// each sending data has MAX_BUF_SIZE byte. This is assumed to use in limitted device (e.g. OLED)
#define MAX_BUF_SIZE 10
uint8_t buffer[MAX_BUF_SIZE];

// reverse geocoding
// Replace with your network credentials
const char* ssid = "";
const char* password = "";
HTTPClient https;
int httpCode = 0;

// wifi use for reverse geocoding
void WiFiConnect(void){
    int retry_counter = 0;
    WiFi.begin(ssid, password);
    while (WiFi.status() != WL_CONNECTED) {
        delay(500);
        Serial.print(".");
        if(++retry_counter >15){
          break;
        }
    }
    Serial.println("WiFi connected!");
    Serial.print("IP address: ");
    Serial.println(WiFi.localIP());
}

void setup()
{
    // Arduino IDE debug use
    Serial.begin(9600);
    // Set WiFi to station mode and disconnect from an AP if it was previously connected
    WiFi.mode(WIFI_STA);
    WiFi.disconnect();    
    WiFiConnect();

    // TX=D6 and RX=D7 (-1, -1 means use the default)
    comPC.begin(9600, SERIAL_8N1, -1, -1);
    // register call back function. when receive something, it calls
    comPC.onReceive(serialEvent);
    // TX=D10 and RX=D9
    gpsSer.begin(9600,SERIAL_8N1,9,10);
    // state initialize
    currentState = init_state;
}

void loop()
{
  Serial.println("currentState = " + String(currentState));
  static int logging_timing = 0;
  // check currentState
  switch(currentState){
    case init_state:
      gps.encode(gpsSer.read());
      if(gps.location.lat() >= 1.0 && gps.location.lng() >= 1.0){
        request_gpslog = gps_logger;
        request_gpslog += "?lat=";
        request_gpslog += gps.location.lat();
        request_gpslog += "&lon=";
        request_gpslog += gps.location.lng();
        Serial.println(request_gpslog);
        ++logging_timing;
        if (https.begin(request_gpslog) && (logging_timing > 60)) {  // HTTPS
          https.addHeader("User-Agent", "ESP32");
          httpCode = https.GET();   // start connection and send HTTP header
          currentState = periodic_gps_save;
          logging_timing = 0;
        }else{
          Serial.println("https.begin failed!");
        }
      }else{
        Serial.println("GPS data is inappropriate!");
      }
      break;
    case periodic_gps_save:
      if(httpCode == HTTP_CODE_OK || httpCode == HTTP_CODE_MOVED_PERMANENTLY){
        // reverse geocoding is success
        currentState = init_state;
      }else{
        ;
      }
      break;
    case check_gps:
      gps.encode(gpsSer.read());
      if(gps.location.lat() >= 1.0 && gps.location.lng() >= 1.0){
        // if the GPS data is appropriate, start reverse geocoding
        request_str += "?lat=";
        request_str += gps.location.lat();
        request_str += "&lon=";
        request_str += gps.location.lng();
        request_str += "&format=json&accept-language=en";
        if (https.begin(request_str)) {  // HTTPS
          https.addHeader("User-Agent", "ESP32");
          httpCode = https.GET();   // start connection and send HTTP header
          currentState = get_reverse_geocode;
          delay(500);
        }else{
          Serial.println("https.begin failed!");
        }
      }else{
        Serial.println("GPS data is inappropriate!");
      }
      break;
    case get_reverse_geocode:
      if(gps.location.lat() < 1.0 || gps.location.lng() < 1.0){
        // if gps data is inappropriate. this is just fail safe
        chunknum = 1;
        chunkStr[0] = "Chech GPS";
      }else if(httpCode == HTTP_CODE_OK || httpCode == HTTP_CODE_MOVED_PERMANENTLY){
        // reverse geocoding is success
        String payload = https.getString();
        DynamicJsonDocument doc(2048);
        deserializeJson(doc, payload);
        String place = doc["display_name"];
        Serial.println("place:" + place);
        int chunkSize = MAX_BUF_SIZE;
        chunknum = (place.length() + (MAX_BUF_SIZE/2)) /chunkSize ;
        for (int i = 0; i < place.length(); i += chunkSize) {
          static int j = 0;
          chunkStr[j] = place.substring(i, i + chunkSize);
          j++;
        }
        https.end();        
      }else {
        chunknum = 1;
        chunkStr[0] = "Com error";
      }
      currentState = send_data;
      break;
    case send_data:
      static uint8_t send_data_idx = 0;
      // if the each string length is less than MAX_BUF_SIZE bytes, fill by space
      if(chunkStr[send_data_idx].length() < MAX_BUF_SIZE){
        while (chunkStr[send_data_idx].length() < MAX_BUF_SIZE) {
          chunkStr[send_data_idx] += ' '; 
        }
      }else{
        ;
      }
      // send fixed MAX_BUF_SIZE bytes
      comPC.write(chunkStr[send_data_idx].c_str(),MAX_BUF_SIZE);
      if(++send_data_idx >= chunknum || send_data_idx > MAX_CHUNKS){
        //Serial.println("reset logic");
        send_data_idx = 0;
        currentState = init_state;
      }
      break;
    default:
      break;
  }
  delay(500);
}

// event handler for USB-Serial module
void serialEvent() {
  static int idx = 0;
  while (comPC.available()) {
    int val = comPC.read();
    buffer[idx++] = (uint8_t)val;
    if (idx == MAX_BUF_SIZE) {
      // if receive +REQPLACE, it returns RECEIVED!! 
      if( memcmp(buffer,"+REQPLACE+",MAX_BUF_SIZE) == 0 &&
          currentState <= periodic_gps_save){
        comPC.write("RECEIVED!!",MAX_BUF_SIZE);
        Serial.println("Received from USB-Serial module");
        currentState = check_gps; // change state check_gps then start reverse geocoding
      }else{
        ;
      }
      idx = 0;  // reset buffer index
    }
  }
}
