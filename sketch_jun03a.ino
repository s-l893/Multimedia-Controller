#include <Wire.h>

// Simple, working LCD class
class LCD_I2C {
  private:
    uint8_t _addr;
    uint8_t _backlight;
    
  public:
    LCD_I2C(uint8_t addr) {
      _addr = addr;
      _backlight = 0x08;
    }
    
    void init() {
      Wire.begin();
      delay(50);
      
      // LCD initialization sequence
      expanderWrite(0x00);
      delay(100);
      write4bits(0x03 << 4); delayMicroseconds(4500);
      write4bits(0x03 << 4); delayMicroseconds(4500);
      write4bits(0x03 << 4); delayMicroseconds(150);
      write4bits(0x02 << 4);
      
      command(0x28); // 4-bit, 2 lines
      command(0x0C); // Display on, cursor off
      command(0x06); // Entry mode
      clear();
    }
    
    void clear() { 
      command(0x01); 
      delay(2); 
    }
    
    void setCursor(uint8_t col, uint8_t row) {
      uint8_t offsets[] = {0x00, 0x40};
      command(0x80 | (col + offsets[row]));
    }
    
    void print(String text) {
      for (int i = 0; i < text.length(); i++) {
        writeChar(text[i]);
      }
    }
    
    // Print a line and clear the rest
    void printLine(String text, uint8_t row) {
      setCursor(0, row);
      
      // Truncate if too long
      if (text.length() > 16) {
        text = text.substring(0, 16);
      }
      
      // Print text
      print(text);
      
      // Fill remaining spaces
      for (int i = text.length(); i < 16; i++) {
        writeChar(' ');
      }
    }
    
  private:
    void expanderWrite(uint8_t data) {
      Wire.beginTransmission(_addr);
      Wire.write(data | _backlight);
      Wire.endTransmission();
    }
    
    void write4bits(uint8_t value) {
      expanderWrite(value);
      expanderWrite(value | 0x04);  // Enable high
      delayMicroseconds(1);
      expanderWrite(value & ~0x04); // Enable low  
      delayMicroseconds(50);
    }
    
    void command(uint8_t value) {
      write4bits(value & 0xF0);
      write4bits((value << 4) & 0xF0);
    }
    
    void writeChar(uint8_t value) {
      write4bits((value & 0xF0) | 0x01);
      write4bits(((value << 4) & 0xF0) | 0x01);
    }
};

LCD_I2C lcd(0x27);  // Change to 0x3F if needed

// Media info
String artist = "";
String title = "";
String lastReceivedData = "";

// FIXED scrolling system
struct ScrollInfo {
  String fullText;
  String displayText;
  int position;
  int maxPos;
  unsigned long lastUpdate;
  bool active;
  bool goingRight;
  bool paused;
  unsigned long pauseStart;
};

ScrollInfo artistScroll;
ScrollInfo titleScroll;

const unsigned long SCROLL_DELAY = 250;  // ms between scroll steps
const unsigned long SCROLL_PAUSE = 2000; // ms pause at ends
const int MAX_DISPLAY_CHARS = 16;

// HIGHLY SENSITIVE volume control
const int VOLUME_PIN = 36;
int lastVolumeValue = -1;
int lastSentVolume = -1;
unsigned long lastVolumeTime = 0;
const unsigned long VOLUME_DELAY = 30;    // Check every 30ms - very fast
const int VOLUME_THRESHOLD = 1;           // Send on ANY 1-point change
const int VOLUME_SMOOTH_SAMPLES = 2;      // Minimal smoothing for max responsiveness

// Volume smoothing
int volumeReadings[VOLUME_SMOOTH_SAMPLES];
int volumeIndex = 0;

// Updated - avoiding I2C pins (21, 22) and problem pins (2, 15)
const int BTN_REWIND = 18;     
const int BTN_PLAY_PAUSE = 19; 
const int BTN_SKIP = 23;       

const unsigned long BUTTON_DEBOUNCE = 1000; // 1 second - very aggressive

unsigned long lastButtonTime = 0;

void setup() {
  Serial.begin(9600);
  Serial.println("ESP32 Media Controller - High Sensitivity + 3 Buttons");
  
  pinMode(VOLUME_PIN, INPUT);
  pinMode(BTN_REWIND, INPUT_PULLUP);
  pinMode(BTN_PLAY_PAUSE, INPUT_PULLUP);
  pinMode(BTN_SKIP, INPUT_PULLUP);
  
  // Initialize volume smoothing
  for (int i = 0; i < VOLUME_SMOOTH_SAMPLES; i++) {
    volumeReadings[i] = 0;
  }
  
  // I2C scan
  Wire.begin();
  Serial.print("I2C devices: ");
  for (byte i = 8; i < 120; i++) {
    Wire.beginTransmission(i);
    if (Wire.endTransmission() == 0) {
      Serial.print("0x");
      if (i < 16) Serial.print("0");
      Serial.print(i, HEX);
      Serial.print(" ");
    }
  }
  Serial.println();
  
  // Initialize LCD
  lcd.init();
  lcd.printLine("Rewind|Play|Skip", 0);
  lcd.printLine("Ready!", 1);
  delay(1000);
  lcd.printLine("Waiting...", 0);
  lcd.printLine("", 1);
  
  // Initialize scroll structures
  initScrollInfo(artistScroll);
  initScrollInfo(titleScroll);
  
  Serial.println("Ready with 3 buttons: Rewind, Play/Pause, Skip!");
}

void loop() {
  // Handle serial data
  if (Serial.available()) {
    String data = Serial.readStringUntil('\n');
    data.trim();
    
    if (data != lastReceivedData && data.length() > 0) {
      lastReceivedData = data;
      parseData(data);
      updateDisplay();
    }
  }
  
  // Handle volume (high sensitivity)
  handleVolumeHighSensitivity();
  
  // Handle buttons
  handleButtons();
  
  // Update scrolling
  updateScrolling();
  
  // Fast loop for maximum responsiveness
  delay(15);
}

void parseData(String data) {
  Serial.println("Received: " + data);
  
  if (data == "No media playing") {
    artist = "";
    title = "";
    lcd.printLine("No Media", 0);
    lcd.printLine("Playing", 1);
    return;
  }
  
  // Parse "Artist|Title|Status"
  int pipe1 = data.indexOf('|');
  int pipe2 = data.indexOf('|', pipe1 + 1);
  
  if (pipe1 > 0 && pipe2 > pipe1) {
    artist = data.substring(0, pipe1);
    title = data.substring(pipe1 + 1, pipe2);
    
    artist.trim();
    title.trim();
    
    Serial.println("Artist: " + artist);
    Serial.println("Title: " + title);
  } else {
    artist = "Unknown";
    title = data;
  }
  
  // Setup scrolling
  setupScrolling(artistScroll, artist);
  setupScrolling(titleScroll, title);
}

void initScrollInfo(ScrollInfo &scroll) {
  scroll.fullText = "";
  scroll.displayText = "";
  scroll.position = 0;
  scroll.maxPos = 0;
  scroll.lastUpdate = 0;
  scroll.active = false;
  scroll.goingRight = true;
  scroll.paused = false;
  scroll.pauseStart = 0;
}

void setupScrolling(ScrollInfo &scroll, String text) {
  scroll.fullText = text;
  scroll.position = 0;
  scroll.goingRight = true;
  scroll.lastUpdate = millis();
  scroll.paused = false;
  
  if (text.length() <= MAX_DISPLAY_CHARS) {
    scroll.active = false;
    scroll.displayText = text;
    // Pad with spaces to clear old text
    while (scroll.displayText.length() < MAX_DISPLAY_CHARS) {
      scroll.displayText += " ";
    }
  } else {
    scroll.active = true;
    scroll.maxPos = text.length() - MAX_DISPLAY_CHARS;
    scroll.displayText = text.substring(0, MAX_DISPLAY_CHARS);
  }
}

void updateDisplay() {
  if (artist == "" && title == "") return;
  
  lcd.printLine(artistScroll.displayText, 0);
  lcd.printLine(titleScroll.displayText, 1);
}

void updateScrolling() {
  unsigned long now = millis();
  
  // Update artist scrolling
  if (artistScroll.active) {
    if (updateScrollText(artistScroll, now)) {
      lcd.printLine(artistScroll.displayText, 0);
    }
  }
  
  // Update title scrolling (slight offset so they don't move together)
  if (titleScroll.active) {
    if (updateScrollText(titleScroll, now + 100)) {
      lcd.printLine(titleScroll.displayText, 1);
    }
  }
}

bool updateScrollText(ScrollInfo &scroll, unsigned long now) {
  // Handle pausing at ends
  if (scroll.paused) {
    if (now - scroll.pauseStart > SCROLL_PAUSE) {
      scroll.paused = false;
    } else {
      return false; // Still paused
    }
  }
  
  // Check if it's time to scroll
  if (now - scroll.lastUpdate < SCROLL_DELAY) {
    return false;
  }
  
  scroll.lastUpdate = now;
  
  // Move position
  if (scroll.goingRight) {
    scroll.position++;
    if (scroll.position > scroll.maxPos) {  // FIXED: was >= causing overflow
      scroll.position = scroll.maxPos;      // FIXED: clamp to valid position
      scroll.goingRight = false;
      scroll.paused = true;
      scroll.pauseStart = now;
    }
  } else {
    scroll.position--;
    if (scroll.position < 0) {  // FIXED: proper bounds check
      scroll.position = 0;      // FIXED: clamp to valid position
      scroll.goingRight = true;
      scroll.paused = true;
      scroll.pauseStart = now;
    }
  }
  
  // FIXED: Ensure position is always within bounds
  scroll.position = max(0, min(scroll.position, scroll.maxPos));
  
  // Update display text - FIXED: proper substring bounds
  int endPos = scroll.position + MAX_DISPLAY_CHARS;
  if (endPos > scroll.fullText.length()) {
    endPos = scroll.fullText.length();
  }
  
  scroll.displayText = scroll.fullText.substring(scroll.position, endPos);
  
  // Pad with spaces if needed to clear old characters
  while (scroll.displayText.length() < MAX_DISPLAY_CHARS) {
    scroll.displayText += " ";
  }
  
  return true;
}

void handleVolumeHighSensitivity() {
  unsigned long now = millis();
  if (now - lastVolumeTime < VOLUME_DELAY) return;
  
  lastVolumeTime = now;
  
  // Read and lightly smooth
  volumeReadings[volumeIndex] = analogRead(VOLUME_PIN);
  volumeIndex = (volumeIndex + 1) % VOLUME_SMOOTH_SAMPLES;
  
  // Calculate average (minimal smoothing)
  long sum = 0;
  for (int i = 0; i < VOLUME_SMOOTH_SAMPLES; i++) {
    sum += volumeReadings[i];
  }
  int avgReading = sum / VOLUME_SMOOTH_SAMPLES;
  
  // Map to volume (0-100) with better precision
  int volume = map(avgReading, 0, 4095, 0, 100);
  volume = constrain(volume, 0, 100);
  
  // Send on ANY change for maximum sensitivity
  if (abs(volume - lastSentVolume) >= VOLUME_THRESHOLD) {
    Serial.println("VOLUME_SET:" + String(volume));
    Serial.print("Vol: ");
    Serial.print(lastSentVolume);
    Serial.print(" -> ");
    Serial.print(volume);
    Serial.print(" (raw: ");
    Serial.print(avgReading);
    Serial.println(")");
    lastSentVolume = volume;
  }
}

void handleButtons() {
  unsigned long now = millis();
  if (now - lastButtonTime < BUTTON_DEBOUNCE) return;
  
  // Read each button multiple times to filter noise
  int rewindCount = 0;
  int playCount = 0;
  int skipCount = 0;
  
  // Sample each button 5 times over 20ms
  for (int i = 0; i < 5; i++) {
    if (digitalRead(BTN_REWIND) == LOW) rewindCount++;
    if (digitalRead(BTN_PLAY_PAUSE) == LOW) playCount++;
    if (digitalRead(BTN_SKIP) == LOW) skipCount++;
    delay(4);
  }
  
  // Only register if button was LOW for at least 4 out of 5 reads (80%)
  if (rewindCount >= 4) {
    Serial.println("CMD:PREV");
    lastButtonTime = now;
    delay(50); // Extra delay after button press
  }
  else if (playCount >= 4) {
    Serial.println("CMD:PLAYPAUSE");
    lastButtonTime = now;
    delay(50);
  }
  else if (skipCount >= 4) {
    Serial.println("CMD:NEXT");
    lastButtonTime = now;
    delay(50);
  }
}
