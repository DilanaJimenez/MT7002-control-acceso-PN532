# Sistema domótico de control de acceso – Laboratorio F3

Proyecto final MT7002 Sensores y Actuadores, Instituto Tecnológico de Costa Rica, II Semestre 2026.
Integrantes: Fátima Cárdenas Obando, Aarón Granados Fonseca, Dilana Jiménez Solano

Versión final. El PN532 **emula una etiqueta NFC** con un enlace que cambia en cada uso. El celular la lee, abre la página web, la persona inicia sesión con su correo del TEC y, si está autorizada, se abre la puerta. Cada intento queda registrado en Firebase con nombre, fecha y hora. Funciona con iPhone y Android sin instalar ninguna aplicación.

## Funcionamiento

1. El PN532 emula la URL `https://acceso-f3-tec.web.app/abrir?p=F3&n=CODIGO`.
2. Al leerse, el ESP32 publica el código en Firestore. Sirve una sola vez y vence en 120 s.
3. La persona inicia sesión y toca **Abrir puerta**:
   - **Autorizada:** acceso `pendiente` → solenoide 3 s, LED verde y doble pitido → `abierto`.
   - **No autorizada:** acceso `denegado` → la puerta no se abre, LED rojo y buzzer intermitentes, alerta en el celular → `alertado`.
4. **MQ135:** si pasa el umbral, LED rojo 3 s encendido / 3 s apagado y zumbido de 1,5 s en cada ciclo, mientras el aire siga malo. El estado se guarda en Firestore.

Las cuentas nuevas quedan **sin autorización** hasta que un administrador las autoriza desde la página.

## Archivos

| Carpeta | Contenido |
|---|---|
| `Control_f3_final/` | Firmware del ESP32 |
| `web/` | Página web (Firebase Hosting) y reglas de Firestore. Instalación en `web/README.md` |
| `esquematico_acceso_f3.png` | Esquemático del circuito |

## Conexiones (ESP32 DevKit V1)

| ESP32 | Conexión |
|---|---|
| GPIO21 | PN532 TXD (modo UART, interruptores en 0 0) |
| GPIO22 | PN532 RXD |
| GPIO23 | R3 1k → Q2 2N2222 → Q1 → IRF540N → solenoide 12 V, diodo 1N4007 (cátodo a +12 V) |
| GPIO25 | R5 1k → base Q3 2N2222 (buzzer 12 V), R6 10k base → GND |
| GPIO32 | 100 Ω → LED verde |
| GPIO33 | 220 Ω → LED rojo |
| GPIO34 | MQ135 AO por divisor 10k/20k (ADC1) |
| 3V3 | PN532 VCC |
| GND | GND común, incluye el − de la fuente de 12 V |

> **Importante:** el ESP32 se alimenta por USB o con 5 V. Nunca conectar los 12 V a VIN ni a 3V3: el regulador de la placa se sobrecalienta y se daña.

## Software

- Arduino IDE con el núcleo ESP32
- Librerías: Elechouse PN532 (`PN532`, `PN532_HSU`, `NDEF`) y ArduinoJson 7
- Firebase (plan gratuito): Authentication, Firestore y Hosting

En el `.ino` se configuran el WiFi (2,4 GHz), la API key, el ID del proyecto y la cuenta del ESP32 (rol `dispositivo`).
**No subir la clave del WiFi ni la contraseña de la cuenta del ESP32.**

## Comandos del monitor serie (115200 baud)

| Comando | Acción |
|---|---|
| `h` / `s` | Menú / estado del sistema |
| `n` | Código nuevo en la etiqueta |
| `a` / `x` | Abrir el solenoide 1 s / 5 s |
| `c` | Prueba de ciclos: 10 × (3 s abierto, 5 s cerrado), `q` la detiene |
| `b` / `d` | Probar el buzzer / la alerta de acceso denegado |
| `m` / `v` | Una lectura del MQ135 / lecturas cada 2 s |
| `k` | Calibrar en aire limpio (10 s) y sugerir umbral |
| `u700` | Cambiar el umbral a 700 mV (se pierde al reiniciar) |
| `f` | Prueba de falsos positivos: 900 lecturas (30 min) con resumen |

## Resultados del MQ135

| Prueba | Resultado |
|---|---|
| Aire limpio (n = 24) | 536,6 ± 14,8 mV (k = 2) |
| Alcohol a 30 cm | sin cambio significativo |
| Alcohol a 10 cm / 1 cm | picos de 825 / 967 mV |
| Humo (3 pruebas) | picos de 783, 787 y 855 mV: 3 de 3 detectadas |
| Falsos positivos (900 lecturas, 30 min) | 0, máximo 433 mV (tasa < 0,33 %, 95 %) |

Umbral `700 mV` con histéresis de `75 mV`. La línea base bajó de ~900 a ~430 mV durante los primeros días (quemado inicial del sensor); conviene recalibrar con `k` después de 24–48 h encendido.

## Ante un corte de luz

- La cerradura es *fail-secure*: sin energía el pestillo queda trabado.
- Al volver la luz, el ESP32 arranca con el solenoide apagado, se reconecta en 10–20 s y genera un código nuevo.
- Las órdenes de apertura con más de 30 s de antigüedad no abren la puerta: se marcan como `error`.
- Los registros no se pierden porque se guardan en Firebase.

## Problemas resueltos

- `PN532_HSU::begin()` reinicia Serial2 a los pines 16/17: se sobreescribe para usar 21/22.
- En HSU la verificación del PN532 se hace con `getFirmwareVersion()`.
- La librería NDEF redefine `NULL`: se usa `nullptr` en `xTaskCreatePinnedToCore()`.
- El MQ135 se lee en GPIO34 porque el ADC2 no funciona con el WiFi encendido.
- Safari no recibía bien los cambios en tiempo real: la página consulta el estado del acceso cada 1 s.

## Limitaciones

- Necesita WiFi de 2,4 GHz e internet para abrir la puerta.
- El ESP32 usa HTTPS sin verificar el certificado del servidor (`setInsecure()`).
- El MQ135 da una lectura relativa (mV contra un umbral calibrado), no en ppm.
- Si falla solo la fuente de 12 V, el acceso se registra como `abierto` aunque el solenoide no se mueva.
