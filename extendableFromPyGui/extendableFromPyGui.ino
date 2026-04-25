/*
  ESP32 Voicemeeter Controller - V6 (Full Dynamic OS Menus + 3-Knob Timer)
*/

#include <time.h>
#include <sys/time.h>
#include <Wire.h>
#include <LiquidCrystal_I2C.h>

LiquidCrystal_I2C lcd(0x27, 16, 2);
const int backlightPin = 13;

// ======================= Custom Big Font ====================
const byte classic_serif_00[8] PROGMEM = {B11111, B11111, B11000, B00000, B00000, B00000, B00000, B00000};
const byte classic_serif_01[8] PROGMEM = {B00000, B00000, B00000, B00000, B00000, B11000, B11111, B11111};
const byte classic_serif_02[8] PROGMEM = {B11111, B00011, B00011, B00011, B00011, B00011, B00011, B11111};
const byte classic_serif_03[8] PROGMEM = {B11111, B11000, B11000, B11000, B11000, B11000, B11000, B11111};
const byte classic_serif_04[8] PROGMEM = {B11111, B00000, B00000, B00000, B00000, B00000, B11111, B11111};
const byte classic_serif_05[8] PROGMEM = {B11000, B11000, B11000, B11000, B11000, B11000, B11000, B11000};
const byte classic_serif_06[8] PROGMEM = {B11111, B11111, B00000, B00000, B00000, B00000, B00000, B11111};
const byte classic_serif_07[8] PROGMEM = {B11000, B11000, B11000, B11000, B11000, B11000, B11000, B11111};
byte classic_serif_digits[10][4] = { 
  {254, 254, 3, 2}, {254, 5, 254, 5}, {6, 2, 3, 4}, {0, 2, 1, 2}, 
  {7, 1, 254, 5}, {3, 6, 4, 2}, {3, 6, 3, 2}, {0, 2, 254, 5}, 
  {3, 2, 3, 2}, {3, 2, 4, 2} 
};

// ======================= State Management =====================
enum SystemMode { 
  MODE_NORMAL, 
  MODE_MENU, 
  MODE_SETUP_TIMER, 
  MODE_SETUP_ALARM, 
  MODE_ALARM_VIEW, 
  MODE_CONFIRM_DEL_ALARM, 
  MODE_CONFIRM_NEW_ALARM 
};
SystemMode sysMode = MODE_NORMAL;

enum ActiveApp { APP_NONE, APP_TIMER, APP_STOPWATCH };
ActiveApp activeApp = APP_NONE;
enum DisplayMode { DISP_CLOCK, DISP_FADER, DISP_EQ, DISP_MENU, DISP_TIMER, DISP_STOPWATCH, DISP_SETUP };
DisplayMode currentDispMode = DISP_CLOCK;

int currentMenuLevel = 0; // 0=Main, 1=ClockTools, 2=CustomCategory
int menuIndex = 0;
int activeCategory = 0; // Tracks which dynamic category is open

// Dynamic Menu Storage
const int MAX_CATS = 4;
const int MAX_MACS_PER_CAT = 6;
String catNames[MAX_CATS];
String macNames[MAX_CATS][MAX_MACS_PER_CAT];
int macCounts[MAX_CATS] = {0};
int numCats = 0;

const int CLOCK_ITEMS = 3;
String clockMenuItems[CLOCK_ITEMS] = {"Timer", "Stopwatch", "Alarm"};

int getMaxMenuItems() {
  if(currentMenuLevel == 0) return 2 + numCats; // Clock + [Dynamic Cats] + System Power
  if(currentMenuLevel == 1) return CLOCK_ITEMS;
  if(currentMenuLevel == 2) return (macCounts[activeCategory] > 0) ? macCounts[activeCategory] : 1; 
  return 1;
}

// Generalized Soft Takeover
bool knobLocked[5] = {false, false, false, false, false}; 
int lastKnownAudioRaw[5] = {0};
int lastMenuScrollRaw = 0;
unsigned long lastActivityTime = 0;
unsigned long lastDisplayUpdate = 0;
int activeAnalogIndex = -1;

// Dynamic Settings
unsigned long backlightHoldTime = 1000;
unsigned long backlightFadeTime = 1000;
int analogThreshold = 30;
int menuScrollSensitivity = 250;

// Hardware Pins
#define NUM_ANALOG 5
#define NUM_TOUCH 5
#define NUM_LED 4
#define ANALOG_SAMPLES 10

const int pinBass = 34; const int pinMid = 35;
const int pinTreble = 32; 
const int pinMicGain = 33; const int pinVaio3Gain = 36;
const int touchPins[NUM_TOUCH] = {25, 26, 27, 14, 12};
const int ledPins[NUM_LED] = {19, 18, 5, 17};
int analogPins[NUM_ANALOG] = {pinBass, pinMid, pinTreble, pinMicGain, pinVaio3Gain};
String analogNames[NUM_ANALOG] = {"Bass", "Mid", "Treble", "Mic", "VAIO3"};
const char* analogSerialNames[NUM_ANALOG] = {"a0","a1","a2","a3","a4"}; 
const char* touchNames[NUM_TOUCH] = {"t1","t2","t3","t4","restart"};

int analogValues[NUM_ANALOG] = {0};
int prevAnalogValues[NUM_ANALOG] = {0};
int analogSamples[NUM_ANALOG][ANALOG_SAMPLES] = {{0}};
int sampleIndex[NUM_ANALOG] = {0};

bool currentTouch[NUM_TOUCH] = {false};
bool prevTouch[NUM_TOUCH] = {false};
unsigned long touchPressTime[NUM_TOUCH] = {0};
bool touchHandled[NUM_TOUCH] = {false};
int ledStates[NUM_LED] = {0};
bool timeSynced = false;

// Clock Tools Variables
unsigned long timerStartMillis = 0;
long timerDurationSeconds = 0; 
bool stopwatchRunning = false;
unsigned long stopwatchStartMillis = 0;
unsigned long stopwatchElapsed = 0;
unsigned long lastT4PressTime = 0; 
int setupVal1 = 0; // Hours for timer / HH for alarm
int setupVal2 = 0; // Minutes for timer / MM for alarm
int setupVal3 = 0; // Seconds for timer
int alarmHH = -1; int alarmMM = -1;
bool alarmTriggeredToday = false;
bool isAlarmFlashing = false;

// ======================= Setup ================================
void setup() {
  Serial.begin(115200);
  Wire.begin(21, 22);
  lcd.init();
  lcd.backlight(); 
  pinMode(backlightPin, OUTPUT);
  set_font_classic_serif(); 
  
  setenv("TZ", "IST-5:30", 1);
  tzset();

  lcd.clear();
  lcd.print("Waiting for PC...");

  for(int i=0; i<NUM_LED; i++){ pinMode(ledPins[i],OUTPUT); }
  for(int i=0; i<NUM_TOUCH; i++){ pinMode(touchPins[i],INPUT); prevTouch[i] = digitalRead(touchPins[i]); }
  for(int i=0; i<NUM_ANALOG; i++){
    int val = analogRead(analogPins[i]);
    for(int j=0; j<ANALOG_SAMPLES; j++) analogSamples[i][j] = val;
    prevAnalogValues[i] = val; analogValues[i] = val;
    lastKnownAudioRaw[i] = val; 
  }
}

void set_font_classic_serif() {
  byte buffer[8];
  memcpy_P(buffer, classic_serif_00, 8); lcd.createChar(0, buffer);
  memcpy_P(buffer, classic_serif_01, 8); lcd.createChar(1, buffer);
  memcpy_P(buffer, classic_serif_02, 8); lcd.createChar(2, buffer);
  memcpy_P(buffer, classic_serif_03, 8); lcd.createChar(3, buffer);
  memcpy_P(buffer, classic_serif_04, 8); lcd.createChar(4, buffer);
  memcpy_P(buffer, classic_serif_05, 8); lcd.createChar(5, buffer);
  memcpy_P(buffer, classic_serif_06, 8); lcd.createChar(6, buffer);
  memcpy_P(buffer, classic_serif_07, 8); lcd.createChar(7, buffer);
}

// ======================= Loop =================================
void loop() {
  processSerialInput();
  if (timeSynced) {
    checkAlarm();
    readAnalogInputs();
    readGestures();
    handleBacklightFade();
    updateDisplay();
  }
  for(int i=0; i<NUM_LED; i++) digitalWrite(ledPins[i], ledStates[i] ? HIGH : LOW);
  delay(2);
}

void triggerActivity() {
  lastActivityTime = millis();
  isAlarmFlashing = false; 
}

void handleBacklightFade() {
  if (isAlarmFlashing) { analogWrite(backlightPin, (millis() / 500) % 2 == 0 ? 255 : 0); return; }
  unsigned long elapsed = millis() - lastActivityTime;
  if(sysMode != MODE_NORMAL || activeApp != APP_NONE) { analogWrite(backlightPin, 255); return; }
  
  if (elapsed <= backlightHoldTime) { 
    analogWrite(backlightPin, 255);
  } 
  else if (elapsed > backlightHoldTime && elapsed <= (backlightHoldTime + backlightFadeTime)) {
    float progress = (float)(elapsed - backlightHoldTime) / backlightFadeTime;
    analogWrite(backlightPin, ((1.0 - progress) * (1.0 - progress)) * 255);
  } else { 
    analogWrite(backlightPin, 0);
  }
}

void checkAlarm() {
  if (alarmHH == -1) return;
  struct tm timeinfo;
  if(!getLocalTime(&timeinfo, 10)) return;
  if (timeinfo.tm_hour == alarmHH && timeinfo.tm_min == alarmMM) {
    if (!alarmTriggeredToday) { isAlarmFlashing = true; alarmTriggeredToday = true; }
  } else { 
    alarmTriggeredToday = false;
  }
}

// ======================= Analog Logic =======================
void readAnalogInputs() {
  bool audioChanged = false;
  for(int i=0; i<NUM_ANALOG; i++){
    analogSamples[i][sampleIndex[i]] = analogRead(analogPins[i]);
    sampleIndex[i] = (sampleIndex[i]+1) % ANALOG_SAMPLES;
    long sum=0;
    for(int j=0; j<ANALOG_SAMPLES; j++) sum += analogSamples[i][j];
    analogValues[i] = sum / ANALOG_SAMPLES;

    // Menu Scrolling
    if (i == 1 && sysMode == MODE_MENU) {
      if (abs(analogValues[i] - lastMenuScrollRaw) > 200) { 
        triggerActivity();
        lastMenuScrollRaw = analogValues[i];
        menuIndex = map(analogValues[i], 0, 4095, 0, getMaxMenuItems() - 1);
        lcd.clear();
      }
      prevAnalogValues[i] = analogValues[i]; continue;
    }

    // Setup Modes
    if (sysMode == MODE_SETUP_TIMER || sysMode == MODE_SETUP_ALARM) {
      if (i == 0) { // Bass -> Hours
        setupVal1 = map(analogValues[i], 0, 4095, 0, sysMode == MODE_SETUP_TIMER ? 99 : 23);
        if (abs(analogValues[i] - prevAnalogValues[i]) > analogThreshold) { triggerActivity(); lcd.clear(); }
        prevAnalogValues[i] = analogValues[i];
        continue;
      }
      if (i == 1) { // Mid -> Minutes
        setupVal2 = map(analogValues[i], 0, 4095, 0, 59);
        if (abs(analogValues[i] - prevAnalogValues[i]) > analogThreshold) { triggerActivity(); lcd.clear(); }
        prevAnalogValues[i] = analogValues[i];
        continue;
      }
      if (i == 2 && sysMode == MODE_SETUP_TIMER) { // Treble -> Seconds (Timer Only)
        setupVal3 = map(analogValues[i], 0, 4095, 0, 59);
        if (abs(analogValues[i] - prevAnalogValues[i]) > analogThreshold) { triggerActivity(); lcd.clear(); }
        prevAnalogValues[i] = analogValues[i];
        continue;
      }
    }

    // Soft Takeover
    if (knobLocked[i] && sysMode == MODE_NORMAL) {
      if (abs(analogValues[i] - lastKnownAudioRaw[i]) < 150) {
        knobLocked[i] = false;
        lcd.clear(); lcd.setCursor(0,0); lcd.print(analogNames[i] + " Unlocked"); delay(300); lcd.clear();
      } else { 
        prevAnalogValues[i] = analogValues[i]; continue;
      }
    }

    // Normal Audio Fader
    if(abs(analogValues[i] - prevAnalogValues[i]) > analogThreshold){
      audioChanged = true;
      prevAnalogValues[i] = analogValues[i]; triggerActivity();
      if(sysMode == MODE_NORMAL) {
        activeAnalogIndex = i;
        DisplayMode newMode = (activeAnalogIndex < 3) ? DISP_EQ : DISP_FADER;
        if (currentDispMode != newMode) { currentDispMode = newMode; lcd.clear(); }
      }
      lastKnownAudioRaw[i] = analogValues[i];
    }
  }

  if(audioChanged && sysMode == MODE_NORMAL){
    String msg="ANALOG:";
    for(int i=0; i<NUM_ANALOG; i++){
      if(knobLocked[i]) continue; 
      msg += String(analogSerialNames[i])+"="+String(analogValues[i]) + ";";
    }
    Serial.println(msg);
  }
}

// ======================= Gesture Logic =======================
void readGestures() {
  for(int i=0; i<NUM_TOUCH; i++){
    currentTouch[i] = digitalRead(touchPins[i]);
    if (currentTouch[i] && !prevTouch[i]) { touchPressTime[i] = millis(); touchHandled[i] = false; triggerActivity(); }
    if (currentTouch[i] && !touchHandled[i] && (millis() - touchPressTime[i] > 600)) { touchHandled[i] = true; executeLongPress(i); }
    if (!currentTouch[i] && prevTouch[i]) {
      if (!touchHandled[i] && (millis() - touchPressTime[i] > 50)) executeShortPress(i);
    }
    prevTouch[i] = currentTouch[i];
  }
}

void executeLongPress(int btnIndex) {
  if (btnIndex == 3) { // T4 Long Press
    if (sysMode == MODE_NORMAL) {
      sysMode = MODE_MENU;
      currentDispMode = DISP_MENU; currentMenuLevel = 0; menuIndex = 0;
      knobLocked[1] = true; lastMenuScrollRaw = analogValues[1]; lcd.clear();
    } 
    else if (sysMode == MODE_ALARM_VIEW) { 
      sysMode = MODE_CONFIRM_NEW_ALARM;
      lcd.clear();
    }
    else { exitMenu(); }
  }
  else if (btnIndex == 0) { // T1 Long Press
    Serial.println("CMD:open_config");
    lcd.clear(); lcd.setCursor(0,0); lcd.print("Opening Web UI"); delay(800); lcd.clear();
  }
  else if (btnIndex == 2) { // T3 Long Press
    if (sysMode == MODE_ALARM_VIEW) { 
      sysMode = MODE_CONFIRM_DEL_ALARM;
      lcd.clear();
    }
  }
}

void executeShortPress(int btnIndex) {
  if (isAlarmFlashing) { isAlarmFlashing = false; return; }

  // ---------------- NORMAL MODE ----------------
  if (sysMode == MODE_NORMAL) {
    if (activeApp == APP_STOPWATCH && btnIndex == 3) { 
      if (millis() - lastT4PressTime < 400) { 
        stopwatchElapsed = 0; stopwatchRunning = false; lcd.clear(); 
      } 
      else { 
        if (stopwatchRunning) { stopwatchRunning = false; } 
        else { stopwatchStartMillis = millis() - stopwatchElapsed; stopwatchRunning = true; }
      }
      lastT4PressTime = millis(); return;
    }
    if (btnIndex == 2 && activeApp != APP_NONE) {
      activeApp = APP_NONE;
      timerDurationSeconds = 0; stopwatchRunning = false; stopwatchElapsed = 0; lcd.clear(); return;
    }
    if (activeApp == APP_NONE) { Serial.println("TOUCH:" + String(touchNames[btnIndex]) + "=1"); }
    return;
  }

  // ---------------- CONFIRMATION PROMPTS ----------------
  if (sysMode == MODE_CONFIRM_DEL_ALARM) {
    if (btnIndex == 3) { // T4 = YES (Delete)
      alarmHH = -1; alarmMM = -1; alarmTriggeredToday = false;
      lcd.clear(); lcd.print("Alarm Deleted!"); delay(1000);
      sysMode = MODE_MENU; lcd.clear();
    } else if (btnIndex == 2) { // T3 = NO (Cancel)
      sysMode = MODE_ALARM_VIEW; lcd.clear();
    }
    return;
  }
  
  if (sysMode == MODE_CONFIRM_NEW_ALARM) {
    if (btnIndex == 3) { // T4 = YES (Overwrite)
      sysMode = MODE_SETUP_ALARM;
      knobLocked[0] = true; knobLocked[1] = true; 
      setupVal1 = alarmHH; setupVal2 = alarmMM;
      lcd.clear();
    } else if (btnIndex == 2) { // T3 = NO (Cancel)
      sysMode = MODE_ALARM_VIEW; lcd.clear();
    }
    return;
  }

  // ---------------- VIEW ALARM MODE ----------------
  if (sysMode == MODE_ALARM_VIEW) {
    if (btnIndex == 2) { sysMode = MODE_MENU; lcd.clear(); } // T3 Short = Go Back
    return;
  }

  // ---------------- SETUP MODES (Setting the Time) ----------------
  if (sysMode == MODE_SETUP_TIMER || sysMode == MODE_SETUP_ALARM) {
    if (btnIndex == 3) { // T4 = CONFIRM TIME
      if (sysMode == MODE_SETUP_TIMER) {
        timerDurationSeconds = (setupVal1 * 3600L) + (setupVal2 * 60L) + setupVal3;
        timerStartMillis = millis(); activeApp = APP_TIMER;
      } else {
        alarmHH = setupVal1; alarmMM = setupVal2; alarmTriggeredToday = false; 
        lcd.clear(); lcd.print("Alarm Saved!"); delay(1000);
      }
      exitMenu();
    }
    if (btnIndex == 2) { sysMode = MODE_MENU; lcd.clear(); } // T3 = CANCEL SETUP
    return;
  }

  // ---------------- MENU NAVIGATION ----------------
  if (sysMode == MODE_MENU) {
    if (btnIndex == 0) { 
      menuIndex--; if (menuIndex < 0) menuIndex = getMaxMenuItems() - 1; lcd.clear();
    } 
    if (btnIndex == 1) { 
      menuIndex++; if (menuIndex >= getMaxMenuItems()) menuIndex = 0; lcd.clear();
    } 
    
    if (btnIndex == 3) { // T4 = ENTER
      if (currentMenuLevel == 0) { 
        if (menuIndex == 0) { currentMenuLevel = 1; menuIndex = 0; lcd.clear(); } 
        else if (menuIndex > 0 && menuIndex <= numCats) { 
          activeCategory = menuIndex - 1; currentMenuLevel = 2; menuIndex = 0; lcd.clear(); 
        }
        else if (menuIndex == numCats + 1) { Serial.println("CMD:sleep"); } 
      }
      else if (currentMenuLevel == 1) { // CLOCK TOOLS
        if (menuIndex == 0) { 
          sysMode = MODE_SETUP_TIMER;
          currentDispMode = DISP_SETUP; 
          knobLocked[0] = true; knobLocked[1] = true; knobLocked[2] = true; 
          setupVal1 = 0; setupVal2 = 0; setupVal3 = 0; 
          lcd.clear();
        }
        else if (menuIndex == 1) { 
          activeApp = APP_STOPWATCH; stopwatchElapsed = 0;
          stopwatchRunning = true; stopwatchStartMillis = millis(); exitMenu(); 
        }
        else if (menuIndex == 2) { 
          if (alarmHH != -1) { 
            sysMode = MODE_ALARM_VIEW;
            currentDispMode = DISP_SETUP; lcd.clear(); 
          } else { 
            sysMode = MODE_SETUP_ALARM;
            currentDispMode = DISP_SETUP; 
            knobLocked[0] = true; knobLocked[1] = true; 
            setupVal1 = 0; setupVal2 = 0; lcd.clear();
          }
        }
      }
      else if (currentMenuLevel == 2) { // MACROS
        if (macCounts[activeCategory] > 0) {
          Serial.println("CMD:mac_" + String(activeCategory) + "_" + String(menuIndex));
          lcd.setCursor(14,1); lcd.print("OK"); delay(500); lcd.setCursor(14,1); lcd.print("  ");
        }
      }
    }
    if (btnIndex == 2) { // T3 = BACK
      if (currentMenuLevel > 0) { currentMenuLevel = 0; menuIndex = 0; lcd.clear(); } 
      else { exitMenu(); }
    }
  }
}

void exitMenu() {
  sysMode = MODE_NORMAL;
  lcd.clear(); lcd.setCursor(0,0); lcd.print("Match Knobs"); lcd.setCursor(0,1); lcd.print("to unlock audio"); delay(1000); lcd.clear();
}

// ======================= Display Logic ========================
void processSerialInput() {
  while(Serial.available()) {
    String line = Serial.readStringUntil('\n'); line.trim();
    if (line == "PING") { Serial.println("PONG"); }
    else if(line.startsWith("TIME:")) {
      long epoch = line.substring(5).toInt();
      struct timeval tv; tv.tv_sec = epoch; tv.tv_usec = 0;
      settimeofday(&tv, NULL);
      if (!timeSynced) { lcd.clear(); timeSynced = true; triggerActivity(); }
    }
    // ---> RESTORED LABEL PARSER <---
    else if (line.startsWith("LBL:")) {
      line.remove(0, 4);
      for (int i = 0; i < NUM_ANALOG; i++) {
        String key = String(i) + "=";
        int startIdx = line.indexOf(key);
        if (startIdx != -1) {
          int valIdx = startIdx + key.length();
          int endIdx = line.indexOf(';', valIdx);
          analogNames[i] = (endIdx == -1) ? line.substring(valIdx) : line.substring(valIdx, endIdx);
        }
      }
    }
    // ---> RESTORED LED PARSER <---
    else if (line.startsWith("LED:")) {
      line.remove(0, 4);
      for (int i = 0; i < NUM_LED; i++) {
        String key = "t" + String(i + 1) + "=";
        int startIdx = line.indexOf(key);
        if (startIdx != -1) {
          ledStates[i] = line.substring(startIdx + key.length(), startIdx + key.length() + 1).toInt();
        }
      }
    }
    // ---> RESTORED HARDWARE CONFIG PARSER <---
    else if (line.startsWith("CFG:")) {
      line.remove(0, 4);
      int holdIdx = line.indexOf("hold=");
      if (holdIdx != -1) backlightHoldTime = line.substring(holdIdx + 5, line.indexOf(';', holdIdx)).toInt();
      
      int fadeIdx = line.indexOf("fade=");
      if (fadeIdx != -1) backlightFadeTime = line.substring(fadeIdx + 5, line.indexOf(';', fadeIdx)).toInt();
      
      int tolIdx = line.indexOf("tol=");
      if (tolIdx != -1) {
        int endIdx = line.indexOf(';', tolIdx);
        analogThreshold = (endIdx == -1) ? line.substring(tolIdx + 4).toInt() : line.substring(tolIdx + 4, endIdx).toInt();
      }
      
      int sensIdx = line.indexOf("sens=");
      if (sensIdx != -1) {
        int endIdx = line.indexOf(';', sensIdx);
        menuScrollSensitivity = (endIdx == -1) ? line.substring(sensIdx + 5).toInt() : line.substring(sensIdx + 5, endIdx).toInt();
      }
    }
    // ---> DYNAMIC MENU PARSERS (V6) <---
    else if(line.startsWith("CAT:")) {
      line.remove(0,4);
      numCats = 0;
      for(int i=0; i<MAX_CATS; i++){
        String key = String(i) + "=";
        int start = line.indexOf(key);
        if(start != -1){
          int valIndex = start + key.length();
          int end = line.indexOf(';', valIndex);
          catNames[i] = (end == -1) ? line.substring(valIndex) : line.substring(valIndex, end);
          numCats++;
        }
      }
    }
    else if(line.startsWith("MAC:")) {
      line.remove(0,4);
      int eqIdx = line.indexOf('=');
      if(eqIdx != -1) {
        int catIdx = line.substring(0, eqIdx).toInt();
        if(catIdx >= 0 && catIdx < MAX_CATS) {
          String macs = line.substring(eqIdx + 1);
          macCounts[catIdx] = 0;
          int start = 0;
          while(start < macs.length() && macCounts[catIdx] < MAX_MACS_PER_CAT) {
            int pipe = macs.indexOf('|', start);
            if(pipe == -1) {
              macNames[catIdx][macCounts[catIdx]++] = macs.substring(start);
              break;
            } else {
              macNames[catIdx][macCounts[catIdx]++] = macs.substring(start, pipe);
              start = pipe + 1;
            }
          }
        }
      }
    }
  }
}

void updateDisplay() {
  if (sysMode == MODE_NORMAL && millis() - lastActivityTime > 1500) { 
    DisplayMode targetIdle = DISP_CLOCK;
    if (activeApp == APP_TIMER) targetIdle = DISP_TIMER;
    else if (activeApp == APP_STOPWATCH) targetIdle = DISP_STOPWATCH;
    if (currentDispMode != targetIdle) { currentDispMode = targetIdle; lcd.clear(); }
  }

  if (millis() - lastDisplayUpdate < 100) return;
  lastDisplayUpdate = millis();
  
  if (sysMode == MODE_MENU) { drawMenu(); } 
  else if (sysMode == MODE_SETUP_TIMER || sysMode == MODE_SETUP_ALARM || 
           sysMode == MODE_ALARM_VIEW || sysMode == MODE_CONFIRM_DEL_ALARM || 
           sysMode == MODE_CONFIRM_NEW_ALARM) { 
    drawSetup();
  }
  else {
    if (currentDispMode == DISP_CLOCK) drawClock();
    else if (currentDispMode == DISP_TIMER) drawTimer();
    else if (currentDispMode == DISP_STOPWATCH) drawStopwatch();
    else if (currentDispMode == DISP_FADER) drawFader(activeAnalogIndex);
    else if (currentDispMode == DISP_EQ) drawEQ(activeAnalogIndex);
  }
}

void drawMenu() {
  lcd.setCursor(0,0);
  if(currentMenuLevel == 0) { 
    lcd.print("> MAIN MENU      ");
    lcd.setCursor(0,1); 
    if (menuIndex == 0) lcd.print(" Clock Tools    ");
    else if (menuIndex > 0 && menuIndex <= numCats) lcd.print(" " + catNames[menuIndex - 1] + "   ");
    else if (menuIndex == numCats + 1) lcd.print(" System Power   ");
  }
  else if(currentMenuLevel == 1) { 
    lcd.print("> CLOCK TOOLS    "); lcd.setCursor(0,1);
    lcd.print(" " + clockMenuItems[menuIndex] + "   "); 
  }
  else if(currentMenuLevel == 2) { 
    lcd.print("> " + catNames[activeCategory] + "      ");
    lcd.setCursor(0,1); 
    if (macCounts[activeCategory] > 0) lcd.print(" " + macNames[activeCategory][menuIndex] + "   ");
    else lcd.print(" (Empty)        ");
  }
}

void drawSetup() {
  lcd.setCursor(0,0);
  if (sysMode == MODE_SETUP_TIMER) {
    // Big Digits for Hours and Minutes
    printBigDigit(setupVal1 / 10, 0); 
    printBigDigit(setupVal1 % 10, 2);
    lcd.setCursor(4, 0); lcd.print("."); 
    lcd.setCursor(4, 1); lcd.print(".");
    printBigDigit(setupVal2 / 10, 5); 
    printBigDigit(setupVal2 % 10, 7);

    // Small Text for Seconds
    char buf[8];
    sprintf(buf, "%02ds", setupVal3);
    lcd.setCursor(10, 0); lcd.print("TmrSet");
    lcd.setCursor(11, 1); lcd.print(buf);
  } 
  else if (sysMode == MODE_ALARM_VIEW) {
    char buf[17];
    sprintf(buf, "Alrm %02d:%02d Set ", alarmHH, alarmMM);
    lcd.print(buf);
    lcd.setCursor(0,1);
    lcd.print("Hold T4:New T3:X");
  }
  else if (sysMode == MODE_CONFIRM_DEL_ALARM) {
    lcd.print("Delete Alarm?   ");
    lcd.setCursor(0,1);
    lcd.print("T4=Yes    T3=No ");
  }
  else if (sysMode == MODE_CONFIRM_NEW_ALARM) {
    lcd.print("Overwrite Alrm? ");
    lcd.setCursor(0,1);
    lcd.print("T4=Yes    T3=No ");
  }
  else if (sysMode == MODE_SETUP_ALARM) {
    lcd.print("Set Alarm HH:MM:");
    lcd.setCursor(0,1);
    char buffer[20]; sprintf(buffer, "   %02d : %02d   ", setupVal1, setupVal2);
    lcd.print(buffer);
  }
}

void drawTimer() {
  long elapsed = (millis() - timerStartMillis) / 1000;
  long displayTime = timerDurationSeconds - elapsed;
  if (displayTime <= 0) { activeApp = APP_NONE; displayTime = 0; lcd.clear(); } 

  // Break total seconds down into H, M, S
  int h = displayTime / 3600; 
  int m = (displayTime % 3600) / 60; 
  int s = displayTime % 60;
  
  // Render Big Digits for Hours and Minutes
  printBigDigit(h / 10, 0); 
  printBigDigit(h % 10, 2);
  lcd.setCursor(4, 0); lcd.print("."); 
  lcd.setCursor(4, 1); lcd.print(".");
  printBigDigit(m / 10, 5); 
  printBigDigit(m % 10, 7);

  // Render Small Text for Seconds
  char buf[8];
  sprintf(buf, "%02ds ", s);
  lcd.setCursor(10, 0); lcd.print(" Timer");
  lcd.setCursor(11, 1); lcd.print(buf);
}

void drawStopwatch() {
  if (stopwatchRunning) { stopwatchElapsed = millis() - stopwatchStartMillis; }
  long totalSecs = stopwatchElapsed / 1000;
  int m = totalSecs / 60; int s = totalSecs % 60;
  
  printBigDigit(m / 10, 1); printBigDigit(m % 10, 4);
  lcd.setCursor(7, 0); lcd.print(stopwatchRunning ? "." : " "); 
  lcd.setCursor(7, 1); lcd.print(stopwatchRunning ? "." : " ");
  printBigDigit(s / 10, 9);
  printBigDigit(s % 10, 12);
}

void printBigDigit(int digit, int col) {
  byte tl = classic_serif_digits[digit][0]; byte tr = classic_serif_digits[digit][1];
  byte bl = classic_serif_digits[digit][2]; byte br = classic_serif_digits[digit][3];
  lcd.setCursor(col, 0); lcd.write(tl == 254 ? 32 : tl);
  lcd.write(tr == 254 ? 32 : tr);
  lcd.setCursor(col, 1); lcd.write(bl == 254 ? 32 : bl);
  lcd.write(br == 254 ? 32 : br);
}

void drawClock() {
  struct tm timeinfo;
  if(!getLocalTime(&timeinfo, 10)) return;
  int h = timeinfo.tm_hour; int m = timeinfo.tm_min;
  printBigDigit(h / 10, 1); printBigDigit(h % 10, 4);
  lcd.setCursor(7, 0); lcd.print(".");
  lcd.setCursor(7, 1); lcd.print(".");
  printBigDigit(m / 10, 9); printBigDigit(m % 10, 12);
}

void drawFader(int index) {
  int raw = analogValues[index];
  int db = map(raw, 0, 4095, -60, 12);
  int blocks = map(raw, 0, 4095, 0, 16);
  lcd.setCursor(0, 0); lcd.print(analogNames[index]);
  lcd.print(" ");
  if (db > 0) lcd.print("+"); lcd.print(db); lcd.print("dB   "); 
  lcd.setCursor(0, 1);
  for(int c=0; c<16; c++) { lcd.write(c < blocks ? (byte)255 : ' '); }
}

void drawEQ(int index) {
  int raw = analogValues[index];
  int val = map(raw, 0, 4095, -12, 12);
  int blocks = map(raw, 0, 4095, -8, 8);
  lcd.setCursor(0, 0); lcd.print(analogNames[index]); lcd.print(" ");
  if (val > 0) lcd.print("+"); lcd.print(val);
  lcd.print("    "); 
  lcd.setCursor(0, 1);
  for(int c=0; c<16; c++) {
    if (blocks < 0 && c >= (8 + blocks) && c < 8) lcd.write((byte)255);
    else if (blocks > 0 && c >= 8 && c < (8 + blocks)) lcd.write((byte)255);
    else if (c == 7 || c == 8) lcd.print('-'); else lcd.print(' ');
  }
}