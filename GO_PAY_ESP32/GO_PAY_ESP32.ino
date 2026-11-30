/*
 * GO PAY — ESP32 NFC Reader (PN532, I²C)
 *
 * Wiring (most common PN532 breakout):
 *   PN532 SDA  → ESP32 GPIO 21
 *   PN532 SCL  → ESP32 GPIO 22
 *   PN532 IRQ  → ESP32 GPIO 4   (REQUIRED – do not leave floating)
 *   PN532 RSTO → not connected  (RST_PIN = -1)
 *   PN532 VCC  → 3.3 V or 5 V (check your board)
 *   PN532 GND  → GND
 *
 * PN532 mode switches MUST be set to I²C:
 *   Most breakouts have two DIP switches or solder pads:
 *     SW1 = ON (1), SW2 = OFF (0)   ← I²C mode
 *
 * Serial commands from driver.html:
 *   SCAN  – start scanning for a card
 *   STOP  – stop scanning
 */

#include <Wire.h>
#include <Adafruit_PN532.h>

// ── Pins ──────────────────────────────────────────────────────────────────
#define SDA_PIN  21
#define SCL_PIN  22
#define IRQ_PIN   4   // MUST be physically wired to PN532 IRQ pad
#define RST_PIN  -1   // Not connected

// ── PN532 (I²C with IRQ) ──────────────────────────────────────────────────
Adafruit_PN532 nfc(IRQ_PIN, RST_PIN, &Wire);

static uint8_t raw[192];
static bool    scanRequested = false;
static bool    nfcReady      = false;

// ── I²C bus scanner – confirms PN532 is visible at address 0x24 ───────────
bool i2cDevicePresent(uint8_t addr) {
  Wire.beginTransmission(addr);
  return (Wire.endTransmission() == 0);
}

// ── NDEF Text-record parser ───────────────────────────────────────────────
bool readTextNdef(String &out) {
  int pos = 0;
  for (uint8_t page = 4; page < 52 && pos + 4 <= (int)sizeof(raw); ++page) {
    uint8_t p[4];
    if (!nfc.ntag2xx_ReadPage(page, p)) break;
    for (uint8_t j = 0; j < 4; ++j) raw[pos++] = p[j];
  }
  int t = -1;
  for (int k = 0; k < pos; ++k) {
    if (raw[k] == 0x03) { t = k + 1; break; }
    if (raw[k] == 0xFE) break;
  }
  if (t < 0 || t >= pos) return false;
  int n = raw[t++];
  if (n == 0xFF) {
    if (t + 1 >= pos) return false;
    n = ((int)raw[t] << 8) | raw[t + 1]; t += 2;
  }
  if (n <= 0 || t + n > pos) return false;
  int end = t + n, i = t;
  uint8_t  flags      = raw[i++];
  uint8_t  typeLen    = raw[i++];
  uint32_t payloadLen = 0;
  if (flags & 0x10) { if (i >= end) return false; payloadLen = raw[i++]; }
  else {
    if (i + 3 >= end) return false;
    payloadLen = ((uint32_t)raw[i]<<24)|((uint32_t)raw[i+1]<<16)|
                 ((uint32_t)raw[i+2]<< 8)|(uint32_t)raw[i+3]; i += 4;
  }
  if (flags & 0x08) {
    if (i >= end) return false;
    uint8_t idLen = raw[i++];
    if (i + idLen > end) return false; i += idLen;
  }
  if (typeLen != 1 || i + (int)typeLen + (int)payloadLen > end || raw[i] != 'T') return false;
  i++;
  if (payloadLen < 1) return false;
  uint8_t status = raw[i++];
  uint8_t lang   = status & 0x3F;
  if (lang > payloadLen - 1 || i + lang > end) return false;
  i += lang;
  int textLen = (int)payloadLen - 1 - lang;
  if (textLen <= 0 || i + textLen > end) return false;
  out = "";
  for (int j = 0; j < textLen; j++) out += (char)raw[i + j];
  return true;
}

// ── Fare extractor ────────────────────────────────────────────────────────
bool getFare(const String &s, float &amount, String &currency) {
  if (s.indexOf("\"project\":\"GO PAY\"") == -1) return false;
  if (s.indexOf("\"type\":\"demo_fare\"")  == -1) return false;
  int k = s.indexOf("\"amount_egp\""); if (k < 0) return false;
  int c = s.indexOf(':', k);           if (c < 0) return false;
  int a = c + 1;
  while (a < (int)s.length() && isspace((unsigned char)s[a])) a++;
  int b = a;
  while (b < (int)s.length() && (isDigit((unsigned char)s[b]) || s[b] == '.')) b++;
  if (b == a) return false;
  amount = s.substring(a, b).toFloat(); currency = "EGP";
  int ck = s.indexOf("\"currency\"");
  if (ck >= 0) {
    int cc = s.indexOf(':', ck), q1 = s.indexOf('"', cc+1), q2 = s.indexOf('"', q1+1);
    if (q1 >= 0 && q2 > q1) currency = s.substring(q1+1, q2);
  }
  return amount > 0;
}

// ── NFC init ──────────────────────────────────────────────────────────────
bool initNFC() {
  // FIX 1: Slow I²C to 100 kHz – PN532 is not reliable at 400 kHz
  Wire.setClock(100000);

    // FIX 2: Scan ALL I²C addresses – report every device found
  Serial.println("DEBUG|I2C_SCAN|Scanning 0x01-0x7F...");
  bool anyFound = false;
  for (uint8_t addr = 1; addr < 128; addr++) {
    Wire.beginTransmission(addr);
    if (Wire.endTransmission() == 0) {
      Serial.print("DEBUG|I2C_SCAN|Device at 0x");
      if (addr < 16) Serial.print("0");
      Serial.println(addr, HEX);
      anyFound = true;
    }
  }
  if (!anyFound) {
    Serial.println("DEBUG|I2C_SCAN|NO devices found – check SDA/SCL wiring and VCC");
    return false;
  }
  if (!i2cDevicePresent(0x24)) {
    Serial.println("DEBUG|I2C_SCAN|PN532 NOT at 0x24 – see addresses above, check mode switches");
    return false;
  }
  Serial.println("DEBUG|I2C_SCAN|PN532 confirmed at 0x24");

  nfc.begin();
  uint32_t v = nfc.getFirmwareVersion();
  if (!v) {
    Serial.println("DEBUG|FW|getFirmwareVersion returned 0");
    return false;
  }
  Serial.print("PN532_FW:"); Serial.print((v>>24)&0xFF);
  Serial.print('.'); Serial.println((v>>16)&0xFF);

  // FIX 3: Use a small retry count (5) so IRQ fires quickly when a card
  //         is present, instead of 0xFF which delays the signal.
  nfc.setPassiveActivationRetries(0x05);
  nfc.SAMConfig();
  return true;
}

// ── Setup ─────────────────────────────────────────────────────────────────
void setup() {
  Serial.begin(115200);
  delay(500);

  // FIX 4: Configure IRQ as INPUT (external pull-up on PN532 board).
  //         Do NOT use INPUT_PULLUP if the board already has a pull-up resistor.
  pinMode(IRQ_PIN, INPUT);

  Wire.begin(SDA_PIN, SCL_PIN);
  Serial.println("GO PAY READER START");

  // Retry init up to 5 times (keeps board responsive, doesn't freeze)
  for (int attempt = 1; attempt <= 5; attempt++) {
    Serial.print("NFC_INIT:"); Serial.println(attempt);
    if (initNFC()) { nfcReady = true; Serial.println("READY"); return; }
    delay(600);
  }
  Serial.println("PN532_NOT_FOUND|تحقق: 1) مفاتيح وضع I2C على اللوحة  2) توصيل IRQ على GPIO4  3) VCC صح");
}

// ── Loop ──────────────────────────────────────────────────────────────────
void loop() {
  // Always handle serial first so STOP works even mid-scan
  while (Serial.available()) {
    String cmd = Serial.readStringUntil('\n'); cmd.trim();
    if (cmd == "SCAN") {
      if (!nfcReady) { Serial.println("ERROR|PN532 لم يتم تهيئته – تحقق من التوصيل"); }
      else           { scanRequested = true;  Serial.println("SCAN_STARTED"); }
    } else if (cmd == "STOP") {
      scanRequested = false; Serial.println("SCAN_STOPPED");
    }
  }

  if (!scanRequested || !nfcReady) { delay(10); return; }

  uint8_t uid[7], uidLen = 0;

  // FIX 5: Use 1000 ms timeout (not 500) – gives enough time for IRQ to
  //         assert after setPassiveActivationRetries(0x05) completes.
  if (nfc.readPassiveTargetID(PN532_MIFARE_ISO14443A, uid, &uidLen, 1000)) {
    // Print UID
    Serial.print("DEBUG|UID|");
    for (uint8_t j = 0; j < uidLen; j++) {
      if (uid[j] < 0x10) Serial.print('0');
      Serial.print(uid[j], HEX);
      if (j + 1 < uidLen) Serial.print(':');
    }
    Serial.println();

    String txt; float amount = 0; String currency = "EGP";
    if (readTextNdef(txt)) {
      Serial.print("DEBUG|NDEF|"); Serial.println(txt);
      if (getFare(txt, amount, currency)) {
        Serial.print("CARD|"); Serial.print(amount, 2); Serial.print('|'); Serial.println(currency);
      } else {
        Serial.println("CARD_ERROR|بيانات الكارت لا تحتوي على أجرة GO PAY صحيحة");
      }
    } else {
      Serial.println("CARD_ERROR|تم اكتشاف الكارت لكن قراءة NDEF فشلت — تأكد أن الكارت يدعم NDEF وتمت الكتابة عليه بـ passenger.html");
    }
    delay(1500); // debounce
  }
}
