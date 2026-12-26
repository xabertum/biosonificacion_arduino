# Biosonificación con Arduino

Convierte las variaciones eléctricas de una planta en notas MIDI que suenan en Ableton Live.

## Cadena de señal

```
Hojas (electrodos TENS) → NE555 astable → D2 Arduino UNO WiFi Rev2
→ MIDI DIN (D1/Serial1, 31250 baudios) → Alesis Control HUB (USB) → Ableton Live 12
```

## Hardware

| Bloque | Componentes |
|---|---|
| Sensor | NE555, 2× 100 kΩ, 4,7 nF (472), opcional 10 nF en patilla 5, 47 µF + 0,1 µF de desacoplo, electrodos TENS |
| MIDI | DIN-5 hembra, 2× 220 Ω, cable MIDI macho-macho, Alesis Control HUB |
| Luces (fase 2) | ESP32 DevKit (38 pines, USB-C) con WLED, tira WS2812 5 V de 1 m (60 LEDs), 1000 µF, 330 Ω, power bank |

### Conexiones del 555 (muesca a la izquierda)

| Patilla | Conexión |
|---|---|
| 1 | GND |
| 2 | Puente a 6 + condensador 4,7 nF a GND |
| 3 | Arduino D2 |
| 4 | +5 V |
| 5 | Libre (o 10 nF a GND, recomendado) |
| 6 | Patilla 2 y electrodo A |
| 7 | 100 kΩ a +5 V; otra 100 kΩ hacia el electrodo B |
| 8 | +5 V |

### Conector MIDI (DIN-5 hembra)

| Pin DIN | Conexión |
|---|---|
| 2 (central) | GND |
| 4 | 220 Ω → +5 V |
| 5 | 220 Ω → D1 (TX, `Serial1`) |
| 1, 3 | Libres |

Si no llega MIDI, intercambia los cables de los pines 4 y 5.

## Software

1. Arduino IDE → Gestor de placas → instala **Arduino megaAVR Boards** → elige *Arduino UNO WiFi Rev2*.
2. Abre `biosonificacion_v1/biosonificacion_v1.ino` y cárgalo. No necesita librerías.
3. Al arrancar suena una escala de prueba por MIDI.
4. Monitor/Serial Plotter a 115200 para ver el periodo del 555, su media y el valor `z`.

Ajustes principales en el sketch: `UMBRAL_Z` (sensibilidad), `MS_ENTRE_NOTAS` (densidad), `NOTA_BASE` y `ESCALA`.

## Ableton Live 12

1. Conecta la Alesis Control HUB al portátil por USB y el cable MIDI del Arduino a su **MIDI IN**.
2. Ableton → *Settings* → *Link, Tempo & MIDI*: en la entrada de la Control HUB activa **Track** (y *Remote* desactivado).
3. Crea una pista MIDI con un instrumento (p. ej. *Drift* o un pad de *Wavetable*; mucha reverb queda bien).
4. En la pista: *MIDI From* → Control HUB, canal 1; *Monitor* → **In** (o arma la pista).
5. Al reiniciar el Arduino deberías oír la escala de prueba y ver parpadear el indicador MIDI de Ableton.

## Fases

- [x] v1: sensor 555 → notas MIDI
- Monitor en tiempo real: abre `web/monitor.html` en Chrome o Edge y pulsa "Conectar Arduino"
- Guía de montaje interactiva: `docs/guia-montaje.html` (ábrela en el navegador)
- `biosonificacion_v2`: el tono sigue a la frecuencia del 555 (más frecuencia = nota más aguda)
- `biosonificacion_v3`: como la v2 pero con rango fijo de frecuencias (F_MIN = Do3, F_MAX = Do5)
- `biosonificacion_v4`: la nota es la frecuencia real de la planta × 2^octavas (octavas automáticas entre Do4 y Do5), afinada con pitch bend. En Ableton, Pitch Bend Range del instrumento = 2 semitonos.
- `biosonificacion_v5`: la v4 + tira LED por WiFi (ver abajo)
- `biosonificacion_v6`: las notas de la v1 (cambios bruscos de la planta, umbral ajustable) + tira LED. Cada nota lanza una onda con su color; cuanto más fuerte es el cambio, más brillante. Se configura igual que la v5
- `biosonificacion_v7`: la música de la v2 (el tono sigue a la frecuencia dentro de un rango que se adapta solo) + las luces de la v6. Se configura igual que la v5
- [ ] Ajuste fino con la planta real
- [x] Fase 2: luces WLED sincronizadas (UDP desde la UNO WiFi Rev2) — `biosonificacion_v5`

## Fase 2: tira LED (v5)

La UNO WiFi Rev2 dibuja la animación y la manda por WiFi al ESP32 con WLED (protocolo UDP realtime *DRGB*, puerto 21324). Las dos placas se hablan directamente, por la red que crea el propio ESP32: no hace falta router. La música es la misma que en la v4.

| Qué ves | Qué significa |
|---|---|
| Color de toda la tira | La nota que suena: cada una de las 12 notas tiene su color (Do rojo, Re amarillo, Mi verde, Sol cian, La azul, Si rosa…). Con el pitch bend el color se desliza igual que el sonido |
| Onda que sale del centro | Ataque de nota: fuerte si es una nota nueva, suave si repite |
| Oleaje que recorre la tira | Más rápido cuanto más cambia la frecuencia de la planta |
| Tira casi apagada | El 555 no da pulsos (planta desconectada) |

Si la UNO deja de mandar datos, WLED vuelve a su efecto normal a los 2 s. Si la UNO no encuentra al ESP32, la música sigue igual (reintenta cada 30 s; en cada intento la nota se queda quieta unos segundos).

### Montaje de la tira

| Desde | Hasta |
|---|---|
| Power bank +5 V (salida USB-A) | +5 V de la tira. El ESP32 se alimenta por su USB-C |
| Power bank GND | GND de la tira y GND del ESP32 (masa común) |
| Pin 18 del ESP32 (fila derecha con la antena arriba, 11.º desde abajo; el mismo que en WLED → *LED Preferences*) | 330 Ω (naranja, naranja, marrón; vale 220 Ω) → DIN de la tira (lado de la flecha) |
| Condensador 1000 µF | Entre +5 V y GND al principio de la tira (patilla − a GND) |

Mide la polaridad antes de conectar la tira: al revés se pueden quemar los LEDs. Si la alimentas desde el portátil a través del pin 5V del ESP32, baja el limitador de WLED a 400 mA.

### WLED (en el ESP32)

1. Deja WLED sin ninguna WiFi configurada: así crea siempre su propia red, **WLED-AP** (clave de fábrica `wled1234`). Para abrir WLED, conecta el móvil a esa red y entra en `http://4.3.2.1`. Si cambias el nombre o la clave, cámbialos también en el sketch.
2. *Config → LED Preferences*: número de LEDs de la tira, pin de datos (18) y limitador de corriente a 1500 mA.
3. *Config → Sync Interfaces → Realtime*: activa **Receive UDP realtime** (puerto 21324, el de serie).
4. El brillo general se ajusta con el control de brillo de WLED.

### Arduino

1. *Gestor de librerías* → instala **WiFiNINA**.
2. En el sketch pon en `NUM_LEDS` los LEDs de la tira (igual que en WLED).
3. Solo si prefieres ir por la WiFi de casa: `RED_DEL_ESP32 0`, copia `arduino_secrets_ejemplo.h` como `arduino_secrets.h` con tu WiFi (no se sube al repositorio), conecta WLED a esa misma red y pon su IP en `IP_WLED`. El router no debe aislar los equipos entre sí.
4. Carga el sketch. En el monitor serie verás cada 5 s una línea `# luces: 30 fps a 4.3.2.1`.

Ajustes de luz en el sketch: `BRILLO_FONDO`, `OLEAJE`, `VEL_ONDA`, `ANCHO_ONDA`, `CAIDA_ONDA`, `FPS`.
