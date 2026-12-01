// PinTest – Testsketch fuer den Augen-XIAO, ersetzt ein Multimeter
// Ein UART-Sendepin liegt in Ruhe auf HIGH. Mit Pull-down heisst:
//   HIGH = Draht durchgaengig und Bruecke laeuft | LOW = nichts kommt an
//   Flanken/s > 0 = es kommen Daten (eine Bruecken-Zeile "unknown -1 0 - -" = 102 Flanken)
// LED: am Anfang 3x blinken = Selbsttest
//   danach dauerhaft AN = Pin HIGH, keine Daten | flackert = Daten | AUS = LOW

volatile uint32_t edges43 = 0, edges44 = 0;
void IRAM_ATTR isr43() { edges43++; }
void IRAM_ATTR isr44() { edges44++; }

void led(bool on) { digitalWrite(LED_BUILTIN, on ? LOW : HIGH); }

void setup() {
  pinMode(LED_BUILTIN, OUTPUT);
  for (int i = 0; i < 3; i++) { led(true); delay(300); led(false); delay(300); }
  Serial.begin(115200);
  pinMode(43, INPUT_PULLDOWN);   // D6
  pinMode(44, INPUT_PULLDOWN);   // D7
  attachInterrupt(digitalPinToInterrupt(43), isr43, CHANGE);
  attachInterrupt(digitalPinToInterrupt(44), isr44, CHANGE);
}

void loop() {
  static uint32_t last = 0, prev43 = 0, prev44 = 0, d43 = 0, d44 = 0;
  uint32_t now = millis();
  if (now - last >= 1000) {
    last = now;
    uint32_t e43 = edges43, e44 = edges44;
    d43 = e43 - prev43; d44 = e44 - prev44;
    prev43 = e43; prev44 = e44;
    if (Serial)
      Serial.printf("D6 (GPIO43): %s, %lu Flanken/s   |   D7 (GPIO44): %s, %lu Flanken/s\n",
                    digitalRead(43) ? "HIGH" : "LOW ", (unsigned long)d43,
                    digitalRead(44) ? "HIGH" : "LOW ", (unsigned long)d44);
  }
  bool data = (d43 + d44) > 0;
  bool high = digitalRead(43) || digitalRead(44);
  if (data)      led((now / 60) % 2);
  else if (high) led(true);
  else           led(false);
}
