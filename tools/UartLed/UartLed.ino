// UartLed – Testsketch fuer den Augen-XIAO
// Prueft, ob die Zeilen der Bruecke auf D6 (GPIO43) ankommen.
// Gelbe LED: ruhiges Blinken = gueltige Zeilen | Flackern = Bytes, aber kaputt | aus = nichts
// Wichtig: GPIO43 ist ab Werk UART0-TX, darum vor dem UART-Start pinMode(43, INPUT).

char buf[64]; int len = 0;
uint32_t bytes = 0, good = 0, bad = 0, lastGoodMs = 0, lastByteMs = 0;
bool everGood = false, everByte = false;
char lastLine[64] = "";

bool lineOk(const char* s) {
  char st[24]; int a, b;
  if (sscanf(s, "%23s %d %d", st, &a, &b) < 3) return false;
  for (const char* p = st; *p; p++)
    if (!((*p >= 'a' && *p <= 'z') || *p == '_')) return false;
  return true;
}

void setup() {
  pinMode(LED_BUILTIN, OUTPUT);
  Serial.begin(115200);
  pinMode(43, INPUT);                          // GPIO43 von UART0-TX befreien
  Serial1.begin(115200, SERIAL_8N1, 43, -1);   // D6 empfangen
}

void loop() {
  uint32_t now = millis();
  while (Serial1.available()) {
    char c = Serial1.read();
    bytes++; lastByteMs = now; everByte = true;
    if (c == '\n' || c == '\r') {
      if (len > 0) {
        buf[len] = 0;
        if (lineOk(buf)) { good++; lastGoodMs = now; everGood = true; } else bad++;
        strcpy(lastLine, buf); len = 0;
      }
    } else if (len < 63) buf[len++] = (c >= 32 && c < 127) ? c : '?';
  }

  bool on;
  if (everGood && now - lastGoodMs < 3000)       on = (now / 500) % 2;
  else if (everByte && now - lastByteMs < 2000)  on = (now / 60) % 2;
  else                                           on = false;
  digitalWrite(LED_BUILTIN, on ? LOW : HIGH);

  static uint32_t lastPrint = 0;
  if (now - lastPrint >= 1000) {
    lastPrint = now;
    if (Serial) Serial.printf("D6: %lu Zeichen, %lu gut, %lu kaputt, zuletzt \"%s\"\n",
                              (unsigned long)bytes, (unsigned long)good,
                              (unsigned long)bad, lastLine);
  }
}
