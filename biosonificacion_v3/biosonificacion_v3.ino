/*
  Biosonificación v3 — igual que la v2 pero con RANGO FIJO
  --------------------------------------------------------
  Cada frecuencia da siempre la misma nota: F_MIN = Do3, F_MAX = Do5.
  Ajustado para el tronco del palo de Brasil (entre ~16 y ~21 Hz con 4,7 nF).
  Si cambias de planta o de condensador, cambia F_MIN y F_MAX
  (con la planta anterior, ~82 Hz, valdría 70 y 95).

  En la v1 sonaban los cambios bruscos (z). Aquí la frecuencia del 555
  decide directamente qué nota suena: frecuencia más alta = nota más aguda.

  Cada PASO_MS se mide la frecuencia media y se coloca dentro de un rango
  [fMin, fMax]. La parte baja del rango da Do3 y la alta Do5, recorriendo
  la escala pentatónica (11 notas en dos octavas).

  El rango puede ser:
    - AUTOMÁTICO (por defecto): se adapta solo a la planta. Se abre cuando la
      frecuencia sale de él y se va cerrando despacio (en torno a un minuto), así que
      siempre aprovecha las dos octavas aunque la planta cambie poco.
    - FIJO: pones tú F_MIN y F_MAX en Hz (la frecuencia "absoluta" pura).

  Conexiones: las mismas que la v1 (555 pin 3 -> D2, MIDI por D1/TX).
  Monitor serie (115200): periodo_us,centro_us,posicion,nota
    "posicion" va de -3 (fMin) a +3 (fMax) para que se vea bien en la web.
*/

#include <Arduino.h>

// ---------------- Ajustes ----------------
const uint8_t  PIN_555          = 2;
const uint8_t  CANAL_MIDI       = 1;
const bool     DEPURAR          = true;
const bool     PRUEBA_AL_INICIO = true;

const uint16_t PASO_MS          = 250;    // ritmo: una posible nota cada 250 ms
const bool     SOLO_CAMBIOS     = true;   // true: solo suena cuando cambia la nota
const uint8_t  REPETIR_CADA     = 8;      // ...pero repite la misma cada 8 pasos (2 s) para no quedar mudo; 0 = nunca
const uint16_t DURACION_MS      = 450;    // duración de cada nota

const uint8_t  NOTA_BASE        = 60;     // centro del rango = Do4; extremos Do3 y Do5
const int8_t   ESCALA[]         = {0, 2, 4, 7, 9};   // pentatónica mayor
const uint8_t  LARGO_ESCALA     = sizeof(ESCALA) / sizeof(ESCALA[0]);
const int8_t   GRADOS           = 5;      // grados a cada lado del centro (5 = una octava)

// Rango de frecuencias
const bool     RANGO_FIJO       = true;   // true = usa F_MIN/F_MAX
const float    F_MIN            = 14.0;   // Hz (solo con RANGO_FIJO)
const float    F_MAX            = 28.0;   // Hz (solo con RANGO_FIJO)
const float    SPAN_MIN         = 0.01;   // rango automático mínimo: 1 % (evita que el ruido mande)
const float    RELAJAR          = 0.001;  // cuánto se cierra el rango en cada paso (~1 min; más = se adapta antes)
const float    HISTERESIS       = 0.6;    // en grados: evita que dos notas vecinas se alternen por ruido

// ---------------- Medida del 555 ----------------
volatile unsigned long ultimoFlanco = 0, sumaPeriodos = 0;
volatile uint16_t nPulsos = 0;
void flanco555() {
  unsigned long ahora = micros();
  if (ultimoFlanco != 0) { sumaPeriodos += ahora - ultimoFlanco; nPulsos++; }
  ultimoFlanco = ahora;
}

// ---------------- MIDI ----------------
void midiEnviar(uint8_t e, uint8_t a, uint8_t b) { Serial1.write(e); Serial1.write(a & 0x7F); Serial1.write(b & 0x7F); }
void notaOn(uint8_t n, uint8_t v) { midiEnviar(0x90 | (CANAL_MIDI - 1), n, v); }
void notaOff(uint8_t n)           { midiEnviar(0x80 | (CANAL_MIDI - 1), n, 0); }

const uint8_t N_VOCES = 6;
struct Voz { uint8_t nota; unsigned long apagarEn; bool activa; };
Voz voces[N_VOCES];

void tocar(uint8_t nota, uint8_t vel, uint16_t dur) {
  for (uint8_t i = 0; i < N_VOCES; i++)
    if (voces[i].activa && voces[i].nota == nota) { notaOff(nota); voces[i].activa = false; }
  uint8_t e = 0;
  for (uint8_t i = 0; i < N_VOCES; i++) {
    if (!voces[i].activa) { e = i; break; }
    if (voces[i].apagarEn < voces[e].apagarEn) e = i;
  }
  if (voces[e].activa) notaOff(voces[e].nota);
  notaOn(nota, vel);
  voces[e] = { nota, millis() + dur, true };
}
void apagarNotasTerminadas() {
  unsigned long ahora = millis();
  for (uint8_t i = 0; i < N_VOCES; i++)
    if (voces[i].activa && (long)(ahora - voces[i].apagarEn) >= 0) { notaOff(voces[i].nota); voces[i].activa = false; }
}
uint8_t notaDeGrado(int g) {
  int oct = (g >= 0) ? g / LARGO_ESCALA : -((-g + LARGO_ESCALA - 1) / LARGO_ESCALA);
  int idx = g - oct * LARGO_ESCALA;
  return (uint8_t)constrain(NOTA_BASE + oct * 12 + ESCALA[idx], 0, 127);
}

// ---------------- Rango y nota ----------------
float fMin = 0, fMax = 0;           // rango actual (Hz)
int   gradoActual = 0;
float posAnterior = 0.5;
uint8_t pasosIguales = 0;

void actualizarRango(float f) {
  if (RANGO_FIJO) { fMin = F_MIN; fMax = F_MAX; return; }
  if (fMin == 0) { fMin = f * (1 - SPAN_MIN / 2); fMax = f * (1 + SPAN_MIN / 2); }
  if (f < fMin) fMin = f;
  if (f > fMax) fMax = f;
  fMin += (f - fMin) * RELAJAR;      // el rango se va cerrando hacia la frecuencia actual
  fMax -= (fMax - f) * RELAJAR;
  if (fMax / fMin < 1 + SPAN_MIN) {  // nunca más estrecho que SPAN_MIN
    float c = sqrt(fMin * fMax);
    fMin = c / sqrt(1 + SPAN_MIN); fMax = c * sqrt(1 + SPAN_MIN);
  }
}

// ---------------- Programa ----------------
unsigned long ultimoPaso = 0, ultimoAviso = 0;

void setup() {
  Serial.begin(115200);
  Serial1.begin(31250);
  pinMode(PIN_555, INPUT);
  attachInterrupt(digitalPinToInterrupt(PIN_555), flanco555, RISING);
  if (PRUEBA_AL_INICIO)
    for (int g = 0; g <= LARGO_ESCALA; g++) { uint8_t n = notaDeGrado(g); notaOn(n, 90); delay(180); notaOff(n); }
  if (DEPURAR) {
    Serial.println(F("# v3: rango fijo 14-28 Hz (la linea verde es la posicion en el rango)"));
    Serial.println(F("periodo_us,centro_us,posicion,nota"));
  }
}

void loop() {
  apagarNotasTerminadas();
  while (Serial.available()) Serial.read();   // la v2 no usa el umbral: ignora comandos

  unsigned long ahora = millis();
  if (ahora - ultimoPaso < PASO_MS) return;

  noInterrupts();
  unsigned long suma = sumaPeriodos; uint16_t n = nPulsos;
  if (n > 0) { sumaPeriodos = 0; nPulsos = 0; }
  interrupts();

  if (n == 0) {
    if (DEPURAR && ahora - ultimoAviso > 2000) { Serial.println(F("# sin pulsos del 555: revisa electrodos y el pin 3 -> D2")); ultimoAviso = ahora; }
    return;
  }
  ultimoPaso = ahora;

  float periodo = (float)suma / n;          // µs
  float f = 1e6 / periodo;                  // Hz
  actualizarRango(f);

  // Posición logarítmica dentro del rango: 0 = fMin, 1 = fMax
  float pos = (log(f) - log(fMin)) / (log(fMax) - log(fMin));
  pos = constrain(pos, 0.0f, 1.0f);
  float gradoReal = (pos - 0.5f) * 2 * GRADOS;              // -GRADOS .. +GRADOS
  if (fabs(gradoReal - gradoActual) > HISTERESIS) gradoActual = (int)round(gradoReal);

  uint8_t nota = notaDeGrado(gradoActual);
  uint8_t tocada = 0;
  static uint8_t ultimaNota = 0;
  if (!SOLO_CAMBIOS || nota != ultimaNota || (REPETIR_CADA && ++pasosIguales >= REPETIR_CADA)) {
    // fuerza según lo rápido que se mueve la frecuencia
    uint8_t vel = (uint8_t)constrain(70.0f + fabs(pos - posAnterior) * 300.0f, 60.0f, 120.0f);
    tocar(nota, vel, DURACION_MS);
    tocada = nota; ultimaNota = nota; pasosIguales = 0;
  }
  posAnterior = pos;

  if (DEPURAR) {
    float centro = 1e6 / sqrt(fMin * fMax);
    Serial.print(periodo, 1); Serial.print(',');
    Serial.print(centro, 1);  Serial.print(',');
    Serial.print((pos - 0.5f) * 6, 2); Serial.print(',');
    Serial.println(tocada);
  }
}
