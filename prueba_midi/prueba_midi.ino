/*
  Prueba MIDI: toca un Do (nota 60) cada segundo por Serial1 (D1/TX -> DIN)
  y enciende el LED de la placa a la vez. Sirve para comprobar el cableado
  MIDI sin depender del 555.
*/
void setup() {
  Serial.begin(115200);
  Serial1.begin(31250);
  pinMode(LED_BUILTIN, OUTPUT);
}

void loop() {
  digitalWrite(LED_BUILTIN, HIGH);
  Serial1.write(0x90); Serial1.write(60); Serial1.write(100);   // Note On canal 1
  Serial.println(F("nota ON"));
  delay(500);
  digitalWrite(LED_BUILTIN, LOW);
  Serial1.write(0x80); Serial1.write(60); Serial1.write(0);     // Note Off
  delay(500);
}
