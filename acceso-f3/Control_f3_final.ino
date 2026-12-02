// =========================================================
// Control de acceso Laboratorio F3 - version final
// ESP32-WROOM-32 + PN532 (modo etiqueta) + solenoide 12 V
//
// 1. El PN532 emula una etiqueta con el enlace a la pagina:
//    https://acceso-f3-tec.web.app/abrir?p=F3&n=CODIGO
// 2. Cuando un celular la lee, se publica ese CODIGO en Firestore
//    (puertas/F3) y se carga un codigo nuevo en la etiqueta
// 3. La persona inicia sesion y toca "Abrir puerta": la pagina crea
//    un documento en accesos con estado "pendiente"
// 4. Este programa revisa los pendientes cada ~1 s, abre el solenoide
//    3 s y marca el acceso como "abierto"
// 5. Buzzer: pitido corto al leer, doble al abrir, largo en errores
//    Aire malo: LED rojo 3 s encendido / 3 s apagado y zumbido de 1.5 s
//    Persona NO autorizada: la pagina crea el acceso como "denegado" y aqui
//    se da la alerta visual y sonora (LED rojo + buzzer intermitentes)

// 6. MQ135: mide la calidad del aire y avisa si pasa el umbral
//
// Nucleo 1 (loop): PN532 + solenoide + LEDs
// Nucleo 0 (tareaRed): WiFi + Firebase
//
// Librerias: Elechouse PN532 (PN532, PN532_HSU, NDEF) y ArduinoJson v7
//
// Conexiones (ESP32 DevKit V1 30 pines):
//   GPIO23 -> R3 1k -> base Q2 (etapa del solenoide)
//   GPIO22 -> PN532 RXD
//   GPIO21 -> PN532 TXD
//   GPIO25 -> R5 1k -> base Q3 (buzzer), R6 10k base -> GND
//   GPIO32 -> 100 ohm -> LED verde -> GND
//   GPIO33 -> 220 ohm -> LED rojo -> GND
//   GPIO34 <- MQ135 AO por divisor 10k/20k (el MQ135 va a 5 V)
//   VIN    -> MQ135 VCC (5 V del USB)
//   3V3    -> PN532 VCC
//   GND    -> GND comun (tambien el - del jack de 12 V)
// =========================================================

#include <WiFi.h>
#include <WiFiClientSecure.h>
#include <HTTPClient.h>
#include <ArduinoJson.h>
#include <PN532_HSU.h>
#include <emulatetag.h>

#include <NdefMessage.h>

// ---------- CONFIGURACION (cambiar) ----------
const char* WIFI_SSID     = " DilanaJS";
const char* WIFI_CLAVE    = "Yeyeyeye";
const char* API_KEY       = "AIzaSyDnCWkyIpzM588R0tH6Mb7WphrlUIOij8E";            // Configuracion del proyecto > General
const char* PROYECTO      = "acceso-f3-tec";               // ID del proyecto de Firebase
const char* CORREO_LECTOR = "lector-f3@acceso-f3.com";     // cuenta del ESP32 (rol dispositivo)
const char* CLAVE_LECTOR  = "CLAVE_DE_LA_CUENTA_DEL_ESP32";
const char* PUERTA        = "F3";
const char* URL_BASE      = "https://acceso-f3-tec.web.app/abrir?p=F3&n=";

// ---------- pines ----------
#define SOLENOIDE   23
#define TX_PN532    22   // va al RXD del PN532
#define RX_PN532    21   // va al TXD del PN532
#define BUZZER      25
#define LED_VERDE   32
#define LED_ROJO    33
#define MQ135_AO    34   // ADC1: funciona con el WiFi encendido (el ADC2 no)

// ---------- tiempos ----------
#define TMAXSOL          3000   // ms que el solenoide queda energizado
#define T_REVISAR        1000   // ms entre consultas de accesos pendientes
#define T_TOKEN       3000000   // 50 min, el token de Firebase dura 60
#define MAX_ANTIGUEDAD     30   // s, un pendiente mas viejo no abre la puerta
#define LARGO_CODIGO        8
#define T_ROTAR          5000   // ms con el mismo codigo despues de leerlo
#define T_AIRE           2000   // ms entre lecturas del MQ135
#define T_PRECALENTAR   60000   // ms que se ignora el MQ135 al encender
#define DIVISOR_MQ       1.5    // divisor 10k/20k: V_sensor = V_pin * 30/20 (cambiar si se usan otras resistencias)
#define UMBRAL_AIRE_MV  700    // mV del sensor para "aire malo" (CALIBRAR)
#define HISTERESIS_MV    75    // evita que cambie a cada rato cerca del umbral
#define T_ALARMA_AIRE  3000    // ms LED rojo encendido / apagado con aire malo
#define T_ZUMBIDO_AIRE 1500    // ms que suena el buzzer en cada ciclo de aire malo

// ---------- PN532 ----------
// PN532_HSU::begin() hace Serial2.begin(115200) sin pines y en el ESP32
// eso lo devuelve a 16/17, por eso se sobreescribe para usar 21/22
class PN532_HSU_ESP32 : public PN532_HSU {
public:
  PN532_HSU_ESP32(HardwareSerial &serial) : PN532_HSU(serial) {}
  void begin() {
    Serial2.begin(115200, SERIAL_8N1, RX_PN532, TX_PN532);
  }
};

PN532_HSU_ESP32 pn532hsu(Serial2);
EmulateTag nfc(pn532hsu);
PN532 lector(pn532hsu);   // solo para revisar que el PN532 responde

uint8_t ndefBuf[120];
uint8_t uid[3] = {0x12, 0x34, 0x56};
char codigoActual[LARGO_CODIGO + 1];

// ---------- variables compartidas entre nucleos ----------
portMUX_TYPE mux = portMUX_INITIALIZER_UNLOCKED;
char codigoPorPublicar[LARGO_CODIGO + 1] = "";
volatile bool hayCodigoNuevo = false;   // loop -> red
volatile bool ordenAbrir = false;       // red -> loop
volatile bool redLista = false;

// ---------- solenoide ----------
bool solenoideActivo = false;
unsigned long tSolenoide = 0;
int aperturas = 0;
int lecturas = 0;
bool codigoLeido = false;     // el codigo actual ya se leyo y se mando a publicar
unsigned long tLectura = 0;

// ---------- buzzer ----------
// el buzzer suena desde su propia tarea para que nfc.emulate(500)
// no alargue los pitidos
volatile int pedidoPitido = 0;   // 1 = corto, 2 = doble, 3 = largo, 4 = alerta, 5 = aire malo
volatile bool alertaActiva = false;   // mientras suena la alerta el loop no toca el LED rojo

// ---------- MQ135 ----------
bool aireMalo = false;           // true = paso el umbral
int aireMv = 0;                  // ultimo voltaje del sensor en mV
unsigned long tAire = 0;
volatile bool hayCambioAire = false;   // loop -> red, para publicarlo
bool pruebaAire = false;         // 'v' inicia/detiene la prueba (imprime los mV)
int umbralAire = UMBRAL_AIRE_MV; // se puede cambiar sin volver a subir el codigo ('u')
unsigned long tAlarmaAire = 0;   // inicio de la fase actual del LED con aire malo
bool ledAireEncendido = false;   // fase de la alarma: true = LED encendido

// prueba de falsos positivos ('f'): cuenta lecturas en aire limpio
#define FP_TOTAL 900             // 900 lecturas x 2 s = 30 min
bool pruebaFP = false;
int fpLecturas = 0, fpSobreUmbral = 0, fpAlarmas = 0, fpMin = 9999, fpMax = 0;
long fpSuma = 0;

// ---------- red ----------
WiFiClientSecure cliente;
String idToken = "";
unsigned long tToken = 0;
String rutaDocs;   // projects/<id>/databases/(default)/documents

// =========================================================
// Utilidades
// =========================================================

void generarCodigo(char* destino) {
  const char letras[] = "ABCDEFGHJKLMNPQRSTUVWXYZ23456789";
  for (int i = 0; i < LARGO_CODIGO; i++) {
    destino[i] = letras[esp_random() % (sizeof(letras) - 1)];
  }
  destino[LARGO_CODIGO] = '\0';
}

void cargarUrl() {
  String url = String(URL_BASE) + codigoActual;
  NdefMessage mensaje = NdefMessage();
  mensaje.addUriRecord(url);
  int tam = mensaje.getEncodedSize();
  if (tam > (int)sizeof(ndefBuf)) {
    Serial.println("[NFC]     Error: la URL es muy larga");
    return;
  }
  mensaje.encode(ndefBuf);
  nfc.setNdefFile(ndefBuf, tam);
  Serial.printf("[NFC]     Etiqueta lista: %s\n", url.c_str());
}

void solenoide(bool encender) {
  digitalWrite(SOLENOIDE, encender ? HIGH : LOW);
  digitalWrite(LED_VERDE, encender ? HIGH : LOW);
  solenoideActivo = encender;
  if (encender) tSolenoide = millis();
}

void parpadear(int pin, int veces) {
  for (int i = 0; i < veces; i++) {
    digitalWrite(pin, HIGH);
    delay(80);
    digitalWrite(pin, LOW);
    delay(80);
  }
}

// pasa "2026-11-27T23:05:01.123Z" a segundos desde 1970
// (dias desde 1970 con el algoritmo days_from_civil de H. Hinnant)
long long segundosISO(const char* s) {
  int a, m, d, h, mi, se;
  if (!s || sscanf(s, "%d-%d-%dT%d:%d:%d", &a, &m, &d, &h, &mi, &se) != 6) return 0;
  a -= m <= 2;
  long era = (a >= 0 ? a : a - 399) / 400;
  long yoe = a - era * 400;
  long doy = (153 * (m + (m > 2 ? -3 : 9)) + 2) / 5 + d - 1;
  long doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
  long dias = era * 146097 + doe - 719468;
  return (long long)dias * 86400 + h * 3600 + mi * 60 + se;
}

// ---------- buzzer ----------
// Buzzer activo de 12 V manejado por Q3: HIGH = suena

void pitido(int ms) {
  digitalWrite(BUZZER, HIGH);
  vTaskDelay(pdMS_TO_TICKS(ms));
  digitalWrite(BUZZER, LOW);
}

void tareaBuzzer(void* parametro) {
  for (;;) {
    int p = pedidoPitido;
    if (p != 0) {
      pedidoPitido = 0;
      if (p == 1) {            // celular leyo la etiqueta
        pitido(80);
      } else if (p == 2) {     // puerta abierta
        pitido(80);
        vTaskDelay(pdMS_TO_TICKS(80));
        pitido(80);
      } else if (p == 4) {     // persona no autorizada: LED rojo + buzzer
        alertaActiva = true;
        for (int i = 0; i < 6; i++) {
          digitalWrite(LED_ROJO, HIGH);
          pitido(200);
          digitalWrite(LED_ROJO, LOW);
          vTaskDelay(pdMS_TO_TICKS(150));
        }
        alertaActiva = false;
      } else if (p == 5) {     // aire malo: zumbido largo
        pitido(T_ZUMBIDO_AIRE);
      } else {                 // error
        pitido(600);
      }
    }
    vTaskDelay(pdMS_TO_TICKS(20));
  }
}

// ---------- MQ135 ----------
// Se lee la salida analoga AO en GPIO34 (ADC1). El MQ135 se alimenta a 5 V
// para que el calentador funcione bien, por eso AO pasa por un divisor
// 10k/20k antes de llegar al ESP32 (maximo 3.3 V en el pin).
// El umbral se calibra viendo los mV en aire limpio y con el sensor cerca
// de alcohol.

int leerAireMv() {
  long suma = 0;
  for (int i = 0; i < 10; i++) {
    suma += analogReadMilliVolts(MQ135_AO);
    delay(2);
  }
  return (suma / 10) * DIVISOR_MQ;   // mV en la salida del sensor
}

// barra de 20 caracteres para ver el valor del MQ135 (0 a 3000 mV)
String barra(int mv) {
  int llenos = constrain(mv * 20 / 3000, 0, 20);
  int marca = constrain(umbralAire * 20 / 3000, 0, 19);
  String b = "[";
  for (int i = 0; i < 20; i++) {
    if (i == marca) b += "|";        // posicion del umbral
    else b += (i < llenos) ? "#" : ".";
  }
  return b + "]";
}

void linea() {
  Serial.println("------------------------------------------------------------");
}

// resumen de la prueba de falsos positivos
void reporteFP() {
  pruebaFP = false;
  linea();
  Serial.println("  RESULTADO: PRUEBA DE FALSOS POSITIVOS (aire limpio)");
  linea();
  Serial.printf("  Lecturas ............ %d (una cada %d s)\n", fpLecturas, T_AIRE / 1000);
  Serial.printf("  Umbral .............. %d mV\n", umbralAire);
  if (fpLecturas > 0) Serial.printf("  Promedio ............ %ld mV  (min %d, max %d)\n", fpSuma / fpLecturas, fpMin, fpMax);
  Serial.printf("  Lecturas sobre umbral %d  (%.2f %%)\n", fpSobreUmbral, fpLecturas ? 100.0 * fpSobreUmbral / fpLecturas : 0.0);
  Serial.printf("  Alarmas activadas ... %d\n", fpAlarmas);
  if (fpSobreUmbral == 0 && fpLecturas > 0) {
    Serial.printf("  Con 0 falsos positivos, la tasa real es menor a %.2f %% (95 %%, regla del 3)\n", 300.0 / fpLecturas);
  }
  linea();
}

void revisarAire() {
  if (millis() - tAire < T_AIRE) return;
  tAire = millis();
  // en la prueba se imprimen los mV aunque el sensor se este calentando
  if (millis() < T_PRECALENTAR) {
    if (pruebaAire) {
      int mv = leerAireMv();
      Serial.printf("[AIRE]    %4d mV  %s  calentando, faltan %lu s\n",
                    mv, barra(mv).c_str(), (T_PRECALENTAR - millis()) / 1000);
    }
    return;
  }
  aireMv = leerAireMv();
  if (pruebaAire) {
    Serial.printf("[AIRE]    %4d mV  %s  umbral %d mV  -> %s\n", aireMv, barra(aireMv).c_str(),
                  umbralAire, aireMv > umbralAire ? "MALO" : "normal");
  }
  bool malo = aireMalo ? (aireMv > umbralAire - HISTERESIS_MV)
                       : (aireMv > umbralAire);
  if (malo != aireMalo) {
    aireMalo = malo;
    hayCambioAire = true;
    Serial.println(aireMalo ? "[AIRE]    >>> Calidad del aire MALA (paso el umbral)"
                            : "[AIRE]    Calidad del aire normal otra vez");
    if (aireMalo) {            // la alarma arranca con el LED encendido
      tAlarmaAire = millis();
      ledAireEncendido = true;
      pedidoPitido = 5;
      if (pruebaFP) fpAlarmas++;
    }
  }

  // prueba de falsos positivos: el sensor debe estar en aire limpio
  if (pruebaFP) {
    fpLecturas++;
    fpSuma += aireMv;
    if (aireMv < fpMin) fpMin = aireMv;
    if (aireMv > fpMax) fpMax = aireMv;
    if (aireMv > umbralAire) {
      fpSobreUmbral++;
      Serial.printf("[PRUEBA]  FALSO POSITIVO en la lectura %d: %d mV\n", fpLecturas, aireMv);
    }
    if (fpLecturas % 50 == 0) {
      Serial.printf("[PRUEBA]  %d/%d lecturas | sobre umbral: %d | alarmas: %d | max %d mV\n",
                    fpLecturas, FP_TOTAL, fpSobreUmbral, fpAlarmas, fpMax);
    }
    if (fpLecturas >= FP_TOTAL) reporteFP();
  }
}

// mientras el aire este malo: LED rojo 3 s encendido / 3 s apagado
// y un zumbido largo al inicio de cada encendido
void alarmaAire() {
  if (!aireMalo) return;
  if (millis() - tAlarmaAire >= T_ALARMA_AIRE) {
    tAlarmaAire = millis();
    ledAireEncendido = !ledAireEncendido;
    if (ledAireEncendido) pedidoPitido = 5;
  }
}

// =========================================================
// Firebase (solo se usa desde la tarea de red)
// =========================================================

int postJson(const String& url, const String& cuerpo, String& respuesta, bool conToken) {
  HTTPClient http;
  http.begin(cliente, url);
  http.setTimeout(8000);
  http.addHeader("Content-Type", "application/json");
  if (conToken) http.addHeader("Authorization", "Bearer " + idToken);
  int codigo = http.POST(cuerpo);
  respuesta = http.getString();
  http.end();
  return codigo;
}

bool iniciarSesion() {
  String url = String("https://identitytoolkit.googleapis.com/v1/accounts:signInWithPassword?key=") + API_KEY;
  JsonDocument doc;
  doc["email"] = CORREO_LECTOR;
  doc["password"] = CLAVE_LECTOR;
  doc["returnSecureToken"] = true;
  String cuerpo, resp;
  serializeJson(doc, cuerpo);

  int codigo = postJson(url, cuerpo, resp, false);
  if (codigo != 200) {
    Serial.printf("[RED]     Error al iniciar sesion en Firebase (%d): %s\n", codigo, resp.c_str());
    return false;
  }
  JsonDocument r;
  deserializeJson(r, resp);
  idToken = r["idToken"].as<String>();
  tToken = millis();
  Serial.println("[RED]     Sesion iniciada en Firebase");
  return true;
}

bool tokenOk() {
  if (idToken.length() == 0 || millis() - tToken > T_TOKEN) {
    return iniciarSesion();
  }
  return true;
}

// escribe puertas/F3: codigo, usado = false, entregado = hora del servidor
bool publicarCodigo(const char* codigo) {
  if (!tokenOk()) return false;
  String url = "https://firestore.googleapis.com/v1/" + rutaDocs + ":commit";

  JsonDocument doc;
  JsonObject w = doc["writes"].add<JsonObject>();
  w["update"]["name"] = rutaDocs + "/puertas/" + PUERTA;
  w["update"]["fields"]["codigo"]["stringValue"] = codigo;
  w["update"]["fields"]["usado"]["booleanValue"] = false;
  JsonArray campos = w["updateMask"]["fieldPaths"].to<JsonArray>();
  campos.add("codigo");
  campos.add("usado");
  JsonObject t = w["updateTransforms"].add<JsonObject>();
  t["fieldPath"] = "entregado";
  t["setToServerValue"] = "REQUEST_TIME";

  String cuerpo, resp;
  serializeJson(doc, cuerpo);
  int c = postJson(url, cuerpo, resp, true);
  if (c == 401 || c == 403) idToken = "";   // obliga a iniciar sesion otra vez
  if (c != 200) {
    Serial.printf("[RED]     Error al publicar el codigo (%d): %s\n", c, resp.c_str());
    return false;
  }
  Serial.printf("[NFC]     Codigo %s publicado (valido 2 min, un solo uso)\n", codigo);
  return true;
}

// cambia estado del acceso a "abierto" o "error" y guarda fechaApertura
bool marcarAcceso(const String& nombreDoc, const char* estado) {
  String url = "https://firestore.googleapis.com/v1/" + rutaDocs + ":commit";
  JsonDocument doc;
  JsonObject w = doc["writes"].add<JsonObject>();
  w["update"]["name"] = nombreDoc;
  w["update"]["fields"]["estado"]["stringValue"] = estado;
  w["updateMask"]["fieldPaths"].add("estado");
  JsonObject t = w["updateTransforms"].add<JsonObject>();
  t["fieldPath"] = "fechaApertura";
  t["setToServerValue"] = "REQUEST_TIME";
  w["currentDocument"]["exists"] = true;

  String cuerpo, resp;
  serializeJson(doc, cuerpo);
  int c = postJson(url, cuerpo, resp, true);
  if (c != 200) {
    Serial.printf("[RED]     Error al actualizar el acceso (%d): %s\n", c, resp.c_str());
    return false;
  }
  return true;
}

// guarda el estado del aire en puertas/F3 (aireMalo, aireMv y aireFecha).
// Se usa el mismo documento de la puerta porque las reglas ya dejan
// escribir ahi al dispositivo (no hay que cambiar firestore.rules)
bool publicarAire(bool malo) {
  if (!tokenOk()) return false;
  String url = "https://firestore.googleapis.com/v1/" + rutaDocs + ":commit";
  JsonDocument doc;
  JsonObject w = doc["writes"].add<JsonObject>();
  w["update"]["name"] = rutaDocs + "/puertas/" + PUERTA;
  w["update"]["fields"]["aireMalo"]["booleanValue"] = malo;
  w["update"]["fields"]["aireMv"]["integerValue"] = aireMv;
  JsonArray campos = w["updateMask"]["fieldPaths"].to<JsonArray>();
  campos.add("aireMalo");
  campos.add("aireMv");
  JsonObject t = w["updateTransforms"].add<JsonObject>();
  t["fieldPath"] = "aireFecha";
  t["setToServerValue"] = "REQUEST_TIME";
  String cuerpo, resp;
  serializeJson(doc, cuerpo);
  int c = postJson(url, cuerpo, resp, true);
  if (c != 200) {
    Serial.printf("[RED]     Error al publicar el aire (%d): %s\n", c, resp.c_str());
    return false;
  }
  return true;
}

// busca accesos de esta puerta con estado "pendiente" o "denegado"
void revisarPendientes() {
  if (!tokenOk()) return;
  String url = "https://firestore.googleapis.com/v1/" + rutaDocs + ":runQuery";

  JsonDocument q;
  JsonObject sq = q["structuredQuery"].to<JsonObject>();
  sq["from"].add<JsonObject>()["collectionId"] = "accesos";
  JsonArray filtros = sq["where"]["compositeFilter"]["filters"].to<JsonArray>();
  sq["where"]["compositeFilter"]["op"] = "AND";
  JsonObject f1 = filtros.add<JsonObject>()["fieldFilter"].to<JsonObject>();
  f1["field"]["fieldPath"] = "puerta";
  f1["op"] = "EQUAL";
  f1["value"]["stringValue"] = PUERTA;
  JsonObject f2 = filtros.add<JsonObject>()["fieldFilter"].to<JsonObject>();
  f2["field"]["fieldPath"] = "estado";
  f2["op"] = "IN";   // pendiente = abrir, denegado = alerta
  JsonArray estados = f2["value"]["arrayValue"]["values"].to<JsonArray>();
  estados.add<JsonObject>()["stringValue"] = "pendiente";
  estados.add<JsonObject>()["stringValue"] = "denegado";
  JsonObject orden = sq["orderBy"].add<JsonObject>();
  orden["field"]["fieldPath"] = "fecha";
  orden["direction"] = "ASCENDING";
  sq["limit"] = 5;

  String cuerpo, resp;
  serializeJson(q, cuerpo);
  int c = postJson(url, cuerpo, resp, true);
  if (c == 401 || c == 403) idToken = "";
  if (c != 200) {
    Serial.printf("[RED]     Error al consultar accesos (%d): %s\n", c, resp.c_str());
    return;
  }

  JsonDocument r;
  if (deserializeJson(r, resp)) return;

  for (JsonObject item : r.as<JsonArray>()) {
    if (!item["document"].is<JsonObject>()) continue;   // sin resultados
    String nombreDoc = item["document"]["name"].as<String>();
    const char* fecha = item["document"]["fields"]["fecha"]["timestampValue"];
    const char* ahora = item["readTime"];
    const char* persona = item["document"]["fields"]["nombre"]["stringValue"];
    String estado = item["document"]["fields"]["estado"]["stringValue"].as<String>();
    long long antig = segundosISO(ahora) - segundosISO(fecha);

    // persona no autorizada: alerta visual y sonora, la puerta NO se abre
    if (estado == "denegado") {
      if (antig <= MAX_ANTIGUEDAD) {
        linea();
        Serial.printf("[ALERTA]  ACCESO DENEGADO: %s (cuenta sin autorizacion)\n", persona ? persona : "?");
        linea();
        pedidoPitido = 4;
      } else {
        Serial.printf("[ALERTA]  Denegado de hace %lld s: se registra sin alerta\n", antig);
      }
      marcarAcceso(nombreDoc, "alertado");
      continue;
    }

    if (antig > MAX_ANTIGUEDAD) {
      // la orden es vieja (p. ej. el ESP32 estuvo sin internet): no se abre
      Serial.printf("[PUERTA]  Orden de hace %lld s (muy vieja): no se abre\n", antig);
      pedidoPitido = 3;   // pitido largo de error
      marcarAcceso(nombreDoc, "error");
      continue;
    }
    Serial.printf("[PUERTA]  Acceso autorizado: %s (orden de hace %lld s)\n", persona ? persona : "?", antig);
    ordenAbrir = true;
    marcarAcceso(nombreDoc, "abierto");
  }
}

void conectarWiFi() {
  static bool iniciado = false;
  if (WiFi.status() == WL_CONNECTED) return;
  Serial.printf("[RED]     Conectando a \"%s\" ", WIFI_SSID);
  if (!iniciado) {
    WiFi.mode(WIFI_STA);
    WiFi.setSleep(false);   // menos latencia
    iniciado = true;
  } else {
    // si no se desconecta antes, sale "sta is connecting, cannot set config"
    WiFi.disconnect();
    delay(300);
  }
  WiFi.begin(WIFI_SSID, WIFI_CLAVE);
  unsigned long t0 = millis();
  while (WiFi.status() != WL_CONNECTED && millis() - t0 < 15000) {
    delay(300);
    Serial.print(".");
  }
  if (WiFi.status() == WL_CONNECTED) {
    Serial.print(" conectado, IP ");
    Serial.println(WiFi.localIP());
    return;
  }
  int st = WiFi.status();
  Serial.printf(" no se pudo conectar (estado %d)\n", st);
  if (st == WL_NO_SSID_AVAIL) Serial.println("[RED]     No se encuentra la red: revisar el nombre y que sea de 2.4 GHz");
  else if (st == WL_CONNECT_FAILED || st == WL_DISCONNECTED) Serial.println("[RED]     Revisar la clave del WiFi");

  // lista las redes que ve el ESP32 para comparar el nombre
  // (hay que detener el intento de conexion, si no el escaneo da -2)
  WiFi.disconnect();
  delay(300);
  int n = WiFi.scanNetworks();
  Serial.printf("[RED]     Redes encontradas: %d\n", n);
  for (int i = 0; i < n; i++) {
    Serial.printf("            - \"%s\"  %d dBm\n", WiFi.SSID(i).c_str(), WiFi.RSSI(i));
  }
  WiFi.scanDelete();
}

// tarea que corre en el nucleo 0
void tareaRed(void* parametro) {
  unsigned long tRevision = 0;
  for (;;) {
    conectarWiFi();
    redLista = (WiFi.status() == WL_CONNECTED) && tokenOk();
    if (!redLista) {
      vTaskDelay(pdMS_TO_TICKS(2000));
      continue;
    }

    // 1) publicar el codigo que acaba de leer un celular
    if (hayCodigoNuevo) {
      char copia[LARGO_CODIGO + 1];
      portENTER_CRITICAL(&mux);
      strcpy(copia, codigoPorPublicar);
      hayCodigoNuevo = false;
      portEXIT_CRITICAL(&mux);
      if (!publicarCodigo(copia)) {
        // se reintenta en la siguiente vuelta si no llego otro codigo
        portENTER_CRITICAL(&mux);
        if (!hayCodigoNuevo) {
          strcpy(codigoPorPublicar, copia);
          hayCodigoNuevo = true;
        }
        portEXIT_CRITICAL(&mux);
      }
    }

    // 2) revisar si alguien toco "Abrir puerta"
    if (millis() - tRevision > T_REVISAR) {
      tRevision = millis();
      revisarPendientes();
    }

    // 3) publicar el estado del aire si cambio (MQ135)
    if (hayCambioAire) {
      hayCambioAire = false;
      if (!publicarAire(aireMalo)) hayCambioAire = true;   // reintenta
    }
    vTaskDelay(pdMS_TO_TICKS(50));
  }
}

// =========================================================
// Programa principal (nucleo 1)
// =========================================================

void mostrarMenu() {
  Serial.println();
  Serial.println("╔══════════════════════════════════════════════════════════╗");
  Serial.println("║          CONTROL DE ACCESO F3  -  MENU DE ACCIONES       ║");
  Serial.println("╠══════════════════════════════════════════════════════════╣");
  Serial.println("║  GENERAL                                                 ║");
  Serial.println("║    h   Mostrar este menu                                 ║");
  Serial.println("║    s   Estado del sistema                                ║");
  Serial.println("║    n   Generar un codigo nuevo en la etiqueta            ║");
  Serial.println("║  PUERTA (solenoide)                                      ║");
  Serial.println("║    a   Abrir 1 s                                         ║");
  Serial.println("║    x   Abrir 5 s (para medir con el multimetro)          ║");
  Serial.println("║    c   Prueba de ciclos: 10 x (abierto 3 s, cerrado 5 s) ║");
  Serial.println("║  ALERTAS                                                 ║");
  Serial.println("║    b   Probar buzzer (doble pitido)                      ║");
  Serial.println("║    d   Probar alerta de acceso denegado                  ║");
  Serial.println("║  AIRE (MQ135)                                            ║");
  Serial.println("║    m   Una lectura                                       ║");
  Serial.println("║    v   Iniciar / detener lecturas cada 2 s               ║");
  Serial.println("║    k   Calibrar en aire limpio (10 s) y sugerir umbral   ║");
  Serial.println("║    f   Prueba de falsos positivos (900 lecturas, 30 min) ║");
  Serial.println("║    u   Cambiar umbral, ej: u1300                         ║");
  Serial.println("║                                                          ║");
  Serial.println("║    q   Detener la prueba de ciclos                       ║");
  Serial.println("╚══════════════════════════════════════════════════════════╝");
  Serial.println();
}

void mostrarEstado() {
  linea();
  Serial.println("  ESTADO DEL SISTEMA");
  linea();
  Serial.printf("  WiFi ........... %s\n", WiFi.status() == WL_CONNECTED ? "conectado" : "DESCONECTADO");
  Serial.printf("  Firebase ....... %s\n", redLista ? "listo" : "SIN SESION");
  Serial.printf("  Codigo actual .. %s\n", codigoActual);
  Serial.printf("  Lecturas NFC ... %d\n", lecturas);
  Serial.printf("  Aperturas ...... %d\n", aperturas);
  Serial.printf("  Solenoide ...... GPIO%d (%s)\n", SOLENOIDE, solenoideActivo ? "activo" : "en reposo");
  if (millis() < T_PRECALENTAR) {
    Serial.printf("  Aire ........... calentando (faltan %lu s)\n", (T_PRECALENTAR - millis()) / 1000);
  } else {
    Serial.printf("  Aire ........... %d mV, umbral %d mV -> %s\n", aireMv, umbralAire, aireMalo ? "MALO" : "normal");
  }
  Serial.printf("  Encendido hace . %lu s\n", millis() / 1000);
  linea();
}

// promedia 20 lecturas en 10 s y sugiere un umbral
void calibrarAire() {
  linea();
  Serial.println("[AIRE]    Calibracion: dejar el sensor en aire limpio 10 s...");
  int minimo = 5000, maximo = 0;
  long suma = 0;
  for (int i = 0; i < 20; i++) {
    int mv = leerAireMv();
    suma += mv;
    if (mv < minimo) minimo = mv;
    if (mv > maximo) maximo = mv;
    Serial.printf("          %2d/20  %4d mV\n", i + 1, mv);
    delay(500);
  }
  int promedio = suma / 20;
  int sugerido = ((promedio * 14 / 10) + 25) / 50 * 50;   // 40 % arriba, redondeado a 50
  linea();
  Serial.printf("[AIRE]    Promedio %d mV   minimo %d mV   maximo %d mV\n", promedio, minimo, maximo);
  Serial.printf("[AIRE]    Umbral sugerido: %d mV  (para usarlo: u%d)\n", sugerido, sugerido);
  if (millis() < T_PRECALENTAR) Serial.println("[AIRE]    Ojo: el sensor todavia se esta calentando, repetir despues");
  linea();
}

// abre 3 s y cierra 5 s, 10 veces (q para detener)
void pruebaCiclos() {
  const int ciclos = 10;
  linea();
  Serial.println("[PRUEBA]  Ciclos del solenoide: abierto 3 s / cerrado 5 s");
  Serial.println("          Revisar en cada ciclo que el pestillo abra y vuelva a trabar");
  linea();
  for (int i = 1; i <= ciclos; i++) {
    Serial.printf("[PRUEBA]  Ciclo %2d/%d  ABIERTO ", i, ciclos);
    solenoide(true);
    delay(TMAXSOL);
    solenoide(false);
    Serial.print("-> CERRADO 5 s");
    unsigned long t0 = millis();
    while (millis() - t0 < 5000) {
      if (Serial.available() && Serial.read() == 'q') {
        Serial.println("\n[PRUEBA]  Prueba detenida");
        linea();
        return;
      }
      delay(50);
    }
    Serial.println("  ok");
  }
  linea();
  Serial.printf("[PRUEBA]  Fin: %d ciclos completados. Revisar la temperatura del solenoide\n", ciclos);
  linea();
}

void leerComandos() {
  if (!Serial.available()) return;
  char c = Serial.read();
  if (c == '\n' || c == '\r' || c == ' ') return;

  if (c == 'h') {
    mostrarMenu();
  } else if (c == 's') {
    mostrarEstado();
  } else if (c == 'a') {
    Serial.printf("[PRUEBA]  Solenoide 1 s (GPIO%d)\n", SOLENOIDE);
    solenoide(true);
    delay(1000);
    solenoide(false);
    Serial.println("[PRUEBA]  Listo");
  } else if (c == 'x') {
    // 5 s para poder medir con el multimetro: GPIO23 debe dar ~3.3 V
    // y el gate del IRF540N ~12 V mientras dura la prueba
    Serial.println("[PRUEBA]  Solenoide 5 s: medir GPIO23 (~3.3 V) y gate del IRF540N (~12 V)");
    solenoide(true);
    delay(5000);
    solenoide(false);
    Serial.println("[PRUEBA]  Fin de la prueba del solenoide");
  } else if (c == 'c') {
    pruebaCiclos();
  } else if (c == 'b') {
    Serial.println("[PRUEBA]  Buzzer: doble pitido");
    pedidoPitido = 2;
  } else if (c == 'd') {
    Serial.println("[PRUEBA]  Alerta de acceso denegado (LED rojo + buzzer)");
    pedidoPitido = 4;
  } else if (c == 'm') {
    int mv = leerAireMv();
    Serial.printf("[AIRE]    %4d mV  %s  umbral %d mV\n", mv, barra(mv).c_str(), umbralAire);
  } else if (c == 'v') {
    pruebaAire = !pruebaAire;
    Serial.println(pruebaAire ? "[AIRE]    Lecturas cada 2 s INICIADAS (v para detener)"
                              : "[AIRE]    Lecturas DETENIDAS");
  } else if (c == 'f') {
    if (pruebaFP) {
      Serial.println("[PRUEBA]  Prueba de falsos positivos detenida antes de terminar");
      reporteFP();
    } else {
      pruebaFP = true;
      fpLecturas = fpSobreUmbral = fpAlarmas = fpMax = 0;
      fpMin = 9999;
      fpSuma = 0;
      linea();
      Serial.printf("[PRUEBA]  Falsos positivos: %d lecturas en aire limpio (~%d min)\n", FP_TOTAL, FP_TOTAL * (T_AIRE / 1000) / 60);
      Serial.println("          No acercar alcohol ni humo. f otra vez para detener");
      if (millis() < T_PRECALENTAR) Serial.println("[PRUEBA]  El sensor se esta calentando: empieza a contar cuando termine");
      linea();
    }
  } else if (c == 'k') {
    calibrarAire();
  } else if (c == 'u') {
    int nuevo = Serial.parseInt();
    if (nuevo >= 100 && nuevo <= 5000) {
      umbralAire = nuevo;
      Serial.printf("[AIRE]    Umbral cambiado a %d mV (se pierde al reiniciar)\n", umbralAire);
    } else {
      Serial.println("[AIRE]    Valor no valido. Ejemplo: u1300 (entre 100 y 5000 mV)");
    }
  } else if (c == 'n') {
    codigoLeido = false;
    generarCodigo(codigoActual);
    cargarUrl();
  } else {
    Serial.printf("Comando '%c' no existe. Escribi h para ver el menu\n", c);
  }
}

void setup() {
  Serial.begin(115200);
  delay(300);
  mostrarMenu();

  pinMode(SOLENOIDE, OUTPUT);
  pinMode(LED_VERDE, OUTPUT);
  pinMode(LED_ROJO, OUTPUT);
  solenoide(false);

  // el buzzer arranca en LOW para que no suene solo
  pinMode(BUZZER, OUTPUT);
  digitalWrite(BUZZER, LOW);
  analogSetPinAttenuation(MQ135_AO, ADC_11db);         // rango completo 0-3.3 V

  rutaDocs = String("projects/") + PROYECTO + "/databases/(default)/documents";

  // se revisa el PN532 con getFirmwareVersion() como en el Avance 2
  // (el retorno de nfc.init() no sirve en HSU, ver prueba_emulacion_pn532)
  lector.begin();
  if (!lector.getFirmwareVersion()) {
    Serial.println("[NFC]     ERROR: no se encontro el PN532 (revisar SDA->21, SCL->22, 3V3, GND)");
    while (1) parpadear(LED_ROJO, 1);
  }

  generarCodigo(codigoActual);
  cargarUrl();
  nfc.setUid(uid);
  nfc.init();
  nfc.setTagWriteable(false);

  // HTTPS sin verificar el certificado del servidor (ver nota del informe)
  cliente.setInsecure();
  xTaskCreatePinnedToCore(tareaRed, "red", 16384, nullptr, 1, nullptr, 0);  // nullptr porque la libreria NDEF redefine NULL
  xTaskCreatePinnedToCore(tareaBuzzer, "buzzer", 2048, nullptr, 1, nullptr, 1);

  Serial.println("[SISTEMA] Listo. Acercar el celular al lector (h = menu)");
}

void loop() {
  leerComandos();

  // apagar el solenoide despues de TMAXSOL
  if (solenoideActivo && millis() - tSolenoide >= TMAXSOL) {
    solenoide(false);
    Serial.println("[PUERTA]  Solenoide apagado: puerta bloqueada");
  }

  // orden de abrir que llego de la pagina
  if (ordenAbrir) {
    ordenAbrir = false;
    aperturas++;
    solenoide(true);
    Serial.println("[PUERTA]  Solenoide activado: puerta desbloqueada 3 s");
    pedidoPitido = 2;   // doble pitido de puerta abierta
  }

  revisarAire();    // MQ135
  alarmaAire();     // LED rojo 3 s si / 3 s no con aire malo

  // LED rojo: primero la alerta de acceso denegado, despues el aire malo,
  // y si no, encendido solo cuando no hay red
  if (!alertaActiva) {
    if (aireMalo) digitalWrite(LED_ROJO, ledAireEncendido ? HIGH : LOW);
    else if (!solenoideActivo) digitalWrite(LED_ROJO, redLista ? LOW : HIGH);
  }

  // despues de T_ROTAR desde la primera lectura se cambia el codigo.
  // No se cambia de inmediato porque el iPhone puede leer la etiqueta
  // varias veces en una misma acercada y el enlace de la notificacion
  // dejaria de servir
  if (codigoLeido && millis() - tLectura > T_ROTAR) {
    codigoLeido = false;
    generarCodigo(codigoActual);
    cargarUrl();
  }

  // emular la etiqueta hasta 500 ms y volver a revisar
  if (nfc.emulate(500)) {
    lecturas++;
    Serial.printf("[NFC]     Celular leyo la etiqueta (codigo %s)\n", codigoActual);
    pedidoPitido = 1;   // pitido corto de lectura

    // cada codigo se publica UNA sola vez (si se publicara otra vez,
    // usado volveria a false y se podria reutilizar)
    if (!codigoLeido) {
      codigoLeido = true;
      tLectura = millis();
      portENTER_CRITICAL(&mux);
      strcpy(codigoPorPublicar, codigoActual);
      hayCodigoNuevo = true;
      portEXIT_CRITICAL(&mux);
    }
  }
}