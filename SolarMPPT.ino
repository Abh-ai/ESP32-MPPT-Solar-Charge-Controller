#include <Wire.h>
#include <Adafruit_INA219.h>

const bool RELAY_TEST_MODE = false;   // true: toggle relays from serial ('1', '2', 'x')

const int PWM_PIN = 18;
const int SDA_A = 21, SCL_A = 22;     // INA-A
const int SDA_B = 19, SCL_B = 23;     // INA-B
const int SDA_C = 25, SCL_C = 26;     // INA-C

const int RELAY_CHG_PIN = 16;
const int RELAY_BAT_PIN = 17;
const bool RELAY_ACTIVE_LOW = true;

const uint32_t PWM_FREQ = 20000;
const uint8_t  PWM_BITS = 10;
const uint32_t PWM_MAX  = (1UL << PWM_BITS) - 1;

// MPPT
const float DUTY_MIN = 0.20f, DUTY_MAX = 0.70f, DUTY_MAX_NO_B = 0.45f;
const float DUTY_STEP = 0.01f;
const uint32_t MPPT_MS = 300;

// Output protection (Buck 2 protects the TP4056, so these guard the load / Buck 2 input)
const float VOUT_SOFT = 20.0f, VOUT_HARD = 22.0f;

// Low light

const float P_LOW_MW = 50, P_RESTART_MW = 100;
const int   LOW_COUNT = 3;
const uint32_t PROBE_MS = 2000;

// Battery limits
const float VBAT_LOW = 3.2f, VBAT_LOW_REL = 3.6f;
const float VBAT_FULL = 4.15f, VBAT_FULL_REL = 4.05f;

// Relays (demo: charge when the load is removed)
const uint32_t RELAY_MIN_MS = 3000;
const float LOAD_REMOVED_MA   = 10;   // below this = load removed, start charging
const float LOAD_CONNECTED_MA = 25;   // above this = load connected, stop charging

Adafruit_INA219 inaA(0x40);
Adafruit_INA219 inaB(0x40);
Adafruit_INA219 inaC(0x40);
bool hasB = false, hasC = false;

enum Mode { RUN, STOPPED };
Mode mode = STOPPED;
float duty = 0, lastP = 0;
int dir = 1, lowCount = 0;
bool relay1On = false, relay2On = false;
bool battLow = false, battFull = false;
uint32_t lastRelayChange = 0, lastProbe = 0, lastMppt = 0, lastPrint = 0;

// latest readings
float vin, iin, pin_mW, vout, iload, pload, vbat, ibat;

// ---------- Wire1 pin switching (INA-B / INA-C) ----------
bool busIsC = false;

void selectBus(bool toC, bool force = false) {
  if (!force && toC == busIsC) return;
  Wire1.end();
  if (toC) Wire1.begin(SDA_C, SCL_C);
  else     Wire1.begin(SDA_B, SCL_B);
  busIsC = toC;
}

void pwmInit() {
#if defined(ESP_ARDUINO_VERSION_MAJOR) && (ESP_ARDUINO_VERSION_MAJOR >= 3)
  ledcAttach(PWM_PIN, PWM_FREQ, PWM_BITS);
#else
  ledcSetup(0, PWM_FREQ, PWM_BITS);
  ledcAttachPin(PWM_PIN, 0);
#endif
}

void setDuty(float d) {
  float mx = hasB ? DUTY_MAX : DUTY_MAX_NO_B;
  if (d > 0 && d < DUTY_MIN) d = DUTY_MIN;
  if (d > mx) d = mx;
  if (d < 0) d = 0;
  duty = d;
  uint32_t counts = (uint32_t)(d * PWM_MAX + 0.5f);
#if defined(ESP_ARDUINO_VERSION_MAJOR) && (ESP_ARDUINO_VERSION_MAJOR >= 3)
  ledcWrite(PWM_PIN, counts);
#else
  ledcWrite(0, counts);
#endif
}

void writeRelay(int pin, bool on) {
  digitalWrite(pin, (on != RELAY_ACTIVE_LOW) ? HIGH : LOW);
}

void setRelays(bool r1, bool r2) {
  if (r1 != relay1On || r2 != relay2On) lastRelayChange = millis();
  relay1On = r1; relay2On = r2;
  writeRelay(RELAY_CHG_PIN, r1);
  writeRelay(RELAY_BAT_PIN, r2);
}

void readSensors() {
  const int N = 8;
  float v = 0, i = 0, vo = 0, il = 0, vb = 0, ib = 0;

  for (int k = 0; k < N; k++) {
    v += inaA.getBusVoltage_V();
    i += inaA.getCurrent_mA();
    delay(3);
  }
  if (hasB) {
    selectBus(false);
    for (int k = 0; k < N; k++) {
      vo += inaB.getBusVoltage_V() + inaB.getShuntVoltage_mV() / 1000.0f;
      il += inaB.getCurrent_mA();
      delay(3);
    }
  }
  if (hasC) {
    selectBus(true);
    for (int k = 0; k < N; k++) {
      // cell + is on VIN+, so cell voltage = bus + shunt; flip sign so charging is positive
      vb += inaC.getBusVoltage_V() + inaC.getShuntVoltage_mV() / 1000.0f;
      ib += -inaC.getCurrent_mA();
      delay(3);
    }
  }

  vin = v / N; iin = i / N; pin_mW = vin * iin;
  vout = vo / N; iload = il / N; pload = vout * iload;
  vbat = vb / N; ibat = ib / N;
}

// ---------- MPPT ----------
void mpptStep() {
  if (mode == STOPPED) {
    if (millis() - lastProbe < PROBE_MS) return;
    lastProbe = millis();
    setDuty(DUTY_MIN);               // short probe
    delay(300);
    readSensors();
    bool outOk = !hasB || vout < VOUT_SOFT;
    if (pin_mW > P_RESTART_MW && outOk) {
      mode = RUN; lowCount = 0; lastP = pin_mW; dir = 1;
    } else {
      setDuty(0);
    }
    return;
  }

  readSensors();

  // hard protection: stop buck and open charge relay at once
  if (hasB && vout > VOUT_HARD) {
    setDuty(0);
    setRelays(false, relay2On);
    mode = STOPPED; lastProbe = millis();
    Serial.println("!! Vout above hard limit: buck stopped, charge relay opened");
    return;
  }

  // low light
  if (pin_mW < P_LOW_MW) lowCount++; else lowCount = 0;
  if (lowCount >= LOW_COUNT) {
    setDuty(0);
    mode = STOPPED; lastProbe = millis();
    return;
  }

  // soft protection: pull duty down
  if (hasB && vout > VOUT_SOFT) {
    setDuty(duty - DUTY_STEP);
    dir = -1; lastP = pin_mW;
    return;
  }

  // P&O
  if (pin_mW < lastP) dir = -dir;
  setDuty(duty + dir * DUTY_STEP);
  lastP = pin_mW;
}

// ---------- Relays ----------
void relayLogic() {
  if (!hasC) { setRelays(false, false); return; }   // no battery sensor: stay safe

  // battery limits with hysteresis
  if (vbat <= VBAT_LOW) battLow = true;
  else if (vbat > VBAT_LOW_REL) battLow = false;
  if (vbat >= VBAT_FULL) battFull = true;
  else if (vbat <= VBAT_FULL_REL) battFull = false;

  // safety cuts happen immediately
  bool r1 = relay1On, r2 = relay2On;
  bool forced = false;
  if (r1 && battFull) { r1 = false; forced = true; }
  if (r2 && battLow)  { r2 = false; forced = true; }
  if (forced) { setRelays(r1, r2); return; }

  if (millis() - lastRelayChange < RELAY_MIN_MS) return;

  bool loadGone = relay1On ? (iload < LOAD_CONNECTED_MA) : (iload < LOAD_REMOVED_MA);

  // charge only when the load is removed, the buck is running and the cell is not full
  bool wantChg = (mode == RUN) && loadGone && !battFull;
  bool wantBat = !wantChg && !battLow;

  if (wantChg != relay1On || wantBat != relay2On) setRelays(wantChg, wantBat);
}

// ---------- Serial ----------
void handleSerial() {
  if (!Serial.available()) return;
  String s = Serial.readStringUntil('\n');
  s.trim();
  if (s.length() == 0) return;
  char c = s[0];
  if (c == '1')      setRelays(!relay1On, relay2On);
  else if (c == '2') setRelays(relay1On, !relay2On);
  else if (c == 'x' || c == 'X') setRelays(false, false);
}

void printStatus() {
  Serial.printf("%s duty=%.0f%% | Vin=%.2fV Iin=%.1fmA Pin=%.0fmW | "
                "Vout=%.2fV Iload=%.1fmA Pload=%.0fmW | Vbat=%.2fV Ibat=%.1fmA | R1=%s R2=%s %s\n",
                mode == RUN ? "MPPT" : "STOP", duty * 100, vin, iin, pin_mW,
                vout, iload, pload, vbat, ibat,
                relay1On ? "ON" : "off", relay2On ? "ON" : "off",
                relay1On ? "[CHG]" : (relay2On ? "[BAT]" : ""));
}

void setup() {
  digitalWrite(RELAY_CHG_PIN, RELAY_ACTIVE_LOW ? HIGH : LOW);   // relays OFF first
  digitalWrite(RELAY_BAT_PIN, RELAY_ACTIVE_LOW ? HIGH : LOW);
  pinMode(RELAY_CHG_PIN, OUTPUT);
  pinMode(RELAY_BAT_PIN, OUTPUT);
  setRelays(false, false);

  Serial.begin(115200);
  Serial.setTimeout(50);
  delay(1500);
  pwmInit();
  setDuty(0);

  Wire.begin(SDA_A, SCL_A);

  if (!inaA.begin(&Wire)) {
    while (1) {
      Serial.println("ERROR: INA-A not found on SDA21/SCL22 - check wiring");
      delay(1000);
    }
  }
  inaA.setCalibration_16V_400mA();

  // INA-B on GPIO19/23
  selectBus(false, true);
  hasB = inaB.begin(&Wire1);
  selectBus(false, true);                 // re-apply pins in case begin() reset them
  if (hasB) inaB.setCalibration_32V_2A();

  // INA-C on GPIO25/26
  selectBus(true, true);
  hasC = inaC.begin(&Wire1);
  selectBus(true, true);
  if (hasC) inaC.setCalibration_32V_1A();

  Serial.println(hasB ? "INA-B (load) found" : "INA-B not found: duty capped at 0.45");
  Serial.println(hasC ? "INA-C (battery) found" : "INA-C not found: relays stay OFF");
  if (RELAY_TEST_MODE) Serial.println("RELAY TEST: 1 = relay 1, 2 = relay 2, x = both off");
}

void loop() {
  handleSerial();

  if (RELAY_TEST_MODE) {
    if (millis() - lastPrint >= 1000) {
      lastPrint = millis();
      readSensors();
      printStatus();
    }
    return;
  }

  if (millis() - lastMppt >= MPPT_MS) {
    lastMppt = millis();
    mpptStep();
    relayLogic();   // manages the relays whether the buck is running or stopped
  }

  if (millis() - lastPrint >= 1000) {
    lastPrint = millis();
    readSensors();
    printStatus();
  }
}
