# Sistema domótico de control de acceso – Laboratorio F3

Proyecto final MT7002 Sensores y Actuadores, Instituto Tecnológico de Costa Rica, II Semestre 2026.
Integrantes: [Fátima Cárdenas Obando, Aaron Granados Fonseca, Dilana Jiménez Solano]

Versión final. El PN532 **emula una etiqueta NFC** con un enlace que cambia en cada uso. El celular la lee, abre la página web, la persona inicia sesión con su correo del TEC y, si está autorizada, se abre la puerta. Cada intento queda registrado en Firebase con nombre, carné, fecha y hora.

## Funcionamiento

1. El PN532 emula la URL `https://acceso-f3-tec.web.app/abrir?p=F3&n=CODIGO`.
2. Al leerse, el ESP32 publica el código en Firestore. Sirve una sola vez y vence en 120 s.
3. La persona inicia sesión y toca **Abrir puerta**:
   - **Autorizada:** se crea un acceso `pendiente` → el ESP32 activa el solenoide 3 s, LED verde y doble pitido.
   - **No autorizada:** se crea un acceso `denegado` → la puerta no se abre, el ESP32 da la **alerta visual y sonora** (LED rojo y buzzer intermitentes) y el celular muestra "Acceso denegado" con sonido.
4. El MQ135 mide la calidad del aire. Si pasa el umbral, suena el buzzer y se registra en Firestore.

Las cuentas nuevas quedan **sin autorización** hasta que administración las autoriza desde la página.

## Archivos

| Carpeta | Contenido |
|---|---|
| `Control_f3_final/` | Firmware del ESP32 |
| `web/` | Página web (Firebase Hosting) y reglas de Firestore. Instalación en `web/README.md` |

## Conexiones (ESP32 DevKit V1)

| ESP32 | Conexión |
|---|---|
| GPIO21 | PN532 SDA/TXD (modo UART, interruptores en 0 0) |
| GPIO22 | PN532 SCL/RXD |
| GPIO23 | R3 1k → base Q2 (etapa del solenoide: Q2, Q1, IRF540N, 1N4007) |
| GPIO25 | R5 1k → base Q3 (buzzer 12 V), R6 10k base → GND |
| GPIO32 | 100 Ω → LED verde |
| GPIO33 | 220 Ω → LED rojo |
| GPIO34 | MQ135 AO por divisor 10k/20k |
| VIN | MQ135 VCC (5 V) |
| 3V3 | PN532 VCC |
| GND | GND común, incluye el − del jack de 12 V |

Esquemático: `esquematico_acceso_f3.png`.

## Software

- Arduino IDE, núcleo ESP32
- Elechouse PN532 (`PN532`, `PN532_HSU`, `NDEF`) y ArduinoJson 7
- Firebase: Authentication, Firestore y Hosting (plan gratuito)

En el `.ino` se configuran el WiFi (2.4 GHz), la API key, el ID del proyecto y la cuenta del ESP32. También se ajustan `DIVISOR_MQ` según las resistencias del divisor y `UMBRAL_AIRE_MV` después de calibrar.
**No subir la clave del WiFi ni la contraseña de la cuenta del ESP32.**

## Comandos del monitor serie (115200 baud)

| Comando | Acción |
|---|---|
| `s` | Estado (WiFi, Firebase, código, lecturas, aperturas, aire) |
| `a` / `x` | Probar el solenoide 1 s / 5 s |
| `b` | Probar el buzzer |
| `d` | Probar la alerta de acceso denegado |
| `m` | Una lectura del MQ135 |
| `v` | Iniciar / detener la prueba del aire (lecturas cada 2 s) |
| `n` | Generar un código nuevo |

## Problemas resueltos

- `PN532_HSU::begin()` reinicia Serial2 a los pines 16/17: se sobreescribe para usar 21/22.
- En HSU, `EmulateTag::init()` devuelve `false` aunque funcione: se verifica con `getFirmwareVersion()`.
- La librería NDEF redefine `NULL`: se usa `nullptr` en `xTaskCreatePinnedToCore()`.
- El MQ135 se lee en GPIO34 porque el ADC2 no funciona con el WiFi encendido.

## Limitaciones

- El ESP32 usa HTTPS sin verificar el certificado del servidor (`setInsecure()`).
- La lectura del MQ135 es relativa (mV contra un umbral calibrado), no en ppm.
