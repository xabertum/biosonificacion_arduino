/*
  Biosonificación v6 — la música de la v1 + las luces de la v5
  ------------------------------------------------------------
  MÚSICA (igual que la v1): se mide el periodo del 555, se compara con la media
  del último segundo y cada cambio brusco toca una nota de la escala pentatónica.
  Cuanto mayor es el cambio (|z|), más fuerte y más corta es la nota. El umbral
  se ajusta en vivo con "U2.5" por USB (o desde web/monitor.html) y se guarda en
  la EEPROM: se conserva el que ya tuvieras puesto con la v1.

  LUCES (animación de la v5, movida por las notas de la v1): la UNO WiFi Rev2
  dibuja la tira y la manda por WiFi (UDP) al ESP32 con WLED.

    ONDAS    = cada nota lanza una onda desde el centro de la tira hacia los
               extremos, con el color de esa nota. Nota fuerte = onda más
               brillante, más ancha y más blanca.
    FONDO    = tras la onda, la tira entera se va tiñendo con el color de la
               última nota (Do rojo, Re amarillo, Mi verde, Sol azul, La violeta).
    OLEAJE   = un brillo que recorre la tira. Con la planta agitada (|z| alto,
               aunque no llegue a tocar nota) hay más brillo y va más rápido.
    REPOSO   = si el 555 deja de dar pulsos, la tira baja casi a oscuras.

  Si la UNO deja de mandar datos, WLED vuelve solo a su efecto normal en
  TIMEOUT_WLED segundos. Si no hay WiFi, la música sigue funcionando.

  Necesita:
    - Librería WiFiNINA (Gestor de librerías del IDE).
    - En WLED: Config -> Sync Interfaces -> Realtime -> "Receive UDP realtime"
      activado (puerto 21324, el de serie) y el número de LEDs correcto.
    - El ESP32 con su propia red WLED-AP encendida (así viene de fábrica si no le pones
      ninguna WiFi). La UNO se conecta a ella, sin router. Para ir por la WiFi de casa,
      mira RED_DEL_ESP32 más abajo.

  Conexiones de la UNO: las mismas que la v1 (555 pin 3 -> D2, MIDI por D1/TX).
  Monitor serie (115200): periodo_us,media_us,z,nota  (lo lee web/monitor.html)
*/

#include <Arduino.h>
#include <EEPROM.h>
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

// ---------------- Ajustes de música (igual que la v1) ----------------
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
const uint16_t MS_SIN_PULSOS    = 2000;   // sin pulsos durante este tiempo = planta desconectada

// Escala pentatónica mayor (intervalos en semitonos): siempre suena "bien"
const int8_t ESCALA[] = {0, 2, 4, 7, 9};
const uint8_t LARGO_ESCALA = sizeof(ESCALA) / sizeof(ESCALA[0]);

// ---------------- Ajustes de luz ----------------
const bool     USAR_LUCES       = true;
const uint16_t PUERTO_WLED      = 21324;  // puerto UDP realtime de WLED (el de serie)
const uint8_t  TIMEOUT_WLED     = 2;      // s sin datos hasta que WLED vuelve a su efecto
const uint16_t NUM_LEDS         = 60;     // LEDs de la tira. Igual que en WLED. Máx. 490
const uint8_t  FPS              = 30;     // fotogramas por segundo
const uint8_t  BRILLO_FONDO     = 40;     // brillo del fondo con la planta tranquila
const uint8_t  BRILLO_AGITADA   = 110;    // brillo del fondo con la planta muy agitada
const uint8_t  BRILLO_REPOSO    = 12;     // brillo del fondo cuando no hay señal del 555
const float    Z_AGITADA        = 3.0;    // |z| medio al que se llega a BRILLO_AGITADA
const uint8_t  OLEAJE           = 60;     // cuánto varía el brillo del oleaje
const uint8_t  TENIDO           = 24;     // lo que tarda el fondo en teñirse, en fotogramas (mayor = más lento)
const uint8_t  VEL_ONDA         = 2;      // LEDs que avanza una onda por fotograma
const uint8_t  ANCHO_MIN        = 5;      // ancho en LEDs de la onda de una nota suave
const uint8_t  ANCHO_MAX        = 12;     // ... y de una nota fuerte
const uint8_t  CAIDA_ONDA       = 245;    // 0..255: cuánto dura la onda (mayor = más larga)

const uint16_t MS_CONECTAR_WIFI = 15000;  // máximo que espera a la WiFi (mientras, no hay notas)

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

void apagarTodasLasNotas() {
  for (uint8_t i = 0; i < N_VOCES; i++) {
    if (voces[i].activa) { notaOff(voces[i].nota); voces[i].activa = false; }
  }
}

uint8_t notaDeGrado(int grado) {
  // grado 0 = NOTA_BASE; positivo sube por la escala, negativo baja
  int octava = (grado >= 0) ? grado / LARGO_ESCALA : -((-grado + LARGO_ESCALA - 1) / LARGO_ESCALA);
  int idx = grado - octava * LARGO_ESCALA;
  int nota = NOTA_BASE + octava * 12 + ESCALA[idx];
  return (uint8_t)constrain(nota, 0, 127);
}

// =====================================================================
//                               LUCES
// =====================================================================
WiFiUDP udp;
uint8_t trama[2 + NUM_LEDS * 3];          // paquete DRGB de WLED: [2, timeout, R,G,B, R,G,B...]
bool wifiOk = false;
unsigned long ultimoFotograma = 0, ultimoIntentoWifi = 0, ultimaRevisionWifi = 0, ultimoInfo = 0;
unsigned long esperaWifi = 30000;         // entre reintentos; se dobla cada vez, hasta 5 min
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
uint16_t matizFx = 0;            // matiz del fondo en 8.8 (se desliza hacia el objetivo)
uint8_t  matizObjetivo = 0;
uint8_t  fondo = BRILLO_REPOSO;  // brillo de fondo actual (se acerca al objetivo)
uint8_t  fondoObjetivo = BRILLO_REPOSO;
uint16_t faseOleaje = 0;         // 8.8
float    agitacion = 0;          // |z| suavizado: cuánto se mueve la planta ahora mismo

// Hasta 6 ondas a la vez (la v1 puede tocar una nota cada 90 ms)
const uint8_t N_ONDAS = 6;
struct Onda { uint16_t radio; uint16_t ancho; uint8_t intensidad; uint8_t r, g, b; };   // radio y ancho en 1/16 de LED
Onda ondas[N_ONDAS];

uint8_t matizDeNota(uint8_t nota) {            // Do = 0 (rojo) ... cada semitono 1/12 de la rueda
  return (uint8_t)((uint16_t)(nota % 12) * 256 / 12);
}

// Llamadas desde la parte musical
void luzNota(uint8_t nota, uint8_t vel) {      // vel 40..120, como la nota MIDI
  uint8_t elegida = 0;                         // ocupa la onda más débil
  for (uint8_t i = 1; i < N_ONDAS; i++) if (ondas[i].intensidad < ondas[elegida].intensidad) elegida = i;
  Onda &o = ondas[elegida];
  uint8_t fuerza = constrain(vel, 40, 120) - 40;                      // 0..80
  o.radio = 0;
  o.ancho = ((uint16_t)ANCHO_MIN * 80 + (uint16_t)(ANCHO_MAX - ANCHO_MIN) * fuerza) / 5;   // en 1/16
  o.intensidad = 130 + (uint16_t)fuerza * 125 / 80;                   // 130..255
  hsv(matizDeNota(nota), 255 - fuerza, 255, o.r, o.g, o.b);           // fuerte = tira a blanco
  matizObjetivo = matizDeNota(nota);
}
void luzMovimiento(float z) {                  // en cada muestra, suene nota o no
  agitacion += 0.08 * (fabs(z) - agitacion);
  float a = constrain(agitacion / Z_AGITADA, 0.0f, 1.0f);
  fondoObjetivo = BRILLO_FONDO + (uint8_t)(a * (BRILLO_AGITADA - BRILLO_FONDO));
}
void luzSinSenal() { fondoObjetivo = BRILLO_REPOSO; agitacion = 0; }

void conectarWifi() {
  if (WiFi.status() == WL_NO_MODULE) {
    Serial.println(F("# luces: no se encuentra el módulo WiFi de la placa"));
  } else {
    Serial.print(F("# luces: conectando a la WiFi ")); Serial.println(WIFI_NOMBRE);
    apagarTodasLasNotas();                        // WiFi.begin bloquea: que no se quede ninguna colgada
    WiFi.setTimeout(MS_CONECTAR_WIFI);
    WiFi.begin(WIFI_NOMBRE, WIFI_CLAVE);
    wifiOk = (WiFi.status() == WL_CONNECTED);
  }
  if (wifiOk) {
    udp.begin(PUERTO_WLED);   // sin esto, el firmware 1.3.0 del módulo NINA rechaza todos los envíos
    esperaWifi = 30000;
    Serial.print(F("# luces: conectada, IP de la UNO ")); Serial.print(WiFi.localIP());
    Serial.print(F(" -> WLED en ")); Serial.println(IP_WLED);
  } else {
    Serial.print(F("# luces: no conecta. La música sigue; lo reintento en "));
    Serial.print(esperaWifi / 1000); Serial.println(F(" s"));
  }
  ultimoIntentoWifi = millis();
}

void dibujarYEnviar() {
  // Movimiento de fondo y color
  int16_t dif = (int16_t)(((uint16_t)matizObjetivo << 8) - matizFx);   // camino corto en la rueda
  matizFx += dif / TENIDO;
  if (fondo < fondoObjetivo) fondo++;
  else if (fondo > fondoObjetivo) fondo--;
  faseOleaje += 120 + (uint16_t)constrain(agitacion * 200.0f, 0.0f, 900.0f);

  uint8_t matiz = matizFx >> 8;
  uint8_t fase = faseOleaje >> 8;
  const uint16_t centro = NUM_LEDS / 2;

  trama[0] = 2;                     // protocolo DRGB
  trama[1] = TIMEOUT_WLED;
  uint8_t *p = trama + 2;
  for (uint16_t i = 0; i < NUM_LEDS; i++) {
    // Fondo: color de la última nota con un oleaje que recorre la tira
    uint8_t ola = ((uint16_t)OLEAJE * seno8((uint8_t)(i * 6) - fase)) >> 8;
    uint8_t v = ((uint16_t)fondo * (uint16_t)(255 - OLEAJE + ola)) >> 8;
    uint8_t r, g, b;
    hsv(matiz, 255, v, r, g, b);
    uint16_t R = r, G = g, B = b;

    // Ondas que salen del centro
    uint16_t dist = (i >= centro ? i - centro : centro - i) * 16;
    for (uint8_t k = 0; k < N_ONDAS; k++) {
      const Onda &o = ondas[k];
      if (o.intensidad < 3) continue;
      uint16_t d = dist > o.radio ? dist - o.radio : o.radio - dist;
      if (d >= o.ancho) continue;
      uint8_t vo = ((uint16_t)o.intensidad * (o.ancho - d)) / o.ancho;   // máx. 255 * 192: cabe en 16 bits
      R += ((uint16_t)o.r * vo) >> 8;
      G += ((uint16_t)o.g * vo) >> 8;
      B += ((uint16_t)o.b * vo) >> 8;
    }
    *p++ = R > 255 ? 255 : R;
    *p++ = G > 255 ? 255 : G;
    *p++ = B > 255 ? 255 : B;
  }

  // Avanzan y se apagan las ondas
  for (uint8_t k = 0; k < N_ONDAS; k++) {
    if (ondas[k].intensidad == 0) continue;
    ondas[k].radio += (uint16_t)VEL_ONDA * 16;
    ondas[k].intensidad = ((uint16_t)ondas[k].intensidad * CAIDA_ONDA) >> 8;
    if (ondas[k].radio > centro * 16 + ondas[k].ancho) ondas[k].intensidad = 0;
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
  if (DEPURAR && ahora - ultimoInfo > 5000) {     // resumen legible cada 5 s
    Serial.print(F("# luces: "));
    if (wifiOk) {
      Serial.print(fotogramas * 1000UL / (ahora - ultimoInfo)); Serial.print(F(" fps a ")); Serial.print(IP_WLED);
      if (fallosEnvio) { Serial.print(F(", envíos fallidos: ")); Serial.print(fallosEnvio); }
      Serial.println();
    } else {
      Serial.println(F("sin WiFi"));
    }
    fotogramas = 0; fallosEnvio = 0;
    ultimoInfo = ahora;
  }
  if (!wifiOk) {
    if (ahora - ultimoIntentoWifi > esperaWifi) {
      esperaWifi = min(esperaWifi * 2, 300000UL);
      conectarWifi();
    }
    return;
  }
  if (ahora - ultimoFotograma < 1000 / FPS) return;
  ultimoFotograma = ahora;
  dibujarYEnviar();
}

// =====================================================================
//                         MÚSICA (como la v1)
// =====================================================================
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

// Umbral ajustable por USB (115200): "U2.5" + salto de línea.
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

unsigned long ultimaMuestra = 0, ultimaNota = 0, ultimoAviso = 0;

void pasoMusical(unsigned long ahora) {
  // Copia atómica de los datos de la interrupción
  noInterrupts();
  unsigned long suma = sumaPeriodos;
  uint16_t n = nPulsos;
  if (n > 0) { sumaPeriodos = 0; nPulsos = 0; }
  interrupts();

  if (n == 0) {
    // Con la planta muy resistiva puede no haber pulso en 40 ms: solo avisa si dura
    if (ahora - ultimaMuestra > MS_SIN_PULSOS) {
      luzSinSenal();
      if (DEPURAR && ahora - ultimoAviso > 2000) {
        Serial.println(F("# sin pulsos del 555: revisa electrodos y el pin 3 -> D2"));
        ultimoAviso = ahora;
      }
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
    luzMovimiento(z);

    uint8_t notaTocada = 0;   // 0 = no ha sonado nada en esta muestra
    if (fabs(z) > umbralZ && ahora - ultimaNota > MS_ENTRE_NOTAS) {
      // Periodo más corto (frecuencia más alta) -> nota más aguda
      int grado = (int)round(-z * 1.5);
      grado = constrain(grado, -10, 10);
      uint8_t vel = (uint8_t)constrain(50.0f + fabs(z) * 12.0f, 40.0f, 120.0f);
      uint16_t dur = (uint16_t)constrain(900.0f - fabs(z) * 80.0f, 150.0f, 900.0f);
      notaTocada = notaDeGrado(grado);
      tocar(notaTocada, vel, dur);
      luzNota(notaTocada, vel);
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
  Serial.println(F("# v6: notas de la v1 (cambios de la planta) con tira LED"));
  if (USAR_LUCES) conectarWifi();
  if (DEPURAR) {
    avisarUmbral();
    Serial.println(F("periodo_us,media_us,z,nota"));
  }
}

void loop() {
  apagarNotasTerminadas();
  leerComandos();
  actualizarLuces(millis());

  unsigned long ahora = millis();
  if (ahora - ultimaMuestra >= MS_POR_MUESTRA) pasoMusical(ahora);
}
