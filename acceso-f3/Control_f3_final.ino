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
//    Persona NO autorizada
NEW SKETCH
: la pagina crea el acceso como "denegado" y aqui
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
#define UMBRAL_AIRE_MV  2000    // mV del sensor para "aire malo" (CALIBRAR)
#define HISTERESIS_MV    150    // evita que cambie a cada rato cerca del umbral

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
volatile int pedidoPitido = 0;   // 1 = corto, 2 = doble, 3 = largo, 4 = alerta
volatile bool alertaActiva = false;   // mientras suena la alerta el loop no toca el LED rojo

// ---------- MQ135 ----------
bool aireMalo = false;           // true = paso el umbral
int aireMv = 0;                  // ultimo voltaje del sensor en mV
unsigned long tAire = 0;
volatile bool hayCambioAire = false;   // loop -> red, para publicarlo
bool pruebaAire = false;         // 'v' inicia/detiene la prueba (imprime los mV)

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
    Serial.println("Error: URL muy larga");
    return;
  }
  mensaje.encode(ndefBuf);
  nfc.setNdefFile(ndefBuf, tam);
  Serial.print("Etiqueta: ");
  Serial.println(url);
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
      } else {                 // error o aire malo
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

void revisarAire() {
  if (millis() - tAire < T_AIRE) return;
  tAire = millis();
  // en la prueba se imprimen los mV aunque el sensor se este calentando
  if (millis() < T_PRECALENTAR) {
    if (pruebaAire) Serial.printf("MQ135: %d mV (calentando, faltan %lu s)\n",
                                  leerAireMv(), (T_PRECALENTAR - millis()) / 1000);
    return;
  }
  aireMv = leerAireMv();
  if (pruebaAire) Serial.printf("MQ135: %d mV  umbral: %d mV  -> %s\n", aireMv, UMBRAL_AIRE_MV,
                                aireMv > UMBRAL_AIRE_MV ? "MALO" : "normal");
  bool malo = aireMalo ? (aireMv > UMBRAL_AIRE_MV - HISTERESIS_MV)
                       : (aireMv > UMBRAL_AIRE_MV);
  if (malo != aireMalo) {
    aireMalo = malo;
    hayCambioAire = true;
    Serial.println(aireMalo ? "MQ135: calidad de aire MALA" : "MQ135: calidad de aire normal");
    if (aireMalo) pedidoPitido = 3;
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
    Serial.printf("Login fallo (%d): %s\n", codigo, resp.c_str());
    return false;
  }
  JsonDocument r;
  deserializeJson(r, resp);
  idToken = r["idToken"].as<String>();
  tToken = millis();
  Serial.println("Sesion iniciada en Firebase");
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
    Serial.printf("Publicar codigo fallo (%d): %s\n", c, resp.c_str());
    return false;
  }
  Serial.printf("Codigo %s publicado\n", codigo);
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
    Serial.printf("Marcar acceso fallo (%d): %s\n", c, resp.c_str());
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
    Serial.printf("Publicar aire fallo (%d): %s\n", c, resp.c_str());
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
    Serial.printf("Consulta fallo (%d): %s\n", c, resp.c_str());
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
        Serial.printf("ACCESO DENEGADO a %s (no autorizada)\n", persona ? persona : "?");
        pedidoPitido = 4;
      } else {
        Serial.printf("Denegado viejo (%lld s), se registra sin alerta\n", antig);
      }
      marcarAcceso(nombreDoc, "alertado");
      continue;
    }

    if (antig > MAX_ANTIGUEDAD) {
      // la orden es vieja (p. ej. el ESP32 estuvo sin internet): no se abre
      Serial.printf("Pendiente viejo (%lld s), se marca error\n", antig);
      pedidoPitido = 3;   // pitido largo de error
      marcarAcceso(nombreDoc, "error");
      continue;
    }
    Serial.printf("Abrir para %s (orden de hace %lld s)\n", persona ? persona : "?", antig);
    ordenAbrir = true;
    marcarAcceso(nombreDoc, "abierto");
  }
}

void conectarWiFi() {
  static bool iniciado = false;
  if (WiFi.status() == WL_CONNECTED) return;
  Serial.printf("Conectando a %s", WIFI_SSID);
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
    Serial.print(" listo, IP ");
    Serial.println(WiFi.localIP());
    return;
  }
  int st = WiFi.status();
  Serial.printf(" fallo (estado %d)\n", st);
  if (st == WL_NO_SSID_AVAIL) Serial.println("  No se encuentra la red: revisar nombre y que sea de 2.4 GHz");
  else if (st == WL_CONNECT_FAILED || st == WL_DISCONNECTED) Serial.println("  Revisar la clave del WiFi");

  // lista las redes que ve el ESP32 para comparar el nombre
  // (hay que detener el intento de conexion, si no el escaneo da -2)
  WiFi.disconnect();
  delay(300);
  int n = WiFi.scanNetworks();
  Serial.printf("  Redes encontradas: %d\n", n);
  for (int i = 0; i < n; i++) {
    Serial.printf("   [%s] %d dBm\n", WiFi.SSID(i).c_str(), WiFi.RSSI(i));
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

void leerComandos() {
  if (!Serial.available()) return;
  char c = Serial.read();
  if (c == 's') {
    Serial.println("----- Estado -----");
    Serial.printf("WiFi: %s  Firebase: %s\n",
                  WiFi.status() == WL_CONNECTED ? "conectado" : "desconectado",
                  redLista ? "listo" : "sin sesion");
    Serial.printf("Codigo en la etiqueta: %s\n", codigoActual);
    Serial.printf("Lecturas: %d  Aperturas: %d\n", lecturas, aperturas);
    Serial.printf("Aire: %d mV (%s)\n", aireMv, millis() < T_PRECALENTAR ? "calentando" : (aireMalo ? "MALO" : "normal"));
  } else if (c == 'a') {
    Serial.printf("Prueba solenoide 1 s (GPIO%d)\n", SOLENOIDE);
    solenoide(true);
    delay(1000);
    solenoide(false);
  } else if (c == 'b') {
    Serial.println("Prueba buzzer");
    pedidoPitido = 2;
  } else if (c == 'd') {
    Serial.println("Prueba de la alerta de acceso denegado");
    pedidoPitido = 4;
  } else if (c == 'm') {
    Serial.printf("MQ135 ahora: %d mV\n", leerAireMv());
  } else if (c == 'v') {
    pruebaAire = !pruebaAire;
    Serial.println(pruebaAire ? "Prueba del aire INICIADA (v para detener)" : "Prueba del aire DETENIDA");
  } else if (c == 'x') {
    // 5 s para poder medir con el multimetro: GPIO23 debe dar ~3.3 V
    // y el gate del IRF540N ~12 V mientras dura la prueba
    Serial.println("Solenoide 5 s (medir GPIO23 y gate del IRF540N)");
    solenoide(true);
    delay(5000);
    solenoide(false);
    Serial.println("Fin de la prueba del solenoide");
  } else if (c == 'n') {
    codigoLeido = false;
    generarCodigo(codigoActual);
    cargarUrl();
  }
}

void setup() {
  Serial.begin(115200);
  delay(300);
  Serial.println("\n--- Control de acceso F3 ---");
  Serial.println("Comandos: s = estado, a = solenoide 1 s, x = solenoide 5 s, b = buzzer, d = alerta,");
  Serial.println("          m = leer MQ135, v = iniciar/detener prueba del aire, n = codigo nuevo");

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
    Serial.println("No se encontro el PN532");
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

  Serial.println("Listo");
}

void loop() {
  leerComandos();

  // apagar el solenoide despues de TMAXSOL
  if (solenoideActivo && millis() - tSolenoide >= TMAXSOL) {
    solenoide(false);
    Serial.println("Solenoide apagado, puerta bloqueada");
  }

  // orden de abrir que llego de la pagina
  if (ordenAbrir) {
    ordenAbrir = false;
    aperturas++;
    solenoide(true);
    Serial.println("Solenoide activado");
    pedidoPitido = 2;   // doble pitido de puerta abierta
  }

  revisarAire();    // MQ135

  // LED rojo encendido si no hay red (no se puede abrir desde la pagina)
  if (!solenoideActivo && !alertaActiva) digitalWrite(LED_ROJO, redLista ? LOW : HIGH);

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
    Serial.printf("Celular leyo el codigo %s\n", codigoActual);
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