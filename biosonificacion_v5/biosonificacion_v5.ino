/*
  Biosonificación v5 — v4 (nota = frecuencia real de la planta) + TIRA LED
  ------------------------------------------------------------------------
  La parte musical es exactamente la de la v4. Además, la UNO WiFi Rev2
  dibuja una animación y la manda por WiFi (UDP) al ESP32 con WLED, que la
  pinta en la tira WS2812. La luz va a la vez que la música:

    COLOR    = la nota que suena. Cada una de las 12 notas tiene su color
               (Do rojo, Re amarillo, Mi verde, Sol cian, La azul, Si rosa...)
               y con el pitch bend el color se desliza igual que el sonido.
    ONDAS    = cada vez que se ataca una nota sale una onda de luz desde el
               centro de la tira hacia los extremos. Nota nueva = onda fuerte;
               repetición de la misma nota = onda suave.
    OLEAJE   = un brillo suave que recorre la tira. Va más rápido cuanto más
               "se mueve" la planta (cuanto más cambia su frecuencia).
    REPOSO   = si el 555 deja de dar pulsos, la tira baja casi a oscuras.

  Si la UNO deja de mandar datos, WLED vuelve solo a su efecto normal en
  TIMEOUT_WLED segundos. Si no hay WiFi, la música sigue funcionando igual.

  Necesita:
    - Librería WiFiNINA (Gestor de librerías del IDE).
    - En WLED: Config -> Sync Interfaces -> Realtime -> "Receive UDP realtime"
      activado (puerto 21324, el de serie) y el número de LEDs correcto.
    - El ESP32 con su propia red WLED-AP encendida (así viene de fábrica si no le pones
      ninguna WiFi). La UNO se conecta a ella, sin router. Para ir por la WiFi de casa,
      mira RED_DEL_ESP32 más abajo.

  Conexiones de la UNO: las mismas que la v1/v4 (555 pin 3 -> D2, MIDI por D1/TX).
  Monitor serie (115200): periodo_us,periodo_suave_us,semitonos_desde_Do4,nota
*/

#include <Arduino.h>
#include <WiFiNINA.h>
#include <WiFiUdp.h>

// ---------------- Conexión con el ESP32 ----------------
// 1 = directa: la UNO se une a la red que crea el propio ESP32. No hace falta router.
// 0 = por la WiFi de casa: usa arduino_secrets.h y la IP que el router dé al ESP32.
#define RED_DEL_ESP32 1

#if RED_DEL_ESP32
  // Nombre y clave que trae WLED de fábrica. Si los cambias en WLED (Config -> WiFi Setup),
  // cámbialos también aquí. La IP del ESP32 en su propia red es siempre esta.
  const char WIFI_NOMBRE[] = "WLED-AP";
  const char WIFI_CLAVE[]  = "wled1234";
  IPAddress  IP_WLED(4, 3, 2, 1);
#else
  #if __has_include("arduino_secrets.h")
    #include "arduino_secrets.h"
  #else
    #warning "Falta arduino_secrets.h: copia arduino_secrets_ejemplo.h y pon tu WiFi"
    #include "arduino_secrets_ejemplo.h"
  #endif
  const char WIFI_NOMBRE[] = SECRET_SSID;
  const char WIFI_CLAVE[]  = SECRET_PASS;
  IPAddress  IP_WLED(192, 168, 1, 51);     // la ves en la app de WLED; fíjala en el router
#endif

// ---------------- Ajustes de música (igual que la v4) ----------------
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

// ---------------- Ajustes de luz ----------------
const bool     USAR_LUCES       = true;
const uint16_t PUERTO_WLED      = 21324;  // puerto UDP realtime de WLED (el de serie)
const uint8_t  TIMEOUT_WLED     = 2;      // s sin datos hasta que WLED vuelve a su efecto
const uint16_t NUM_LEDS         = 60;     // LEDs de la tira. Igual que en WLED. Máx. 490
const uint8_t  FPS              = 30;     // fotogramas por segundo
const uint8_t  BRILLO_MAX       = 255;    // 0..255 (el brillo general y el límite de mA los pone WLED)
const uint8_t  BRILLO_FONDO     = 70;     // brillo del color de fondo con la planta activa
const uint8_t  BRILLO_REPOSO    = 12;     // brillo de fondo cuando no hay señal del 555
const uint8_t  OLEAJE           = 45;     // cuánto varía el brillo del oleaje
const uint8_t  VEL_ONDA         = 3;      // LEDs que avanza una onda por fotograma
const uint8_t  ANCHO_ONDA       = 8;      // ancho de la onda en LEDs: 4, 8 o 16
const uint8_t  CAIDA_ONDA       = 245;    // 0..255: cuánto dura la onda (mayor = más larga)
const uint8_t  ONDA_NUEVA       = 255;    // intensidad de la onda en nota nueva
const uint8_t  ONDA_REPETIDA    = 120;    // intensidad de la onda al repetir la misma nota
const uint8_t  SATURACION_ONDA  = 170;    // <255 = la onda tira un poco a blanco

const uint16_t MS_CONECTAR_WIFI = 15000;  // máximo que espera a la WiFi en cada intento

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

// =====================================================================
//                               LUCES
// =====================================================================
WiFiUDP udp;
uint8_t trama[2 + NUM_LEDS * 3];          // paquete DRGB de WLED: [2, timeout, R,G,B, R,G,B...]
bool wifiOk = false;
unsigned long ultimoFotograma = 0, ultimoIntentoWifi = 0, ultimaRevisionWifi = 0;
uint16_t fotogramas = 0, fallosEnvio = 0;

// Seno de 64 pasos (0..255)
const uint8_t SENO[64] PROGMEM = {
  128,140,152,165,176,188,198,208,218,226,234,240,245,250,253,254,
  255,254,253,250,245,240,234,226,218,208,198,188,176,165,152,140,
  128,115,103,90,79,67,57,47,37,29,21,15,10,5,2,1,
  0,1,2,5,10,15,21,29,37,47,57,67,79,90,103,115};
uint8_t seno8(uint8_t x) { return pgm_read_byte(&SENO[x >> 2]); }

// Matiz 0..255 (rueda de color), saturación y valor 0..255 -> RGB
void hsv(uint8_t h, uint8_t s, uint8_t v, uint8_t &r, uint8_t &g, uint8_t &b) {
  uint8_t zona = h / 43;
  uint8_t resto = (uint8_t)((h - zona * 43) * 6);
  uint8_t p = ((uint16_t)v * (uint16_t)(255 - s)) >> 8;
  uint8_t q = ((uint16_t)v * (uint16_t)(255 - (((uint16_t)s * resto) >> 8))) >> 8;
  uint8_t t = ((uint16_t)v * (uint16_t)(255 - (((uint16_t)s * (uint16_t)(255 - resto)) >> 8))) >> 8;
  switch (zona) {
    case 0:  r = v; g = t; b = p; break;
    case 1:  r = q; g = v; b = p; break;
    case 2:  r = p; g = v; b = t; break;
    case 3:  r = p; g = q; b = v; break;
    case 4:  r = t; g = p; b = v; break;
    default: r = v; g = p; b = q; break;
  }
}

// Estado que la música comunica a las luces
uint16_t matizFx = 0;          // matiz actual en 8.8 (se desliza hacia el objetivo)
uint8_t  matizObjetivo = 0;
uint8_t  fondo = BRILLO_REPOSO;  // brillo de fondo actual (se acerca al objetivo)
uint8_t  fondoObjetivo = BRILLO_REPOSO;
uint16_t faseOleaje = 0;       // 8.8
float    agitacion = 0;        // cuánto cambia la frecuencia (semitonos por paso, suavizado)

const uint8_t N_ONDAS = 4;
struct Onda { uint16_t radio; uint8_t intensidad; uint8_t matiz; };   // radio en 1/16 de LED
Onda ondas[N_ONDAS];

uint8_t matizDeNota(float midiExacto) {       // Do = 0 (rojo) ... cada semitono 1/12 de la rueda
  float s = fmod(midiExacto, 12.0);
  if (s < 0) s += 12.0;
  return (uint8_t)(s * 256.0 / 12.0);
}

// Llamadas desde la parte musical
void luzAltura(float midiExacto, float cambio) {
  matizObjetivo = matizDeNota(midiExacto);
  agitacion += 0.3 * (fabs(cambio) - agitacion);
  fondoObjetivo = BRILLO_FONDO;
}
void luzAtaque(uint8_t nota, bool nueva) {
  uint8_t elegida = 0;                         // ocupa la onda más débil
  for (uint8_t i = 1; i < N_ONDAS; i++) if (ondas[i].intensidad < ondas[elegida].intensidad) elegida = i;
  ondas[elegida].radio = 0;
  ondas[elegida].intensidad = nueva ? ONDA_NUEVA : ONDA_REPETIDA;
  ondas[elegida].matiz = matizDeNota(nota);
}
void luzSinSenal() { fondoObjetivo = BRILLO_REPOSO; agitacion = 0; }

void conectarWifi() {
  ultimoIntentoWifi = millis();
  if (WiFi.status() == WL_NO_MODULE) {
    Serial.println(F("# luces: no se encuentra el módulo WiFi de la placa"));
    return;
  }
  Serial.print(F("# luces: conectando a la WiFi ")); Serial.println(WIFI_NOMBRE);
  WiFi.setTimeout(MS_CONECTAR_WIFI);
  WiFi.begin(WIFI_NOMBRE, WIFI_CLAVE);            // tarda unos segundos (la nota sigue sonando)
  wifiOk = (WiFi.status() == WL_CONNECTED);
  if (wifiOk) {
    udp.begin(PUERTO_WLED);   // sin esto, el firmware 1.3.0 del módulo NINA rechaza todos los envíos
    Serial.print(F("# luces: conectada, IP de la UNO ")); Serial.print(WiFi.localIP());
    Serial.print(F(" -> WLED en ")); Serial.println(IP_WLED);
  } else {
    Serial.println(F("# luces: no conecta (reviso cada 30 s). La música sigue igual."));
  }
}

void dibujarYEnviar() {
  // Movimiento de fondo, color y ondas
  int16_t dif = (int16_t)(((uint16_t)matizObjetivo << 8) - matizFx);   // camino corto en la rueda
  matizFx += dif / 6;
  if (fondo < fondoObjetivo) fondo++;
  else if (fondo > fondoObjetivo) fondo--;
  faseOleaje += 120 + (uint16_t)constrain(agitacion * 1500.0, 0.0, 1500.0);

  uint8_t matiz = matizFx >> 8;
  uint8_t fase = faseOleaje >> 8;
  const uint16_t ANCHO = (uint16_t)ANCHO_ONDA * 16;
  const uint16_t centro = NUM_LEDS / 2;

  trama[0] = 2;                     // protocolo DRGB
  trama[1] = TIMEOUT_WLED;
  uint8_t *p = trama + 2;
  for (uint16_t i = 0; i < NUM_LEDS; i++) {
    // Fondo: color de la nota con un oleaje que recorre la tira
    uint8_t ola = ((uint16_t)OLEAJE * seno8((uint8_t)(i * 6) - fase)) >> 8;
    uint8_t v = ((uint16_t)fondo * (uint16_t)(255 - OLEAJE + ola)) >> 8;
    uint8_t r, g, b;
    hsv(matiz, 255, v, r, g, b);
    uint16_t R = r, G = g, B = b;

    // Ondas que salen del centro
    uint16_t dist = (i >= centro ? i - centro : centro - i) * 16;
    for (uint8_t k = 0; k < N_ONDAS; k++) {
      if (ondas[k].intensidad < 3) continue;
      uint16_t d = dist > ondas[k].radio ? dist - ondas[k].radio : ondas[k].radio - dist;
      if (d >= ANCHO) continue;
      uint8_t vo = ((uint16_t)ondas[k].intensidad * (ANCHO - d)) / ANCHO;   // ANCHO potencia de 2 = rápido
      hsv(ondas[k].matiz, SATURACION_ONDA, vo, r, g, b);
      R += r; G += g; B += b;
    }
    *p++ = ((uint16_t)min(R, (uint16_t)255) * BRILLO_MAX) >> 8;
    *p++ = ((uint16_t)min(G, (uint16_t)255) * BRILLO_MAX) >> 8;
    *p++ = ((uint16_t)min(B, (uint16_t)255) * BRILLO_MAX) >> 8;
  }

  // Avanzan y se apagan las ondas
  for (uint8_t k = 0; k < N_ONDAS; k++) {
    if (ondas[k].intensidad == 0) continue;
    ondas[k].radio += (uint16_t)VEL_ONDA * 16;
    ondas[k].intensidad = ((uint16_t)ondas[k].intensidad * CAIDA_ONDA) >> 8;
    if (ondas[k].radio > (centro + ANCHO_ONDA) * 16) ondas[k].intensidad = 0;
  }

  if (udp.beginPacket(IP_WLED, PUERTO_WLED) && udp.write(trama, sizeof(trama)) == sizeof(trama) && udp.endPacket()) {
    fotogramas++;
  } else {
    fallosEnvio++;
  }
}

void actualizarLuces(unsigned long ahora) {
  if (!USAR_LUCES) return;
  if (ahora - ultimaRevisionWifi > 5000) {        // ¿se ha caído la WiFi?
    ultimaRevisionWifi = ahora;
    wifiOk = (WiFi.status() == WL_CONNECTED);
  }
  if (!wifiOk) {
    if (ahora - ultimoIntentoWifi > 30000) conectarWifi();
    return;
  }
  if (ahora - ultimoFotograma < 1000 / FPS) return;
  ultimoFotograma = ahora;
  dibujarYEnviar();
}

// =====================================================================
//                         MÚSICA (como la v4)
// =====================================================================
float periodoSuave = 0, midiAnterior = -1;
int8_t octavas = OCTAVAS_FIJAS;
uint8_t notaActual = 0;                  // 0 = ninguna sonando
unsigned long ultimoPaso = 0, ultimoAtaque = 0, ultimoAviso = 0, ultimoInfo = 0;

void pasoMusical(unsigned long ahora) {
  noInterrupts();
  unsigned long suma = sumaPeriodos; uint16_t n = nPulsos;
  if (n > 0) { sumaPeriodos = 0; nPulsos = 0; }
  interrupts();

  if (n == 0) {
    if (ahora - ultimoAviso > 2000) {
      Serial.println(F("# sin pulsos del 555: revisa electrodos y el pin 3 -> D2"));
      ultimoAviso = ahora;
      if (notaActual) { notaOff(notaActual); notaActual = 0; }
      luzSinSenal();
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

  // Las luces siguen la altura exacta (con bend) o la nota de piano (sin bend)
  luzAltura(USAR_PITCH_BEND ? midiExacto : nueva, midiAnterior < 0 ? 0 : midiExacto - midiAnterior);
  midiAnterior = midiExacto;

  uint8_t tocada = 0;
  if (USAR_PITCH_BEND) pitchBend(midiExacto - nueva);   // afina a la frecuencia exacta
  if (nueva != notaActual || (REPETIR_MS && ahora - ultimoAtaque >= REPETIR_MS)) {
    bool esNueva = (nueva != notaActual);
    if (notaActual) notaOff(notaActual);
    notaOn(nueva);
    luzAtaque(nueva, esNueva);
    notaActual = nueva; tocada = nueva; ultimoAtaque = ahora;
  }

  Serial.print(periodo, 1);      Serial.print(',');
  Serial.print(periodoSuave, 1); Serial.print(',');
  Serial.print(midiExacto - 60.0, 2); Serial.print(',');
  Serial.println(tocada);

  if (ahora - ultimoInfo > 5000) {               // resumen legible cada 5 s
    Serial.print(F("# planta ")); Serial.print(fPlanta, 2); Serial.print(F(" Hz x"));
    Serial.print(1L << octavas); Serial.print(F(" = ")); Serial.print(fOida, 1);
    Serial.print(F(" Hz = ")); imprimirNota(notaActual);
    float cents = (midiExacto - notaActual) * 100.0;
    Serial.print(cents >= 0 ? F(" +") : F(" ")); Serial.print(cents, 0); Serial.println(F(" cents"));
    if (USAR_LUCES) {
      Serial.print(F("# luces: "));
      if (wifiOk) {
        Serial.print(fotogramas * 1000UL / (ahora - ultimoInfo)); Serial.print(F(" fps a "));
        Serial.print(IP_WLED);
        if (fallosEnvio) { Serial.print(F(", envíos fallidos: ")); Serial.print(fallosEnvio); }
        Serial.println();
      } else {
        Serial.println(F("sin WiFi"));
      }
      fotogramas = 0; fallosEnvio = 0;
    }
    ultimoInfo = ahora;
  }
}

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
  Serial.println(F("# v5: la nota es la frecuencia real de la planta x 2^octavas, con tira LED"));
  if (USAR_LUCES) conectarWifi();
  Serial.println(F("periodo_us,periodo_suave_us,semitonos_desde_Do4,nota"));
}

void loop() {
  while (Serial.available()) Serial.read();    // sin comandos en esta versión

  unsigned long ahora = millis();
  actualizarLuces(ahora);
  if (ahora - ultimoPaso >= PASO_MS) pasoMusical(ahora);
}
