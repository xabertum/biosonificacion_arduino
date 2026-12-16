/*
  Biosonificación v4 — la NOTA es la FRECUENCIA REAL de la planta
  ----------------------------------------------------------------
  La frecuencia del 555 (unas decenas de Hz) es demasiado grave para oírse,
  así que se sube un número entero de octavas (×2, ×4, ×8, ×16...). Subir
  octavas no cambia "qué nota es": un Fa# a 23 Hz sigue siendo Fa# a 368 Hz.

    frecuencia oída = frecuencia de la planta × 2^OCTAVAS
    nota MIDI       = la nota de piano más cercana a esa frecuencia
    pitch bend      = la diferencia (en cents) para que suene la frecuencia EXACTA

  Si la frecuencia de la planta sube un 6 %, la nota sube un semitono.
  No hay rangos, ni escalas, ni calibración: es la planta tal cual.

  Las octavas se eligen solas al arrancar para que la nota caiga entre
  Do4 y Do5 (262–523 Hz) y después se quedan fijas (así la altura es real y
  no salta de octava). Puedes fijarlas tú con OCTAVAS_FIJAS.

  En Ableton: deja el "Pitch Bend Range" del instrumento en 2 semitonos
  (el valor por defecto) para que la afinación fina sea exacta.

  Conexiones: las mismas que la v1 (555 pin 3 -> D2, MIDI por D1/TX).
  Monitor serie (115200): periodo_us,periodo_suave_us,semitonos_desde_Do4,nota
*/

#include <Arduino.h>

// ---------------- Ajustes ----------------
const uint8_t  PIN_555          = 2;
const uint8_t  CANAL_MIDI       = 1;
const bool     PRUEBA_AL_INICIO = true;

const uint16_t PASO_MS          = 250;    // cada cuánto se mide
const float    SUAVIZADO        = 0.35;   // 0..1: menor = altura más estable
const int8_t   OCTAVAS_FIJAS    = -1;     // -1 = automático; o p. ej. 4 (×16)
const bool     USAR_PITCH_BEND  = true;   // afinación exacta (false = nota de piano más cercana)
const float    RANGO_BEND       = 2.0;    // semitonos: debe coincidir con el del instrumento
const float    HISTERESIS       = 0.15;   // semitonos de margen para cambiar de nota (sin bend)
const uint16_t REPETIR_MS       = 2000;   // re-ataca la nota aunque no cambie (0 = nunca)
const uint8_t  VELOCIDAD        = 90;

// ---------------- Medida del 555 ----------------
volatile unsigned long ultimoFlanco = 0, sumaPeriodos = 0;
volatile uint16_t nPulsos = 0;
void flanco555() {
  unsigned long ahora = micros();
  if (ultimoFlanco != 0) { sumaPeriodos += ahora - ultimoFlanco; nPulsos++; }
  ultimoFlanco = ahora;
}

// ---------------- MIDI ----------------
void midi3(uint8_t e, uint8_t a, uint8_t b) { Serial1.write(e); Serial1.write(a & 0x7F); Serial1.write(b & 0x7F); }
void notaOn(uint8_t n)  { midi3(0x90 | (CANAL_MIDI - 1), n, VELOCIDAD); }
void notaOff(uint8_t n) { midi3(0x80 | (CANAL_MIDI - 1), n, 0); }
void pitchBend(float semis) {             // semis entre -RANGO_BEND y +RANGO_BEND
  long v = 8192 + (long)round(semis / RANGO_BEND * 8192.0);
  v = constrain(v, 0, 16383);
  midi3(0xE0 | (CANAL_MIDI - 1), v & 0x7F, (v >> 7) & 0x7F);
}

const char* NOMBRES[] = {"Do","Do#","Re","Re#","Mi","Fa","Fa#","Sol","Sol#","La","La#","Si"};
void imprimirNota(uint8_t n) { Serial.print(NOMBRES[n % 12]); Serial.print(n / 12 - 1); }

// ---------------- Estado ----------------
float periodoSuave = 0;
int8_t octavas = OCTAVAS_FIJAS;
uint8_t notaActual = 0;                  // 0 = ninguna sonando
unsigned long ultimoPaso = 0, ultimoAtaque = 0, ultimoAviso = 0, ultimoInfo = 0;

void setup() {
  Serial.begin(115200);
  Serial1.begin(31250);
  pinMode(PIN_555, INPUT);
  attachInterrupt(digitalPinToInterrupt(PIN_555), flanco555, RISING);
  pitchBend(0);
  if (PRUEBA_AL_INICIO) {
    const uint8_t prueba[] = {60, 62, 64, 67, 69, 72};
    for (uint8_t i = 0; i < 6; i++) { notaOn(prueba[i]); delay(180); notaOff(prueba[i]); }
  }
  Serial.println(F("# v4: la nota es la frecuencia real de la planta x 2^octavas"));
  Serial.println(F("periodo_us,periodo_suave_us,semitonos_desde_Do4,nota"));
}

void loop() {
  while (Serial.available()) Serial.read();    // sin comandos en esta versión

  unsigned long ahora = millis();
  if (ahora - ultimoPaso < PASO_MS) return;

  noInterrupts();
  unsigned long suma = sumaPeriodos; uint16_t n = nPulsos;
  if (n > 0) { sumaPeriodos = 0; nPulsos = 0; }
  interrupts();

  if (n == 0) {
    if (ahora - ultimoAviso > 2000) {
      Serial.println(F("# sin pulsos del 555: revisa electrodos y el pin 3 -> D2"));
      ultimoAviso = ahora;
      if (notaActual) { notaOff(notaActual); notaActual = 0; }
    }
    return;
  }
  ultimoPaso = ahora;

  float periodo = (float)suma / n;              // µs
  if (periodoSuave == 0) periodoSuave = periodo;
  periodoSuave += SUAVIZADO * (periodo - periodoSuave);
  float fPlanta = 1e6 / periodoSuave;           // Hz

  // Octavas automáticas: la primera medida decide, para caer entre Do4 y Do5
  if (octavas < 0) {
    octavas = 0;
    while (fPlanta * (1L << octavas) < 261.63 && octavas < 14) octavas++;
    Serial.print(F("# frecuencia de la planta ")); Serial.print(fPlanta, 2);
    Serial.print(F(" Hz -> se sube ")); Serial.print(octavas); Serial.println(F(" octavas"));
  }
  float fOida = fPlanta * (float)(1L << octavas);
  float midiExacto = 69.0 + 12.0 * log(fOida / 440.0) / log(2.0);   // 60 = Do4

  // Nota de piano más cercana (con un poco de margen para no temblar entre dos)
  uint8_t nueva = (uint8_t)constrain((int)round(midiExacto), 0, 127);
  if (notaActual && !USAR_PITCH_BEND && fabs(midiExacto - notaActual) < 0.5 + HISTERESIS) nueva = notaActual;
  if (notaActual && USAR_PITCH_BEND && fabs(midiExacto - notaActual) < 0.5 + HISTERESIS &&
      fabs(midiExacto - notaActual) < RANGO_BEND) nueva = notaActual;   // el bend cubre la diferencia

  uint8_t tocada = 0;
  if (USAR_PITCH_BEND) pitchBend(midiExacto - nueva);   // afina a la frecuencia exacta
  if (nueva != notaActual || (REPETIR_MS && ahora - ultimoAtaque >= REPETIR_MS)) {
    if (notaActual) notaOff(notaActual);
    notaOn(nueva);
    notaActual = nueva; tocada = nueva; ultimoAtaque = ahora;
  }

  Serial.print(periodo, 1);      Serial.print(',');
  Serial.print(periodoSuave, 1); Serial.print(',');
  Serial.print(midiExacto - 60.0, 2); Serial.print(',');
  Serial.println(tocada);

  if (ahora - ultimoInfo > 5000) {               // resumen legible cada 5 s
    ultimoInfo = ahora;
    Serial.print(F("# planta ")); Serial.print(fPlanta, 2); Serial.print(F(" Hz x"));
    Serial.print(1L << octavas); Serial.print(F(" = ")); Serial.print(fOida, 1);
    Serial.print(F(" Hz = ")); imprimirNota(notaActual);
    float cents = (midiExacto - notaActual) * 100.0;
    Serial.print(cents >= 0 ? F(" +") : F(" ")); Serial.print(cents, 0); Serial.println(F(" cents"));
  }
}
