# Control de acceso para laboratorio – Avance 2 (MT7002)

Sistema de control de acceso con un lector NFC/RFID PN532 y un ESP32. Cuando se presenta una credencial autorizada, el ESP32 activa un solenoide de 12 V que libera la puerta. Si la credencial no está autorizada, se da una alerta visual. El monitor serie muestra cada acceso con su tiempo de respuesta.

## Hardware

- ESP32-WROOM-32 ("ESP32 Dev Module")
- Lector NFC/RFID PN532 (Elechouse V3) en modo UART/HSU
- Solenoide de 12 V DC, 0.4 A
- MOSFET IRF540N, 2 transistores 2N2222 y diodo 1N4007
- Resistencias: 2 × 47 kΩ, 10 kΩ, 1 kΩ, 220 Ω y 100 Ω
- LED verde y LED rojo
- Adaptador de 12 V, 2 A
- Sensor de puerta MC-38 (opcional)

## Conexiones

| ESP32 | Conectado a |
|---|---|
| 3V3 | VCC del PN532 |
| GND | GND del PN532 y − del adaptador de 12 V (tierra común) |
| GPIO21 | SDA/TXD del PN532 |
| GPIO22 | SCL/RXD del PN532 |
| GPIO23 | R3 (1 kΩ) → base de Q2 (control del solenoide) |
| GPIO32 | 100 Ω → LED verde → GND |
| GPIO33 | 220 Ω → LED rojo → GND |
| GPIO27 | MC-38 → GND (opcional) |

- Interruptores DIP del PN532 en **OFF / OFF** (modo HSU).
- El ESP32 se alimenta por USB desde la PC. Los 12 V solo alimentan la etapa de potencia (solenoide, IRF540N y transistores).
- Nunca conectar los 12 V a un pin del ESP32.

## Librerías

Librería [Elechouse PN532](https://github.com/elechouse/PN532). Instalar las carpetas `PN532` y `PN532_HSU`:

- **Arduino IDE:** Sketch → Include Library → Add .ZIP Library (una vez por carpeta).
- **PlatformIO:** copiar ambas carpetas en `lib/`.

Placa en Arduino IDE: **ESP32 Dev Module**. Monitor serie a **115200 baud**.

## Configuración

Al inicio del código:

```cpp
#define USAR_MC38   0    // 1 = sensor de puerta MC-38 conectado
#define SALIDA_CSV  0    // 1 = líneas EVT para la interfaz de Python
```

Para agregar usuarios, use el comando `u`, copie la línea que imprime y péguela en la tabla `autorizados`:

```cpp
Usuario autorizados[] = {
  {{0xB3, 0x8B, 0x3A, 0x4F}, "Llavero patron"},
};
```

## Comandos del monitor serie

| Comando | Función |
|---|---|
| `h` | Mostrar el menú |
| `s` | Estado del sistema |
| `l` | Lista de usuarios autorizados |
| `e` | Estadísticas del tiempo de respuesta (n, media, s, IC 95 %, mín, máx) |
| `r` | Reiniciar las estadísticas |
| `a` | Activar el solenoide 1 s |
| `x` | Activar el solenoide 10 s (diagnóstico) |
| `v` | 20 aperturas para medir el pestillo con video en cámara lenta |
| `u` | Leer el UID de una credencial nueva |
| `p` | Simular apertura y cierre de la puerta (sin MC-38) |

## Funcionamiento

1. El lector espera una credencial.
2. **Autorizada:** se enciende el LED verde y el solenoide se energiza durante 3 s. Luego se vuelve a bloquear.
3. **No autorizada:** el LED rojo parpadea 3 veces.
4. Si la misma credencial se queda frente al lector, se ignora durante 2 s.
5. Con el MC-38 activo, el solenoide se apaga al abrir la puerta y hay una alerta si la puerta queda abierta más de 30 s.

Ejemplo de salida:

```
AUTORIZADO | Llavero patron | B3:8B:3A:4F
Tiempo de respuesta: 24.735 ms
Bloqueado

DENEGADO | D3:FA:AE:FE
Tiempo de respuesta: 24.718 ms
```

## Tiempo de respuesta

Es el tiempo desde que se inicia la lectura de la credencial hasta que se energiza el solenoide (acceso autorizado) o se enciende el LED rojo (acceso denegado). Incluye la lectura del UID y la validación contra la tabla de usuarios. El tiempo mecánico del pestillo se mide aparte con el comando `v`, grabando en cámara lenta (240 fps ≈ 4.2 ms por cuadro).

## Autores

Fátima Cárdenas Obando, Aarón Granados Fonseca, Dilana Jiménez Solano
Escuela de Ingeniería Mecatrónica, Tecnológico de Costa Rica – MT7002 Sensores y Actuadores, II Semestre 2026
