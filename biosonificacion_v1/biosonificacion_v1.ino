/*
  Biosonificación v1 — Arduino UNO WiFi Rev2
  ------------------------------------------
  La planta forma parte de la resistencia de un NE555 en modo astable.
  Cuando cambia la conductividad de la planta, cambia la frecuencia del 555.
  Este sketch mide el periodo de los pulsos en D2, detecta cambios bruscos
  respecto a la media reciente y los convierte en notas MIDI por el puerto
  DIN (Serial1, pin D1/TX, 31250 baudios).

  Conexiones (ver documento):
    555 pin 3  -> D2
    DIN pin 5  -> 220 Ω -> D1 (TX)
    DIN pin 4  -> 220 Ω -> 5V
    DIN pin 2  -> GND

  En la UNO WiFi Rev2, "Serial" es el USB (monitor serie) y "Serial1" son los
  pines D0/D1, así que se puede depurar por USB mientras sale MIDI por el DIN.
*/

#include <Arduino.h>
#include <EEPROM.h>

// ---------------- Ajustes ----------------
const uint8_t  PIN_555          = 2;
const uint8_t  CANAL_MIDI       = 1;      // 1..16
const bool     DEPURAR          = true;   // imprime datos por el monitor serie (115200)
const bool     PRUEBA_AL_INICIO = true;   // toca una escala al arrancar para probar el cableado MIDI

const uint16_t MS_POR_MUESTRA   = 40;     // cada cuánto se toma una muestra del periodo
const uint8_t  N_HISTORIAL      = 24;     // muestras para la media móvil (~1 s)
const float    UMBRAL_Z         = 1.5;    // sensibilidad por defecto: menor = más notas
                                           // (se puede cambiar desde la web; se guarda en EEPROM)
const uint16_t MS_ENTRE_NOTAS   = 90;     // separación mínima entre notas
const uint8_t  NOTA_BASE        = 60;     // Do central (C4)

// Escala pentatónica mayor (intervalos en semitonos): siempre suena "bien"
const int8_t ESCALA[] = {0, 2, 4, 7, 9};
const uint8_t LARGO_ESCALA = sizeof(ESCALA) / sizeof(ESCALA[0]);

// ---------------- Medida del 555 (interrupción) ----------------
volatile unsigned long ultimoFlanco = 0;
volatile unsigned long sumaPeriodos = 0;
volatile uint16_t      nPulsos      = 0;

void flanco555() {
  unsigned long ahora = micros();
  if (ultimoFlanco != 0) {
    sumaPeriodos += ahora - ultimoFlanco;
    nPulsos++;
  }
  ultimoFlanco = ahora;
}

// ---------------- MIDI ----------------
void midiEnviar(uint8_t estado, uint8_t d1, uint8_t d2) {
  Serial1.write(estado);
  Serial1.write(d1 & 0x7F);
  Serial1.write(d2 & 0x7F);
}
void notaOn(uint8_t nota, uint8_t vel) { midiEnviar(0x90 | (CANAL_MIDI - 1), nota, vel); }
void notaOff(uint8_t nota)             { midiEnviar(0x80 | (CANAL_MIDI - 1), nota, 0); }

// Polifonía sencilla: cada voz recuerda su nota y cuándo apagarla
const uint8_t N_VOCES = 8;
struct Voz { uint8_t nota; unsigned long apagarEn; bool activa; };
Voz voces[N_VOCES];

void tocar(uint8_t nota, uint8_t vel, uint16_t duracionMs) {
  // Si esa nota ya suena, la reiniciamos
  for (uint8_t i = 0; i < N_VOCES; i++) {
    if (voces[i].activa && voces[i].nota == nota) { notaOff(nota); voces[i].activa = false; }
  }
  // Busca voz libre; si no hay, roba la que antes iba a terminar
  uint8_t elegida = 0;
  for (uint8_t i = 0; i < N_VOCES; i++) {
    if (!voces[i].activa) { elegida = i; break; }
    if (voces[i].apagarEn < voces[elegida].apagarEn) elegida = i;
  }
  if (voces[elegida].activa) notaOff(voces[elegida].nota);
  notaOn(nota, vel);
  voces[elegida] = { nota, millis() + duracionMs, true };
}

void apagarNotasTerminadas() {
  unsigned long ahora = millis();
  for (uint8_t i = 0; i < N_VOCES; i++) {
    if (voces[i].activa && (long)(ahora - voces[i].apagarEn) >= 0) {
      notaOff(voces[i].nota);
      voces[i].activa = false;
    }
  }
}

uint8_t notaDeGrado(int grado) {
  // grado 0 = NOTA_BASE; positivo sube por la escala, negativo baja
  int octava = (grado >= 0) ? grado / LARGO_ESCALA : -((-grado + LARGO_ESCALA - 1) / LARGO_ESCALA);
  int idx = grado - octava * LARGO_ESCALA;
  int nota = NOTA_BASE + octava * 12 + ESCALA[idx];
  return (uint8_t)constrain(nota, 0, 127);
}

// ---------------- Estadística ----------------
float historial[N_HISTORIAL];
uint8_t posHist = 0, llenas = 0;

void agregarMuestra(float v) {
  historial[posHist] = v;
  posHist = (posHist + 1) % N_HISTORIAL;
  if (llenas < N_HISTORIAL) llenas++;
}

void mediaYDesv(float &media, float &desv) {
  float s = 0, s2 = 0;
  for (uint8_t i = 0; i < llenas; i++) { s += historial[i]; }
  media = s / llenas;
  for (uint8_t i = 0; i < llenas; i++) { float d = historial[i] - media; s2 += d * d; }
  desv = sqrt(s2 / llenas);
}

// ---------------- Umbral ajustable por USB ----------------
// Comando por el puerto serie (115200): "U2.5" + salto de línea.
// El valor se guarda en la EEPROM y se mantiene al apagar la placa.
const int   EE_DIR   = 0;
const float UMIN = 0.5, UMAX = 10.0;
float umbralZ = UMBRAL_Z;

void cargarUmbral() {
  float v; EEPROM.get(EE_DIR, v);
  if (v >= UMIN && v <= UMAX) umbralZ = v;   // si la EEPROM está vacía, usa el valor por defecto
}
void avisarUmbral() { Serial.print(F("# umbral ")); Serial.println(umbralZ, 2); }

char cmd[16]; uint8_t lenCmd = 0;
void leerComandos() {
  while (Serial.available()) {
    char c = Serial.read();
    if (c == '\n' || c == '\r') {
      cmd[lenCmd] = 0;
      if (lenCmd > 1 && (cmd[0] == 'U' || cmd[0] == 'u')) {
        float v = atof(cmd + 1);
        if (v >= UMIN && v <= UMAX) { umbralZ = v; EEPROM.put(EE_DIR, umbralZ); }
        else Serial.println(F("# umbral fuera de rango (0.5 a 10)"));
        avisarUmbral();
      }
      lenCmd = 0;
    } else if (lenCmd < sizeof(cmd) - 1) cmd[lenCmd++] = c;
  }
}

// ---------------- Programa ----------------
unsigned long ultimaMuestra = 0, ultimaNota = 0, ultimoAviso = 0;

void setup() {
  cargarUmbral();
  Serial.begin(115200);
  Serial1.begin(31250);           // velocidad estándar MIDI
  pinMode(PIN_555, INPUT);
  attachInterrupt(digitalPinToInterrupt(PIN_555), flanco555, RISING);

  if (PRUEBA_AL_INICIO) {
    // Escala de prueba: si no oyes esto, revisa el cable/DIN (prueba a cruzar pines 4 y 5)
    for (int g = 0; g <= LARGO_ESCALA; g++) {
      uint8_t n = notaDeGrado(g);
      notaOn(n, 90); delay(180); notaOff(n);
    }
  }
  if (DEPURAR) {
    avisarUmbral();
    Serial.println(F("periodo_us,media_us,z,nota"));
  }
}

void loop() {
  apagarNotasTerminadas();
  leerComandos();

  unsigned long ahora = millis();
  if (ahora - ultimaMuestra < MS_POR_MUESTRA) return;

  // Copia atómica de los datos de la interrupción
  noInterrupts();
  unsigned long suma = sumaPeriodos;
  uint16_t n = nPulsos;
  if (n > 0) { sumaPeriodos = 0; nPulsos = 0; }
  interrupts();

  if (n == 0) {
    // Sin pulsos todavía (planta muy resistiva o desconectada): esperamos más
    if (DEPURAR && ahora - ultimoAviso > 2000) {
      Serial.println(F("# sin pulsos del 555: revisa electrodos y el pin 3 -> D2"));
      ultimoAviso = ahora;
    }
    return;
  }
  ultimaMuestra = ahora;

  float periodo = (float)suma / n;   // microsegundos

  if (llenas >= N_HISTORIAL / 2) {
    float media, desv;
    mediaYDesv(media, desv);
    // Evita que el ruido mínimo dispare notas cuando la señal está muy quieta
    float desvMin = media * 0.002;
    if (desv < desvMin) desv = desvMin;
    float z = (periodo - media) / desv;

    uint8_t notaTocada = 0;   // 0 = no ha sonado nada en esta muestra
    if (fabs(z) > umbralZ && ahora - ultimaNota > MS_ENTRE_NOTAS) {
      // Periodo más corto (frecuencia más alta) -> nota más aguda
      int grado = (int)round(-z * 1.5);
      grado = constrain(grado, -10, 10);
      uint8_t vel = (uint8_t)constrain(50.0f + fabs(z) * 12.0f, 40.0f, 120.0f);
      uint16_t dur = (uint16_t)constrain(900.0f - fabs(z) * 80.0f, 150.0f, 900.0f);
      notaTocada = notaDeGrado(grado);
      tocar(notaTocada, vel, dur);
      ultimaNota = ahora;
    }

    if (DEPURAR) {
      // CSV: periodo_us,media_us,z,nota  (lo lee web/monitor.html)
      Serial.print(periodo, 1); Serial.print(',');
      Serial.print(media, 1);   Serial.print(',');
      Serial.print(z, 2);       Serial.print(',');
      Serial.println(notaTocada);
    }
  }

  agregarMuestra(periodo);
}
