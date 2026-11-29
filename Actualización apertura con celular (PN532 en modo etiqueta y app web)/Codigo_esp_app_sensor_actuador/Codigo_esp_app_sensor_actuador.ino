// Prueba de concepto: PN532 emulando una etiqueta NFC con una URL
// El celular actua como lector y abre la pagina en el navegador
// ESP32-WROOM-32 + PN532 en HSU (UART) a 115200
// PN532 TXD -> GPIO21 (RX)   PN532 RXD -> GPIO22 (TX)
// LED verde GPIO32, LED rojo GPIO33
//
// Librerias: Elechouse PN532 (carpetas PN532, PN532_HSU y NDEF)

#include <PN532_HSU.h>
#include <emulatetag.h>
#include <NdefMessage.h>

#define RX_PN532 21
#define TX_PN532 22
#define LED_VERDE 32
#define LED_ROJO 33

// PN532_HSU::begin() hace Serial2.begin(115200) sin pines y en el ESP32
// eso devuelve Serial2 a los pines por defecto (16/17). En el Avance 2 se
// arreglo volviendo a llamar Serial2.begin despues de nfc.begin(), pero
// EmulateTag::init() hace begin() y SAMConfig() juntos, entonces se
// sobreescribe begin() para que siempre use GPIO21/22
class PN532_HSU_ESP32 : public PN532_HSU {
public:
  PN532_HSU_ESP32(HardwareSerial &serial) : PN532_HSU(serial) {}
  void begin() {
    Serial2.begin(115200, SERIAL_8N1, RX_PN532, TX_PN532);
  }
};

PN532_HSU_ESP32 pn532hsu(Serial2);
EmulateTag nfc(pn532hsu);
PN532 lector(pn532hsu);   // solo para verificar que el PN532 responde

uint8_t ndefBuf[120];
NdefMessage mensaje;
int tamMensaje;

// el PN532 solo deja definir 3 bytes del UID (el primero siempre es 0x08)
uint8_t uid[3] = {0x12, 0x34, 0x56};

// URL base de prueba (despues se cambia por la pagina real)
String urlBase = "https://example.com/abrir?p=F3&n=";
String codigo = "";
bool codigoRotativo = true;   // si es true se genera un codigo nuevo en cada lectura

int lecturas = 0;
int timeouts = 0;
unsigned long tInicioPrueba = 0;

// genera un codigo de 6 caracteres para simular el codigo de un solo uso
String generarCodigo() {
  const char chars[] = "ABCDEFGHJKLMNPQRSTUVWXYZ23456789";
  String c = "";
  for (int i = 0; i < 6; i++) {
    c += chars[esp_random() % (sizeof(chars) - 1)];
  }
  return c;
}

// arma el mensaje NDEF con la URL y lo carga en el PN532
void cargarUrl() {
  String url = urlBase + codigo;
  mensaje = NdefMessage();
  mensaje.addUriRecord(url);
  tamMensaje = mensaje.getEncodedSize();

  if (tamMensaje > sizeof(ndefBuf)) {
    Serial.println("Error: la URL es muy larga para ndefBuf");
    while (1) {}
  }

  mensaje.encode(ndefBuf);
  nfc.setNdefFile(ndefBuf, tamMensaje);

  Serial.print("URL cargada: ");
  Serial.println(url);
  Serial.print("Tamano NDEF (bytes): ");
  Serial.println(tamMensaje);
}

void parpadear(int pin, int veces) {
  for (int i = 0; i < veces; i++) {
    digitalWrite(pin, HIGH);
    delay(100);
    digitalWrite(pin, LOW);
    delay(100);
  }
}

void imprimirResumen() {
  Serial.println("----- Resumen -----");
  Serial.print("Lecturas exitosas: ");
  Serial.println(lecturas);
  Serial.print("Timeouts (sin celular): ");
  Serial.println(timeouts);
  Serial.print("Tiempo de prueba (s): ");
  Serial.println((millis() - tInicioPrueba) / 1000.0);
  Serial.println("-------------------");
}

void leerComandos() {
  if (!Serial.available()) return;
  char c = Serial.read();

  if (c == 'r') {          // reiniciar contadores
    lecturas = 0;
    timeouts = 0;
    tInicioPrueba = millis();
    Serial.println("Contadores reiniciados");
  } else if (c == 's') {   // ver resumen
    imprimirResumen();
  } else if (c == 'f') {   // alternar codigo fijo / rotativo
    codigoRotativo = !codigoRotativo;
    Serial.print("Codigo rotativo: ");
    Serial.println(codigoRotativo ? "SI" : "NO");
  } else if (c == 'n') {   // forzar codigo nuevo
    codigo = generarCodigo();
    cargarUrl();
  }
}

void setup() {
  Serial.begin(115200);
  delay(500);
  Serial.println("--- Prueba PN532 emulando etiqueta ---");
  Serial.println("Comandos: r = reiniciar, s = resumen, f = fijo/rotativo, n = codigo nuevo");

  pinMode(LED_VERDE, OUTPUT);
  pinMode(LED_ROJO, OUTPUT);

  // mismos pines que en el Avance 2
  Serial2.begin(115200, SERIAL_8N1, RX_PN532, TX_PN532);

  codigo = generarCodigo();
  cargarUrl();

  nfc.setUid(uid);

  // se revisa el PN532 con getFirmwareVersion() igual que en el Avance 2
  // (el retorno de nfc.init() no sirve en HSU: SAMConfig responde sin datos,
  // readResponse devuelve 0 y la libreria lo toma como error aunque si funciono)
  lector.begin();
  uint32_t version = lector.getFirmwareVersion();
  if (!version) {
    Serial.println("No se encontro el PN532, revisar conexion y DIP en HSU");
    parpadear(LED_ROJO, 5);
    while (1) {}
  }
  Serial.print("PN532 encontrado, firmware ");
  Serial.print((version >> 16) & 0xFF);
  Serial.print(".");
  Serial.println((version >> 8) & 0xFF);

  nfc.init();  // se ignora el retorno por lo explicado arriba

  // que el celular no pueda sobreescribir la etiqueta
  nfc.setTagWriteable(false);

  tInicioPrueba = millis();
  Serial.println("Listo, acercar el celular al lector");
}

void loop() {
  leerComandos();

  // espera un lector hasta 1 s, asi se pueden revisar los comandos
  unsigned long t0 = millis();
  bool leido = nfc.emulate(1000);
  unsigned long dt = millis() - t0;

  if (leido) {
    lecturas++;
    Serial.print("[");
    Serial.print(millis());
    Serial.print(" ms] Lectura #");
    Serial.print(lecturas);
    Serial.print("  codigo=");
    Serial.print(codigo);
    Serial.print("  duracion emulate (ms)=");
    Serial.println(dt);
    parpadear(LED_VERDE, 2);

    if (codigoRotativo) {
      codigo = generarCodigo();
      cargarUrl();
    }

    delay(1500);  // para que una misma acercada no cuente varias veces
  } else {
    timeouts++;
  }
}