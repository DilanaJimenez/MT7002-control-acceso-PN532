# Actualización: apertura con celular (PN532 en modo etiqueta + app web)

Proyecto final MT7002 Sensores y Actuadores, TEC, II Semestre 2026.
Integrantes: [Fátima Cárdenas Obando, Aaron Granados Fonseca, Dilana Jiménez Solano]

> Avance en desarrollo, no es la versión final.

## Qué cambió

El PN532 ya no lee credenciales: **emula una etiqueta NFC** con un enlace que cambia en cada uso. El celular la lee, abre la página web, la persona inicia sesión con su correo del TEC y abre la puerta. Cada ingreso queda registrado en Firebase con nombre, carné, fecha y hora.

## Funcionamiento

1. El PN532 emula la URL `https://acceso-f3-tec.web.app/abrir?p=F3&n=CODIGO`.
2. Al leerse, el ESP32 publica el código en Firestore; sirve una sola vez y vence en 120 s.
3. La persona inicia sesión y toca **Abrir puerta**: se crea un acceso `pendiente`.
4. El ESP32 lo detecta (consulta cada 1 s), activa el solenoide 3 s y lo marca `abierto`.

## Archivos

| Carpeta | Contenido |
|---|---|
| `prueba_emulacion_pn532/` | Prueba de concepto de la emulación (URL de prueba y conteo de lecturas) |
| `control_acceso_f3/` | Firmware actual: emulación + WiFi + Firebase + solenoide |
| `web/` | Página web y reglas de Firestore (instalación en `web/README.md`) |

## Conexiones

| Señal | ESP32 |
|---|---|
| PN532 TXD / RXD (HSU, DIP 1 y 2 en OFF) | GPIO21 / GPIO22 |
| Etapa del solenoide (Avance 2) | GPIO23 |
| LED verde / LED rojo | GPIO32 / GPIO33 |

## Software

- Arduino IDE, núcleo ESP32 3.3.12
- Elechouse PN532 (`PN532`, `PN532_HSU`, `NDEF`) y ArduinoJson 7
- Firebase: Authentication, Firestore y Hosting (plan gratuito)

En `control_acceso_f3.ino` se configuran el WiFi (2.4 GHz), la API key, el ID del proyecto y la cuenta del ESP32.
**No subir la clave del WiFi ni la contraseña de la cuenta del ESP32.**

## Problemas resueltos

- `PN532_HSU::begin()` reinicia Serial2 a los pines 16/17: se sobreescribe para usar 21/22.
- En HSU, `EmulateTag::init()` devuelve `false` aunque funcione: se verifica con `getFirmwareVersion()`.
- La librería NDEF redefine `NULL`: se usa `nullptr` en `xTaskCreatePinnedToCore()`.

## Pendiente

- [ ] Notificación de sonido (buzzer)
- [ ] Sensor de aire
