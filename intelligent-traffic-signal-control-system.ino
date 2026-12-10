#include <Wire.h>
#include <LiquidCrystal_I2C.h>
#include <EEPROM.h>

// =====================================================
// SMART LIGHT SYSTEM
// Arduino Uno
// =====================================================

// ---------------- PIN CONFIGURATION ------------------

#define RELAY_1       7
#define RELAY_2       6
#define RELAY_3       5

#define BUZZER_PIN    4

#define MODE_BUTTON   8
#define BUTTON_1      9
#define BUTTON_2      10
#define BUTTON_3      11

#define POT_PIN       A0

// LCD configuration
#define LCD_ADDRESS   0x27
#define LCD_COLUMNS   16
#define LCD_ROWS      2

LiquidCrystal_I2C lcd(LCD_ADDRESS, LCD_COLUMNS, LCD_ROWS);

// ---------------- SETTINGS ---------------------------

#define DEBOUNCE_TIME       50UL
#define LONG_PRESS_TIME    1500UL
#define AUTO_INTERVAL      2000UL

#define EEPROM_MAGIC       0x534C

// ---------------- OPERATING MODES --------------------

enum OperatingMode {
  AUTO_MODE,
  MANUAL_MODE,
  ANALOGUE_MODE
};

OperatingMode currentMode = AUTO_MODE;

// ---------------- CALIBRATION STATES -----------------

enum CalibrationState {
  CAL_NONE,
  CAL_SET_MIN,
  CAL_SET_MAX
};

CalibrationState calibrationState = CAL_NONE;

// ---------------- BULB STATES ------------------------

bool bulbState[3] = {false, false, false};

const uint8_t relayPins[3] = {
  RELAY_1, RELAY_2, RELAY_3
};

// ---------------- BUTTON STRUCTURE -------------------

struct Button {
  uint8_t pin;

  bool stableState;
  bool lastReading;

  bool shortPress;
  bool longPress;

  bool longPressHandled;

  unsigned long lastDebounceTime;
  unsigned long pressStartTime;
};

Button buttons[4] = {
  {MODE_BUTTON, HIGH, HIGH, false, false, false, 0, 0},
  {BUTTON_1, HIGH, HIGH, false, false, false, 0, 0},
  {BUTTON_2, HIGH, HIGH, false, false, false, 0, 0},
  {BUTTON_3, HIGH, HIGH, false, false, false, 0, 0}
};

// Button indexes
#define MODE_INDEX  0
#define BULB1_INDEX 1
#define BULB2_INDEX 2
#define BULB3_INDEX 3

// ---------------- TIMERS -----------------------------

unsigned long lastAutoTime = 0;

// ---------------- ANALOGUE SETTINGS -----------------

uint16_t potMinimum = 0;
uint16_t potMaximum = 1023;

uint16_t temporaryMinimum = 0;

uint16_t currentADC = 0;

uint8_t analoguePattern = 0;

// ---------------- LCD CACHE --------------------------

char previousLine1[17] = "";
char previousLine2[17] = "";

// ---------------- BUZZER ENGINE ---------------------

const bool ackStates[] = {
  true, false
};
const uint16_t ackDurations[] = {
  70, 1
};

const bool autoStates[] = {
  true, false
};
const uint16_t autoDurations[] = {
  250, 1
};

const bool manualStates[] = {
  true, false, true, false
};
const uint16_t manualDurations[] = {
  80, 80, 80, 1
};

const bool analogueStates[] = {
  true, false, true, false, true, false
};
const uint16_t analogueDurations[] = {
  70, 70, 70, 70, 70, 1
};

const bool savedStates[] = {
  true, false, true, false
};
const uint16_t savedDurations[] = {
  250, 100, 80, 1
};

const bool errorStates[] = {
  true, false, true, false, true, false
};
const uint16_t errorDurations[] = {
  50, 50, 50, 50, 50, 1
};

const bool *activeBuzzerStates = nullptr;
const uint16_t *activeBuzzerDurations = nullptr;

uint8_t buzzerSegment = 0;
uint8_t buzzerSegmentCount = 0;

unsigned long buzzerSegmentStart = 0;

bool buzzerPlaying = false;

// =====================================================
// BUZZER FUNCTIONS
// =====================================================

void stopBuzzer() {
  digitalWrite(BUZZER_PIN, LOW);
  buzzerPlaying = false;
  buzzerSegment = 0;
}

void startBuzzerPattern(
  const bool states[],
  const uint16_t durations[],
  uint8_t count
) {
  activeBuzzerStates = states;
  activeBuzzerDurations = durations;

  buzzerSegmentCount = count;
  buzzerSegment = 0;

  buzzerSegmentStart = millis();
  buzzerPlaying = true;

  digitalWrite(BUZZER_PIN, states[0] ? HIGH : LOW);
}

void updateBuzzer() {

  if (!buzzerPlaying) return;

  if (millis() - buzzerSegmentStart >=
      activeBuzzerDurations[buzzerSegment]) {

    buzzerSegment++;

    if (buzzerSegment >= buzzerSegmentCount) {
      stopBuzzer();
      return;
    }

    buzzerSegmentStart = millis();

    digitalWrite(
      BUZZER_PIN,
      activeBuzzerStates[buzzerSegment] ? HIGH : LOW
    );
  }
}

void beepAck() {
  startBuzzerPattern(
    ackStates, ackDurations, 2
  );
}

void beepAuto() {
  startBuzzerPattern(
    autoStates, autoDurations, 2
  );
}

void beepManual() {
  startBuzzerPattern(
    manualStates, manualDurations, 4
  );
}

void beepAnalogue() {
  startBuzzerPattern(
    analogueStates, analogueDurations, 6
  );
}

void beepSaved() {
  startBuzzerPattern(
    savedStates, savedDurations, 4
  );
}

void beepError() {
  startBuzzerPattern(
    errorStates, errorDurations, 6
  );
}

// =====================================================
// RELAY CONTROL
// NC CONNECTION LOGIC
//
// Relay HIGH = De-energized = NC CLOSED = BULB ON
// Relay LOW  = Energized    = NC OPEN   = BULB OFF
// =====================================================

void setBulb(uint8_t bulb, bool state) {

  if (bulb >= 3) return;

  bulbState[bulb] = state;

  digitalWrite(
    relayPins[bulb],
    state ? HIGH : LOW
  );
}

void applyPattern(uint8_t pattern) {

  for (uint8_t i = 0; i < 3; i++) {

    bool state = (pattern >> i) & 0x01;

    setBulb(i, state);
  }
}

// =====================================================
// LCD FUNCTIONS
// =====================================================

void printLCDLine(
  uint8_t row,
  const char *message
) {

  char buffer[17];

  memset(buffer, ' ', 16);
  buffer[16] = '\0';

  strncpy(buffer, message, 16);

  char *previous =
    (row == 0) ? previousLine1 : previousLine2;

  if (strncmp(buffer, previous, 16) != 0) {

    lcd.setCursor(0, row);
    lcd.print(buffer);

    strncpy(previous, buffer, 17);
  }
}

void updateLCD() {

  char line1[17];
  char line2[17];

  // Calibration display
  if (calibrationState != CAL_NONE) {

    if (calibrationState == CAL_SET_MIN) {

      snprintf(line1, sizeof(line1),
               "CAL: SET MIN");

      snprintf(line2, sizeof(line2),
               "ADC: %4u PRESS",
               currentADC);
    }

    else {

      snprintf(line1, sizeof(line1),
               "CAL: SET MAX");

      snprintf(line2, sizeof(line2),
               "MIN:%4u MAX:%4u",
               temporaryMinimum,
               currentADC);
    }

    printLCDLine(0, line1);
    printLCDLine(1, line2);

    return;
  }

  // Normal mode display

  if (currentMode == AUTO_MODE) {
    strcpy(line1, "AUTO MODE");
  }

  else if (currentMode == MANUAL_MODE) {
    strcpy(line1, "MANUAL MODE");
  }

  else {
    strcpy(line1, "ANALOGUE MODE");
  }

  if (currentMode == ANALOGUE_MODE) {

    uint8_t pattern = analoguePattern;

    snprintf(
      line2,
      sizeof(line2),
      "ADC:%4u BIN:%03u",
      currentADC,
      pattern
    );

    // Display the binary value rather than decimal.
    snprintf(
      line2,
      sizeof(line2),
      "ADC:%4u BIN:%c%c%c",
      currentADC,
      (pattern & 4) ? '1' : '0',
      (pattern & 2) ? '1' : '0',
      (pattern & 1) ? '1' : '0'
    );
  }

  else {

    snprintf(
      line2,
      sizeof(line2),
      "1:%c 2:%c 3:%c",
      bulbState[0] ? '1' : '0',
      bulbState[1] ? '1' : '0',
      bulbState[2] ? '1' : '0'
    );
  }

  printLCDLine(0, line1);
  printLCDLine(1, line2);
}

// =====================================================
// EEPROM FUNCTIONS
// =====================================================

struct CalibrationData {
  uint16_t magic;
  uint16_t minimum;
  uint16_t maximum;
};

void loadCalibration() {

  CalibrationData data;

  EEPROM.get(0, data);

  if (
    data.magic == EEPROM_MAGIC &&
    data.minimum < data.maximum &&
    data.maximum <= 1023
  ) {

    potMinimum = data.minimum;
    potMaximum = data.maximum;
  }

  else {

    potMinimum = 0;
    potMaximum = 1023;
  }
}

void saveCalibration() {

  CalibrationData data;

  data.magic = EEPROM_MAGIC;
  data.minimum = potMinimum;
  data.maximum = potMaximum;

  EEPROM.put(0, data);
}

// =====================================================
// BUTTON DEBOUNCE ENGINE
// =====================================================

void updateButton(Button &button) {

  button.shortPress = false;
  button.longPress = false;

  bool reading = digitalRead(button.pin);

  if (reading != button.lastReading) {

    button.lastDebounceTime = millis();

    button.lastReading = reading;
  }

  if (
    millis() - button.lastDebounceTime >=
    DEBOUNCE_TIME
  ) {

    if (reading != button.stableState) {

      button.stableState = reading;

      // Button pressed
      if (button.stableState == LOW) {

        button.pressStartTime = millis();
        button.longPressHandled = false;
      }

      // Button released
      else {

        if (!button.longPressHandled) {
          button.shortPress = true;
        }
      }
    }
  }

  // Long press detection
  if (
    button.stableState == LOW &&
    !button.longPressHandled &&
    millis() - button.pressStartTime >= LONG_PRESS_TIME
  ) {

    button.longPress = true;
    button.longPressHandled = true;
  }
}

void updateAllButtons() {

  for (uint8_t i = 0; i < 4; i++) {
    updateButton(buttons[i]);
  }
}

// =====================================================
// MODE MANAGEMENT
// =====================================================

void changeMode() {

  calibrationState = CAL_NONE;

  currentMode = (OperatingMode)(
    (currentMode + 1) % 3
  );

  lastAutoTime = millis();

  // Mode-specific buzzer patterns
  switch (currentMode) {

    case AUTO_MODE:
      beepAuto();
      break;

    case MANUAL_MODE:
      beepManual();
      break;

    case ANALOGUE_MODE:
      beepAnalogue();
      break;
  }

  // Generate an immediate random pattern
  if (currentMode == AUTO_MODE) {

    uint8_t pattern = random(0, 8);

    applyPattern(pattern);
  }

  updateLCD();
}

// =====================================================
// MODE BUTTON OPERATIONS
// =====================================================

void handleModeShortPress() {

  beepAck();

  // Calibration available only in analogue mode
  if (currentMode != ANALOGUE_MODE) {
    return;
  }

  currentADC = analogRead(POT_PIN);

  // First short press: enter minimum calibration
  if (calibrationState == CAL_NONE) {

    calibrationState = CAL_SET_MIN;

    updateLCD();

    return;
  }

  // Second short press: save minimum
  if (calibrationState == CAL_SET_MIN) {

    temporaryMinimum = currentADC;

    calibrationState = CAL_SET_MAX;

    updateLCD();

    return;
  }

  // Third short press: save maximum
  if (calibrationState == CAL_SET_MAX) {

    uint16_t newMaximum = currentADC;

    if (newMaximum <= temporaryMinimum) {

      beepError();

      updateLCD();

      return;
    }

    potMinimum = temporaryMinimum;
    potMaximum = newMaximum;

    saveCalibration();

    calibrationState = CAL_NONE;

    beepSaved();

    updateLCD();
  }
}

// =====================================================
// MANUAL MODE
// =====================================================

void handleManualButtons() {

  if (currentMode != MANUAL_MODE) return;

  for (uint8_t i = 1; i <= 3; i++) {

    if (buttons[i].shortPress) {

      setBulb(i - 1, !bulbState[i - 1]);

      beepAck();
    }
  }
}

// =====================================================
// AUTO MODE
// =====================================================

void updateAutoMode() {

  if (currentMode != AUTO_MODE) return;

  if (millis() - lastAutoTime >= AUTO_INTERVAL) {

    lastAutoTime = millis();

    // Generate a complete random 3-bit combination
    uint8_t randomPattern = random(0, 8);

    applyPattern(randomPattern);
  }
}

// =====================================================
// ANALOGUE MODE
// =====================================================

void updateAnalogueMode() {

  if (currentMode != ANALOGUE_MODE) return;

  if (calibrationState != CAL_NONE) return;

  currentADC = analogRead(POT_PIN);

  uint16_t limitedADC = currentADC;

  if (limitedADC < potMinimum) {
    limitedADC = potMinimum;
  }

  if (limitedADC > potMaximum) {
    limitedADC = potMaximum;
  }

  uint32_t range = potMaximum - potMinimum;

  uint32_t scaledValue =
    ((uint32_t)(limitedADC - potMinimum) * 8UL)
    / range;

  // Prevent output from becoming 8 at maximum
  if (scaledValue > 7) {
    scaledValue = 7;
  }

  analoguePattern = (uint8_t)scaledValue;

  applyPattern(analoguePattern);
}

// =====================================================
// SETUP
// =====================================================

void setup() {

  // Relay outputs
  for (uint8_t i = 0; i < 3; i++) {

    // Set OFF before configuring output
    digitalWrite(relayPins[i], LOW);

    pinMode(relayPins[i], OUTPUT);

    // NC wiring: relay energized = bulb OFF
    setBulb(i, false);
  }

  // Buzzer
  pinMode(BUZZER_PIN, OUTPUT);
  digitalWrite(BUZZER_PIN, LOW);

  // Buttons
  for (uint8_t i = 0; i < 4; i++) {

    pinMode(buttons[i].pin, INPUT_PULLUP);

    buttons[i].stableState = HIGH;
    buttons[i].lastReading = HIGH;
    buttons[i].lastDebounceTime = millis();
  }

  // LCD
  lcd.init();
  lcd.backlight();

  printLCDLine(0, "Smart Light Sys");
  printLCDLine(1, "Initializing...");

  // EEPROM calibration
  loadCalibration();

  // Random seed
  randomSeed(analogRead(A0) ^ micros());

  delay(1000);

  // Startup pattern
  beepAck();

  lastAutoTime = millis();

  lcd.clear();

  previousLine1[0] = '\0';
  previousLine2[0] = '\0';

  updateLCD();
}

// =====================================================
// MAIN LOOP
// =====================================================

void loop() {

  // 1. Read and debounce all buttons
  updateAllButtons();

  // 2. Mode button handling
  if (buttons[MODE_INDEX].longPress) {

    changeMode();
  }

  else if (buttons[MODE_INDEX].shortPress) {

    handleModeShortPress();
  }

  // 3. Manual bulb control
  handleManualButtons();

  // 4. Automatic operation
  updateAutoMode();

  // 5. Analogue operation
  updateAnalogueMode();

  // 6. Update buzzer without blocking
  updateBuzzer();

  // 7. Update LCD
  updateLCD();
}
