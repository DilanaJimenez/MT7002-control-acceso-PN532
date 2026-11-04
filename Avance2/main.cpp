// Control de acceso - Avance 2 (MT7002)
// ESP32-WROOM-32 + PN532 (UART HSU) + solenoide 12 V (IRF540N + 2 x 2N2222)
// LED verde: permitido | LED rojo: denegado
// Envie 'h' en el monitor serie para ver los comandos.

#include <Arduino.h>
#include <PN532_HSU.h>
#include <PN532.h>

// ---- configuracion ----
#define USAR_MC38   0    // 1 = sensor de puerta MC-38 conectado en GPIO27
#define SALIDA_CSV  0    // 1 = lineas EVT para la interfaz de Python

// ---- pines ----
#define PIN_SOL     23   // base de Q2 (HIGH = abrir)
#define PIN_VERDE   32
#define PIN_ROJO    33
#define PIN_PUERTA  27   // MC-38 (LOW = cerrada)
#define PN532_RX    21   // <- TX (SDA) del PN532
#define PN532_TX    22   // -> RX (SCL) del PN532

// ---- tiempos ----
const unsigned long T_MAX_SOL = 3000;   // ms con el solenoide encendido
const unsigned long T_ALERTA  = 30000;  // ms de puerta abierta antes de alertar
const unsigned long T_IGNORAR = 2000;   // ms que se ignora la misma credencial

// ---- usuarios autorizados ----
struct Usuario { uint8_t uid[4]; const char *nombre; };
Usuario autorizados[] = {
  {{0xB3, 0x8B, 0x3A, 0x4F}, "Llavero patron"},
};
const int N_AUT = sizeof(autorizados) / sizeof(autorizados[0]);

PN532_HSU pn532hsu(Serial2);
PN532 nfc(pn532hsu);

enum Estado { ESPERA, ABRIENDO, ABIERTA };
Estado estado = ESPERA;

unsigned long tSol = 0, tSolUs = 0, tAbierta = 0, tUltimaLectura = 0;
bool alertaDada = false, solenoideOn = false, puertaSimulada = false;
uint8_t ultimoUid[7], ultimoLen = 0;
String uidActual = "";
const char *usuarioActual = "";

// ---- estadisticas ----
struct Estadistica {
  unsigned long n = 0;
  double suma = 0, suma2 = 0, minimo = 1e9, maximo = 0;
  void agregar(double x) {
    n++; suma += x; suma2 += x * x;
    if (x < minimo) minimo = x;
    if (x > maximo) maximo = x;
  }
  double media() const { return n ? suma / n : 0; }
  double desv() const { return n > 1 ? sqrt((suma2 - suma * suma / n) / (n - 1)) : 0; }
};
Estadistica estRespuesta;   // ms
unsigned long nAutorizados = 0, nDenegados = 0;

double t95(unsigned long gl) {   // t de Student, 95 %
  const double t[] = {0, 12.706, 4.303, 3.182, 2.776, 2.571, 2.447, 2.365, 2.306, 2.262,
                      2.228, 2.201, 2.179, 2.160, 2.145, 2.131, 2.120, 2.110, 2.101, 2.093,
                      2.086, 2.080, 2.074, 2.069, 2.064, 2.060, 2.056, 2.052, 2.048, 2.045, 2.042};
  if (gl == 0) return 0;
  return gl <= 30 ? t[gl] : (gl <= 60 ? 2.00 : 1.98);
}

// ---- funciones ----
bool puertaAbierta() {
#if USAR_MC38
  return digitalRead(PIN_PUERTA) == HIGH;
#else
  return puertaSimulada;
#endif
}

void solenoide(bool on) {
  digitalWrite(PIN_SOL, on ? HIGH : LOW);
  solenoideOn = on;
}

void parpadearRojo(int veces, int ms) {
  for (int i = 0; i < veces; i++) {
    digitalWrite(PIN_ROJO, HIGH); delay(ms);
    digitalWrite(PIN_ROJO, LOW);  delay(ms);
  }
}

int buscarUsuario(uint8_t *uid, uint8_t len) {
  if (len != 4) return -1;
  for (int i = 0; i < N_AUT; i++)
    if (memcmp(uid, autorizados[i].uid, 4) == 0) return i;
  return -1;
}

String uidATexto(const uint8_t *uid, uint8_t len) {
  String s;
  for (uint8_t i = 0; i < len; i++) {
    if (uid[i] < 0x10) s += '0';
    s += String(uid[i], HEX);
    if (i < len - 1) s += ':';
  }
  s.toUpperCase();
  return s;
}

void csv(const char *resultado, float tResp) {
#if SALIDA_CSV
  Serial.printf("EVT,%.3f,%s,%s,%s,%.3f,0,0\n", millis() / 1000.0,
                uidActual.c_str(), usuarioActual, resultado, tResp);
#endif
}

// ---- comandos ----
void menu() {
  Serial.println("\nh menu | s estado | l usuarios | e estadisticas | r reiniciar");
  Serial.println("a solenoide 1 s | x solenoide 10 s | v prueba video | u leer UID");
#if !USAR_MC38
  Serial.println("p simular puerta");
#endif
  Serial.println();
}

void estadoSistema() {
  Serial.printf("Estado: %s | Puerta: %s | Solenoide: %s\n",
                estado == ESPERA ? "espera" : (estado == ABRIENDO ? "abriendo" : "abierta"),
                puertaAbierta() ? "abierta" : "cerrada", solenoideOn ? "ON" : "OFF");
}

void estadisticas() {
  Serial.printf("Autorizados: %lu | Denegados: %lu\n", nAutorizados, nDenegados);
  const Estadistica &e = estRespuesta;
  if (!e.n) { Serial.println("Tiempo de respuesta: sin datos"); return; }
  double ic = e.n > 1 ? t95(e.n - 1) * e.desv() / sqrt((double)e.n) : 0;
  Serial.printf("Tiempo de respuesta: n=%lu  media=%.3f ms  s=%.3f ms  IC95=+/-%.3f ms  min=%.3f  max=%.3f\n",
                e.n, e.media(), e.desv(), ic, e.minimo, e.maximo);
}

void atenderComandos() {
  if (!Serial.available()) return;
  char c = Serial.read();
  switch (c) {
    case 'h': menu(); break;
    case 's': estadoSistema(); break;
    case 'l':
      for (int i = 0; i < N_AUT; i++)
        Serial.printf("%d. %s  %s\n", i + 1, autorizados[i].nombre,
                      uidATexto(autorizados[i].uid, 4).c_str());
      break;
    case 'e': estadisticas(); break;
    case 'r': estRespuesta = Estadistica(); nAutorizados = nDenegados = 0;
              Serial.println("Estadisticas reiniciadas"); break;
    case 'a': solenoide(true); delay(1000); solenoide(false);
              Serial.println("Solenoide: 1 s"); break;
    case 'x': Serial.println("Solenoide ON 10 s");
              solenoide(true); delay(10000); solenoide(false);
              Serial.println("Solenoide OFF"); break;
    case 'v':
      for (int i = 1; i <= 20; i++) {
        digitalWrite(PIN_VERDE, HIGH); solenoide(true); delay(1000);
        solenoide(false); digitalWrite(PIN_VERDE, LOW); delay(2000);
        Serial.printf("Apertura %d/20\n", i);
      }
      break;
    case 'u': {
      Serial.println("Acerque la credencial...");
      uint8_t uid[7], len; unsigned long t0 = millis();
      while (millis() - t0 < 10000) {
        if (nfc.readPassiveTargetID(PN532_MIFARE_ISO14443A, uid, &len, 200)) {
          Serial.print("{{");
          for (uint8_t i = 0; i < len; i++) Serial.printf("0x%02X%s", uid[i], i < len - 1 ? ", " : "");
          Serial.println("}, \"Nombre\"},");
          tUltimaLectura = millis();
          return;
        }
      }
      Serial.println("No se detecto credencial");
      break;
    }
#if !USAR_MC38
    case 'p': puertaSimulada = !puertaSimulada;
              Serial.printf("Puerta: %s\n", puertaSimulada ? "abierta" : "cerrada"); break;
#endif
  }
}

// ---- setup ----
void setup() {
  pinMode(PIN_SOL, OUTPUT);
  solenoide(false);
  pinMode(PIN_VERDE, OUTPUT);
  pinMode(PIN_ROJO, OUTPUT);
  pinMode(PIN_PUERTA, INPUT_PULLUP);
  Serial.begin(115200);
  delay(500);

  // pines del PN532 se fijan antes y despues de nfc.begin()
  Serial2.begin(115200, SERIAL_8N1, PN532_RX, PN532_TX);
  nfc.begin();
  Serial2.begin(115200, SERIAL_8N1, PN532_RX, PN532_TX);
  pn532hsu.wakeup();

  if (!nfc.getFirmwareVersion()) {
    Serial.println("ERROR: PN532 no responde");
    digitalWrite(PIN_ROJO, HIGH);
    while (1) delay(10);
  }
  nfc.setPassiveActivationRetries(0x02);
  nfc.SAMConfig();
  Serial.println("Sistema listo");
  menu();
}

// ---- loop ----
void loop() {
  atenderComandos();

  switch (estado) {
    case ESPERA: {
      uint8_t uid[7], len = 0;
      unsigned long t0 = micros();
      if (nfc.readPassiveTargetID(PN532_MIFARE_ISO14443A, uid, &len, 200)) {
        bool repetida = (len == ultimoLen && memcmp(uid, ultimoUid, len) == 0 &&
                         millis() - tUltimaLectura < T_IGNORAR);
        tUltimaLectura = millis();
        if (repetida) break;
        memcpy(ultimoUid, uid, len);
        ultimoLen = len;
        uidActual = uidATexto(uid, len);

        int idx = buscarUsuario(uid, len);
        if (idx >= 0) {
          solenoide(true);
          tSolUs = micros();
          tSol = millis();
          float tResp = (tSolUs - t0) / 1000.0;
          digitalWrite(PIN_VERDE, HIGH);
          estRespuesta.agregar(tResp);
          nAutorizados++;
          usuarioActual = autorizados[idx].nombre;
          csv("AUTORIZADO", tResp);
          Serial.printf("AUTORIZADO | %s | %s\n", usuarioActual, uidActual.c_str());
          Serial.printf("Tiempo de respuesta: %.3f ms\n", tResp);
          estado = ABRIENDO;
        } else {
          digitalWrite(PIN_ROJO, HIGH);
          float tResp = (micros() - t0) / 1000.0;
          estRespuesta.agregar(tResp);
          nDenegados++;
          usuarioActual = "DESCONOCIDO";
          csv("DENEGADO", tResp);
          Serial.printf("DENEGADO | %s\n", uidActual.c_str());
          Serial.printf("Tiempo de respuesta: %.3f ms\n", tResp);
          parpadearRojo(3, 150);
        }
      }
      delay(100);
      break;
    }

    case ABRIENDO:
      if (puertaAbierta()) {
        solenoide(false);
        digitalWrite(PIN_VERDE, LOW);
        csv("ABRIO", 0);
        Serial.println("Puerta abierta");
        tAbierta = millis();
        alertaDada = false;
        estado = ABIERTA;
      } else if (millis() - tSol > T_MAX_SOL) {
        solenoide(false);
        digitalWrite(PIN_VERDE, LOW);
        csv("CERRADO", 0);
        Serial.println("Bloqueado\n");
        tUltimaLectura = millis();
        estado = ESPERA;
      }
      break;

    case ABIERTA:
      if (!puertaAbierta()) {
        delay(50);
        if (!puertaAbierta()) {
          csv("CERRADO", 0);
          Serial.println("Puerta cerrada\n");
          tUltimaLectura = millis();
          estado = ESPERA;
        }
      } else if (!alertaDada && millis() - tAbierta > T_ALERTA) {
        csv("ALERTA_PUERTA_ABIERTA", 0);
        Serial.println("ALERTA: puerta abierta");
        parpadearRojo(5, 300);
        alertaDada = true;
      }
      break;
  }
}
