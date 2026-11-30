#include <Wire.h>
#include <Adafruit_PN532.h>

// Pins
#define SDA_PIN 21
#define SCL_PIN 22
#define IRQ_PIN 4

// No RESET wire connected
Adafruit_PN532 nfc(IRQ_PIN, -1, &Wire);

uint8_t raw[192];

bool scanRequested = false;
bool nfcReady = false;

// Read NDEF Text
bool readTextNdef(String &out) {
  int pos = 0;

  for (uint8_t page = 4; page < 52; page++) {
    if (pos + 4 > sizeof(raw)) break;

    uint8_t p[4];

    if (!nfc.ntag2xx_ReadPage(page, p)) break;

    for (int j = 0; j < 4; j++) {
      raw[pos++] = p[j];
    }
  }

  int t = -1;

  for (int k = 0; k < pos; k++) {
    if (raw[k] == 0x03) {
      t = k + 1;
      break;
    }

    if (raw[k] == 0xFE) break;
  }

  if (t < 0 || t >= pos) return false;

  int n = raw[t++];

  if (n == 0xFF) {
    if (t + 1 >= pos) return false;

    n = ((int)raw[t] << 8) | raw[t + 1];
    t += 2;
  }

  if (n <= 0 || t + n > pos) return false;

  int end = t + n;
  int i = t;

  uint8_t flags = raw[i++];
  uint8_t typeLen = raw[i++];

  uint32_t payloadLen = 0;

  if (flags & 0x10) {
    if (i >= end) return false;
    payloadLen = raw[i++];
  } else {
    if (i + 3 >= end) return false;

    payloadLen =
      ((uint32_t)raw[i] << 24) |
      ((uint32_t)raw[i + 1] << 16) |
      ((uint32_t)raw[i + 2] << 8) |
      raw[i + 3];

    i += 4;
  }

  if (flags & 0x08) {
    if (i >= end) return false;

    uint8_t idLen = raw[i++];

    if (i + idLen > end) return false;

    i += idLen;
  }

  if (typeLen != 1 || i + typeLen + payloadLen > end)
    return false;

  if (raw[i] != 'T') return false;

  i++;

  if (payloadLen < 1) return false;

  uint8_t lang = raw[i++] & 0x3F;

  if (lang > payloadLen - 1 || i + lang > end)
    return false;

  i += lang;

  int textLen = payloadLen - 1 - lang;

  if (textLen <= 0 || i + textLen > end)
    return false;

  out = "";

  for (int j = 0; j < textLen; j++) {
    out += (char)raw[i + j];
  }

  return true;
}

// Extract GO PAY fare
bool getFare(String s, float &amount, String &currency) {

  if (s.indexOf("\"project\":\"GO PAY\"") < 0)
    return false;

  if (s.indexOf("\"type\":\"demo_fare\"") < 0)
    return false;

  int k = s.indexOf("\"amount_egp\"");

  if (k < 0) return false;

  int c = s.indexOf(':', k);

  if (c < 0) return false;

  int a = c + 1;

  while (a < s.length() && isspace((unsigned char)s[a]))
    a++;

  int b = a;

  while (b < s.length() &&
         (isDigit(s[b]) || s[b] == '.')) {
    b++;
  }

  if (b == a) return false;

  amount = s.substring(a, b).toFloat();

  currency = "EGP";

  int ck = s.indexOf("\"currency\"");

  if (ck >= 0) {
    int cc = s.indexOf(':', ck);

    if (cc >= 0) {
      int q1 = s.indexOf('"', cc + 1);
      int q2 = s.indexOf('"', q1 + 1);

      if (q1 >= 0 && q2 > q1)
        currency = s.substring(q1 + 1, q2);
    }
  }

  return amount > 0 && currency == "EGP";
}

// Setup
void setup() {

  Serial.begin(115200);
  Serial.setTimeout(50);

  delay(1000);

  Wire.begin(SDA_PIN, SCL_PIN);

  pinMode(IRQ_PIN, INPUT_PULLUP);

  Serial.println();
  Serial.println("GO PAY SYSTEM");
  Serial.println("PN532 STARTING");

  nfc.begin();

  uint32_t version = nfc.getFirmwareVersion();

  if (!version) {
    Serial.println("PN532_NOT_FOUND");
    return;
  }

  Serial.print("PN532 VERSION: ");
  Serial.println((version >> 16) & 0xFF);

  nfc.setPassiveActivationRetries(0xFF);

  nfc.SAMConfig();

  nfcReady = true;

  Serial.println("READY");
  Serial.println("WAITING FOR SCAN COMMAND");
}

// Main loop
void loop() {

  // Receive commands from driver website
  while (Serial.available()) {

    String cmd = Serial.readStringUntil('\n');

    cmd.trim();

    if (cmd == "SCAN") {

      if (!nfcReady) {
        Serial.println("ERROR|PN532_NOT_READY");
      } else {
        scanRequested = true;
        Serial.println("SCAN_STARTED");
      }

    }

    else if (cmd == "STOP") {

      scanRequested = false;

      Serial.println("SCAN_STOPPED");
    }
  }

  if (!scanRequested || !nfcReady) {
    delay(10);
    return;
  }

  uint8_t uid[7];
  uint8_t uidLength = 0;

  bool success = nfc.readPassiveTargetID(
    PN532_MIFARE_ISO14443A,
    uid,
    &uidLength,
    500
  );

  if (success) {

    // UID debug
    Serial.print("DEBUG|UID|");

    for (int j = 0; j < uidLength; j++) {

      if (uid[j] < 0x10)
        Serial.print("0");

      Serial.print(uid[j], HEX);
      Serial.print(" ");
    }

    Serial.println();

    String txt;
    float amount = 0;
    String currency = "EGP";

    // Read card
    if (readTextNdef(txt)) {

      Serial.print("DEBUG|NDEF|");
      Serial.println(txt);

      if (getFare(txt, amount, currency)) {

        // Main message for driver website
        Serial.print("CARD|");
        Serial.print(amount, 2);
        Serial.print("|");
        Serial.println(currency);

      } else {

        Serial.println("CARD_ERROR|INVALID_GO_PAY_DATA");
      }

    } else {

      Serial.println("CARD_ERROR|NDEF_READ_FAILED");
    }

    delay(1200);
  }
}