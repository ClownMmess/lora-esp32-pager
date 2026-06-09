#include <SPI.h> 
#include <Wire.h>
#include <LiquidCrystal_I2C.h>
#include <ESP8266WiFi.h>
#include <RadioLib.h>
#include <PS2Keyboard.h>
#include <vector>

// ==========================================
// 1. НАСТРОЙКИ ПИНОВ И ОБОРУДОВАНИЯ
// ==========================================
#define LORA_NSS  1   
#define LORA_DIO9 15  
#define LORA_BUSY 16  
#define LORA_RST  3   

#define KEY_DAT   4   
#define KEY_CLK   5   

LiquidCrystal_I2C lcd(0x27, 16, 2);
LR1120 radio = new Module(LORA_NSS, LORA_DIO9, LORA_RST, LORA_BUSY, SPI);
PS2Keyboard keyboard;

// ==========================================
// 2. ГЛОБАЛЬНЫЕ ПЕРЕМЕННЫЕ
// ==========================================
const float VOLTAGE_COEF = 0.00915; 
float filteredVolts = 0.0; 
int currentDisplayPercent = 0;
unsigned long lastBatteryUpdate = 0; 

int myNodeID = 0;               
String myNickname = ""; 
volatile bool receivedFlag = false;

const int HISTORY_SIZE = 30;
long seenMessages[HISTORY_SIZE];
int historyIndex = 0;

bool isRussian = true;  
bool isCapsLock = false; 
std::vector<String> inputChars; 

// --- ПЕРЕМЕННЫЕ ИНТЕРФЕЙСА ---
bool isBooting = true;           
String lastIncomingMsg = "Ожидание..."; 
bool isTempMsg = false;          
int scrollPos = 0;               
int scrollCycles = 0;            
bool isScrolling = false;        
unsigned long lastScrollTime = 0;

// --- АНИМАЦИЯ ЗАРЯДКИ ---
byte batAnimFrame = 0;
unsigned long lastAnimTime = 0;
bool isCharging = false; 

// ==========================================
// 3. КОНВЕРТЕР UTF-8 -> КОДИРОВКА ЭКРАНА
// ==========================================
String utf8ToLCD(String text) {
  String res = "";
  const unsigned char mapped[64] = {
    'A', 0xA0, 'B', 0xA1, 0xE0, 'E', 0xA3, 0xA4, 0xA5, 0xA6, 'K', 0xA7, 'M', 'H', 'O', 0xA8, 
    'P', 'C', 'T', 0xA9, 0xAA, 'X', 0xE1, 0xAB, 0xAC, 0xE2, 0xAD, 0xAE, 'b', 0xAF, 0xB0, 0xB1, 
    'a', 0xB2, 0xB3, 0xB4, 0xE3, 'e', 0xB6, 0xB7, 0xB8, 0xB9, 0xBA, 0xBB, 0xBC, 0xBD, 'o', 0xBE, 
    'p', 'c', 0xBF, 'y', 0xE4, 'x', 0xE5, 0xC0, 0xC1, 0xE6, 0xC2, 0xC3, 0xC4, 0xC5, 0xC6, 0xC7  
  };
  for (int i = 0; i < text.length(); i++) {
    unsigned char c = text[i];
    if (c == 0xD0 && i + 1 < text.length()) { 
      i++; c = text[i];
      if (c == 0x81) res += (char)0xA2; 
      else if (c >= 0x90 && c <= 0xBF) res += (char)mapped[c - 0x90];
    } else if (c == 0xD1 && i + 1 < text.length()) { 
      i++; c = text[i];
      if (c == 0x91) res += (char)0xB5; 
      else if (c >= 0x80 && c <= 0x8F) res += (char)mapped[c - 0x80 + 48];
    } else {
      res += (char)c; 
    }
  }
  return res;
}

void lcdPrintRus(String text, int padTo = 0) {
  int printedChars = 0;
  String lcdMsg = utf8ToLCD(text);
  for(int i=0; i<lcdMsg.length(); i++) {
    if (padTo > 0 && printedChars >= padTo) break;
    lcd.write(lcdMsg[i]);
    printedChars++;
  }
  while(padTo > 0 && printedChars < padTo) {
    lcd.write(' ');
    printedChars++;
  }
}

void showMessage(String msg, bool temp = false) {
  lastIncomingMsg = msg;
  isTempMsg = temp;
  scrollPos = 0;
  scrollCycles = 0;
  isScrolling = false; 
  lastScrollTime = millis(); 
  updateScreenUI();
}

// ==========================================
// 4. МАТЕМАТИКА БАТАРЕИ
// ==========================================
int getRealBatteryPercent(float voltage) {
  if (voltage >= 8.3) return 100;
  if (voltage <= 6.0) return 0;
  float vPoints[] = {6.0, 6.8, 7.2, 7.4, 7.6, 8.0, 8.3};
  int pPoints[]   = {0,   5,   20,  50,  70,  90,  100};
  for (int i = 0; i < 6; i++) {
    if (voltage >= vPoints[i] && voltage <= vPoints[i+1]) {
      float vRange = vPoints[i+1] - vPoints[i];
      int pRange = pPoints[i+1] - pPoints[i];
      float excess = voltage - vPoints[i];
      return pPoints[i] + (int)((excess / vRange) * pRange);
    }
  }
  return 0; 
}

// ==========================================
// 5. ОТРИСОВКА ЭКРАНА 
// ==========================================
void updateScreenUI() {
  lcd.setCursor(0, 0);
  String lcdMsg = utf8ToLCD(lastIncomingMsg);
  String visibleMsg = "";
  
  if (lcdMsg.length() <= 12) {
    visibleMsg = lcdMsg;
  } else {
    String fullScroll = lcdMsg + "   " + lcdMsg;
    visibleMsg = fullScroll.substring(scrollPos, scrollPos + 12);
  }
  
  for(int i = 0; i < 12; i++) {
    if(i < visibleMsg.length()) lcd.write(visibleMsg[i]);
    else lcd.write(' ');
  }
  
  if (isCharging) { 
    lcd.print("  "); 
    lcd.write((uint8_t)batAnimFrame);
    lcd.print(" ");
  } else {
    String batStr = String(currentDisplayPercent) + "%";
    while (batStr.length() < 4) batStr = " " + batStr; 
    lcd.print(batStr);
  }

  lcd.setCursor(0, 1);
  if (isBooting) {
      lcd.print("                ");
  } else if (inputChars.size() == 0) {
      String prompt = isRussian ? (isCapsLock ? "[РУ] КАПС..." : "[РУ] Ввод...") : (isCapsLock ? "[EN] CAPS..." : "[EN] Type...");
      lcdPrintRus(prompt, 16);
  } else {
      String typedStr = "";
      int startIdx = (inputChars.size() > 16) ? inputChars.size() - 16 : 0;
      for (int i = startIdx; i < inputChars.size(); i++) typedStr += inputChars[i];
      lcdPrintRus(typedStr, 16);
  }
}

// ==========================================
// 6. КЛАВИАТУРА И РАСКЛАДКА
// ==========================================
String us2ru(char c) {
  if (c == '\\') return "/";
  if (!isRussian) return String(c); 
  switch (c) {
    case 'q': return "й"; case 'w': return "ц"; case 'e': return "у"; case 'r': return "к"; case 't': return "е"; case 'y': return "н";
    case 'u': return "г"; case 'i': return "ш"; case 'o': return "щ"; case 'p': return "з"; case '[': return "х"; case ']': return "ъ";
    case 'a': return "ф"; case 's': return "ы"; case 'd': return "в"; case 'f': return "а"; case 'g': return "п"; case 'h': return "р";
    case 'j': return "о"; case 'k': return "л"; case 'l': return "д"; case ';': return "ж"; case '\'': return "э";
    case 'z': return "я"; case 'x': return "ч"; case 'c': return "с"; case 'v': return "м"; case 'b': return "и"; case 'n': return "т";
    case 'm': return "ь"; case ',': return "б"; case '.': return "ю"; case '`': return "ё";
    case 'Q': return "Й"; case 'W': return "Ц"; case 'E': return "У"; case 'R': return "К"; case 'T': return "Е"; case 'Y': return "Н";
    case 'U': return "Г"; case 'I': return "Ш"; case 'O': return "Щ"; case 'P': return "З"; case '{': return "Х"; case '}': return "Ъ";
    case 'A': return "Ф"; case 'S': return "Ы"; case 'D': return "В"; case 'F': return "А"; case 'G': return "П"; case 'H': return "Р";
    case 'J': return "О"; case 'K': return "Л"; case 'L': return "Д"; case ':': return "Ж"; case '"': return "Э";
    case 'Z': return "Я"; case 'X': return "Ч"; case 'C': return "С"; case 'V': return "М"; case 'B': return "И"; case 'N': return "Т";
    case 'M': return "Ь"; case '<': return "Б"; case '>': return "Ю"; case '~': return "Ё";
    case '@': return "\""; case '#': return "№"; case '$': return ";"; case '^': return ":"; case '&': return "?"; case '/': return "."; case '?': return ",";  
    default: return String(c); 
  }
}

char applyCapsLock(char c) {
  if (isCapsLock) {
    if (c >= 'a' && c <= 'z') return c - 32; 
    if (c >= 'A' && c <= 'Z') return c + 32; 
  }
  return c;
}

// ==========================================
// 7. СЕТЬ LORA И ОТПРАВКА (С ФИКСИРОВАННОЙ ДЛИНОЙ)
// ==========================================
void IRAM_ATTR setFlag(void) { receivedFlag = true; }

bool isDuplicate(long msgID) {
  for (int i = 0; i < HISTORY_SIZE; i++) { if (seenMessages[i] == msgID) return true; }
  return false;
}

void sendMeshPacket(String text, String target = "ALL") {
  long msgID = random(1000000); 
  seenMessages[historyIndex] = msgID;
  historyIndex = (historyIndex + 1) % HISTORY_SIZE;
  
  String packet = target + "|" + String(myNodeID) + "|" + String(msgID) + "|" + myNickname + "|" + text;
  
  // --- МАГИЯ: ДОБИВАЕМ ПАКЕТ ДО ФИКСИРОВАННОЙ ДЛИНЫ ---
  // Это решает хардверный баг скачущей длины сообщений и русских ников
  while(packet.length() < 200) {
    packet += " ";
  }
  // На всякий случай обрезаем, если вдруг вышли за лимит
  if (packet.length() > 200) {
    packet = packet.substring(0, 200);
  }
  
  detachInterrupt(digitalPinToInterrupt(LORA_DIO9)); 
  radio.standby();                                 
  radio.transmit(packet);                          
  attachInterrupt(digitalPinToInterrupt(LORA_DIO9), setFlag, RISING); 
  radio.startReceive();                            
  
  if (text != "SYS_PING" && text != "SYS_PONG") {
    if (target == "ALL") showMessage("> " + text); 
    else showMessage("ЛС для " + target + ": " + text);
  }
}

// ==========================================
// СТАРТ СИСТЕМЫ 
// ==========================================
void setup() {
  isBooting = true; 
  WiFi.mode(WIFI_OFF);
  delay(1); 
  
  Wire.begin(2, 0); 
  lcd.init(); lcd.backlight();
  
  byte bat0[8] = {0xE,0x1F,0x11,0x11,0x11,0x11,0x1F,0x0}; 
  byte bat1[8] = {0xE,0x1F,0x11,0x11,0x11,0x1F,0x1F,0x0}; 
  byte bat2[8] = {0xE,0x1F,0x11,0x11,0x1F,0x1F,0x1F,0x0}; 
  byte bat3[8] = {0xE,0x1F,0x11,0x1F,0x1F,0x1F,0x1F,0x0}; 
  byte bat4[8] = {0xE,0x1F,0x1F,0x1F,0x1F,0x1F,0x1F,0x0}; 
  lcd.createChar(0, bat0); lcd.createChar(1, bat1); lcd.createChar(2, bat2); 
  lcd.createChar(3, bat3); lcd.createChar(4, bat4);
  
  lcd.setCursor(0, 0); lcdPrintRus("Запуск I2C...");
  delay(500); 
  
  pinMode(KEY_CLK, INPUT_PULLUP); pinMode(KEY_DAT, INPUT_PULLUP);
  keyboard.begin(KEY_DAT, KEY_CLK);
  
  SPI.begin();
  int state = radio.begin(868.0);
  
  lcd.clear(); lcd.setCursor(0, 0); lcdPrintRus("Радиомодуль...");
  delay(500);
  
  if (state == RADIOLIB_ERR_NONE) {
    radio.setSyncWord(0x42); 
    attachInterrupt(digitalPinToInterrupt(LORA_DIO9), setFlag, RISING);
    radio.startReceive();
  } else {
    lcd.clear(); lcd.setCursor(0, 0); lcdPrintRus("Ошибка LoRa!");
    delay(2000);
  }

  lcd.clear(); lcd.setCursor(0, 0); lcdPrintRus("Диагностика...");
  delay(500);
  
  long sumADC = 0;
  for (int i = 0; i < 30; i++) { sumADC += analogRead(A0); delay(1); }
  filteredVolts = (sumADC / 30.0) * VOLTAGE_COEF;
  currentDisplayPercent = getRealBatteryPercent(filteredVolts);
  
  if (filteredVolts > 8.35) isCharging = true; 

  uint32_t chipId = ESP.getChipId();
  myNodeID = (chipId % 900) + 100; 
  myNickname = "U" + String(myNodeID); 
  
  lcd.clear(); lcd.setCursor(0, 0); lcdPrintRus("Все готово!");
  delay(500);
  
  isBooting = false; 
  showMessage("Ожидание..."); 
}

// ==========================================
// ГЛАВНЫЙ ЦИКЛ
// ==========================================
void loop() {
  unsigned long currentMillis = millis();

  // --- АНИМАЦИЯ ЗАРЯДКИ ---
  if (isCharging && currentMillis - lastAnimTime >= 400) {
    lastAnimTime = currentMillis;
    batAnimFrame++;
    if (batAnimFrame > 4) batAnimFrame = 0;
    updateScreenUI();
  }

  // --- УМНЫЙ ДВИЖОК ПРОКРУТКИ ---
  String lcdMsg = utf8ToLCD(lastIncomingMsg);
  
  if (!isScrolling) {
    if (currentMillis - lastScrollTime >= 2000) { 
      if (lcdMsg.length() > 12) {
        isScrolling = true;
        lastScrollTime = currentMillis;
      }
    }
  } else {
    if (currentMillis - lastScrollTime >= 350) {
      lastScrollTime = currentMillis;
      scrollPos++;
      
      if (scrollPos >= lcdMsg.length() + 3) { 
        scrollPos = 0;
        isScrolling = false; 
        scrollCycles++;
        
        if (isTempMsg && scrollCycles >= 2) {
          showMessage("Ожидание..."); 
        }
      }
      updateScreenUI();
    }
  }

  // --- КЛАВИАТУРА ---
  if (keyboard.available()) {
    char c = keyboard.read();
    if (c == PS2_TAB) { isRussian = !isRussian; updateScreenUI(); } 
    else if (c == 3) { isCapsLock = !isCapsLock; updateScreenUI(); }
    else if (c == PS2_BACKSPACE) { if (inputChars.size() > 0) { inputChars.pop_back(); updateScreenUI(); } }
    else if (c == PS2_ENTER) { 
      if (inputChars.size() > 0) {
        String fullText = "";
        for (String s : inputChars) fullText += s;
        
        if (fullText.startsWith("/")) {
          if (fullText.startsWith("/nick ")) {
            myNickname = "";
            for (int i = 6; i < inputChars.size() && i < 16; i++) {
              myNickname += inputChars[i];
            }
            myNickname.trim();
            showMessage("Ник: " + myNickname, true); 
          } 
          else if (fullText.startsWith("/to ")) {
            int firstSpace = fullText.indexOf(' ', 4);
            if (firstSpace > 0) {
              String targetID = fullText.substring(4, firstSpace);
              targetID.trim();
              String privateMsg = fullText.substring(firstSpace + 1);
              privateMsg.trim();
              sendMeshPacket(privateMsg, targetID);
            } else showMessage("Ошибка: /to [Ник/ID] текст", true);
          }
          else if (fullText == "/ping") {
            sendMeshPacket("SYS_PING");
            showMessage("Поиск узлов...", true);
          }
          else if (fullText == "/info") {
            showMessage("Ник:" + myNickname + " (ID:" + String(myNodeID) + ") " + String(filteredVolts, 1) + "V", true);
          }
          else if (fullText == "/help") {
            showMessage("Команды: /nick, /ping, /info, /to, /help full", true);
          }
          else if (fullText == "/help full") {
            showMessage("/to [Ник/ID] [текст]-ЛС, /nick [имя]-ник, /ping-поиск, /info-статус", true);
          }
          else showMessage("Неизв. команда", true);
        } else {
          sendMeshPacket(fullText);
          showMessage("> " + fullText); 
        }
        inputChars.clear(); 
        updateScreenUI(); 
      }
    }
    else if (c >= 32) { 
      // Ограничение ввода, чтобы пакет гарантированно поместился в 200 байт
      if (inputChars.size() < 60) {
         inputChars.push_back(us2ru(applyCapsLock(c))); 
      }
      updateScreenUI(); 
    }
  }

  // --- ПРИЕМ С АВТООЧИСТКОЙ ПРОБЕЛОВ ---
  if (receivedFlag) {
    detachInterrupt(digitalPinToInterrupt(LORA_DIO9)); 
    receivedFlag = false;
    
    String str; 
    int state = radio.readData(str);
    
    if (state == RADIOLIB_ERR_NONE) {
        int p1 = str.indexOf('|'); 
        int p2 = str.indexOf('|', p1 + 1);
        int p3 = str.indexOf('|', p2 + 1); 
        int p4 = str.indexOf('|', p3 + 1);
        
        if (p1 > 0 && p2 > 0 && p3 > 0 && p4 > 0) {
          String target = str.substring(0, p1);
          target.trim(); 
          
          int senderID = str.substring(p1 + 1, p2).toInt();
          long msgID = str.substring(p2 + 1, p3).toInt();
          String senderNick = str.substring(p3 + 1, p4);
          String text = str.substring(p4 + 1); 
          text.trim(); // ОТРЕЗАЕМ ТЕ САМЫЕ ПРОБЕЛЫ!

          if (!isDuplicate(msgID)) {
            seenMessages[historyIndex] = msgID; historyIndex = (historyIndex + 1) % HISTORY_SIZE;
            
            bool forMe = (target == "ALL" || target == String(myNodeID) || target == myNickname);
            
            if (forMe) {
              if (text == "SYS_PING") {
                delay(random(50, 150));
                sendMeshPacket("SYS_PONG", String(senderID));
              } else if (text == "SYS_PONG") {
                showMessage("В сети: " + senderNick + " (ID:" + String(senderID) + ")", true); 
              } else {
                String prefix = (target == "ALL") ? "" : "[ЛС] ";
                showMessage(prefix + senderNick + ":" + text); 
              }
            }
            if (senderID != myNodeID) {
              delay(random(10, 50));
              radio.standby(); radio.transmit(str);
            }
          } 
        } 
    }
    attachInterrupt(digitalPinToInterrupt(LORA_DIO9), setFlag, RISING);
    radio.startReceive();
  }

  // --- БАТАРЕЯ И ДЕТЕКТОР ЗАРЯДКИ ---
  if (currentMillis - lastBatteryUpdate >= 2000) {
    lastBatteryUpdate = currentMillis; 
    
    long sumADC = 0;
    for (int i = 0; i < 30; i++) { sumADC += analogRead(A0); delay(1); }
    float currentV = (sumADC / 30.0) * VOLTAGE_COEF;
    
    if (currentV - filteredVolts > 0.25) {
      isCharging = true;
      filteredVolts = currentV; 
    } 
    else if (filteredVolts - currentV > 0.25) {
      isCharging = false;
      filteredVolts = currentV; 
    } else {
      filteredVolts = (filteredVolts * 0.8) + (currentV * 0.2); 
    }
    
    if (filteredVolts > 8.35) isCharging = true;

    if (!isCharging) {
      currentDisplayPercent = getRealBatteryPercent(filteredVolts);
      updateScreenUI(); 
    }
  }
}