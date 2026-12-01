/*
  pruebasArduinoGarraPLC
  ----------------------
  Misma línea de pruebas que pruebasArduinoGarra, pero la banda la controla el PLC
  (Allen-Bradley MicroLogix 1000 1761-L16BBB). El Arduino es los "ojos y manos":
  ve dónde va la pieza (ultrasónico), mide, mueve la garra y manda los datos a la app.

  Señales (por módulos de relés, sin soldar):
    Arduino -> PLC (relé de 5 V, activo en LOW)
      pin 5  PIEZA_EN_POSICION  pulso de 0.5 s: la pieza llegó a la entrada, a una estación o a la garra
      pin 6  PRUEBA_LISTA       pulso de 0.5 s: terminé de medir / terminé con la garra
      pin 7  PRUEBA_FALLA       nivel: la pieza falló (se queda encendida hasta que la garra termina)
      Los 3 encendidos 1 s = RESET del PLC (detiene la banda y reinicia su contador)
    PLC -> Arduino (relé de 24 V: el contacto cierra a GND)
      A0     MEDIR              "mide esta estación"
      A3     CLASIFICAR         "mueve la garra"
    El motor de la banda lo prende el PLC (O:0/2) con su propio relé; el Arduino ya no lo toca.

  Flujo de cada pieza:
    1. El ultrasónico ve la pieza en la entrada 0.5 s -> pulso POSICION.
       El PLC espera 2 s (T4:0) y arranca la banda.
    2. La pieza llega a una estación -> pulso POSICION. El PLC detiene la banda y activa MEDIR.
    3. El Arduino mide 30 s, manda los datos a la app y da un pulso LISTA
       (antes enciende FALLA si la pieza no pasó). El PLC arranca la banda otra vez.
       Si hubo falla, el PLC y el Arduino se saltan las estaciones que faltan.
    4. La pieza llega a la garra -> pulso POSICION. El PLC detiene la banda y activa CLASIFICAR.
    5. La garra deja la pieza en su recipiente y el Arduino da un pulso LISTA. El PLC reinicia.

  Comandos por el monitor serial (9600 baudios, con "Nueva línea"):
    START    simula que la pieza llegó a la entrada (el PLC arranca la banda)
    STOP     reinicia el PLC (detiene la banda) y deja el Arduino en DETENIDO
    RESET    reinicia el PLC y vuelve a esperar pieza (modo automático)
    DIST     imprime la distancia continuamente (para calibrar)
    M1 M2 M3      mide una estación en el lugar (sin PLC)
    GARRA1 GARRA2 (o C) ciclo de la garra (sin PLC)
    PROBAR   prueba los 3 relés hacia el PLC uno por uno (solo en DETENIDO)
    ENTRADAS imprime MEDIR y CLASIFICAR continuamente (para revisar el cableado)
    AYUDA    muestra esta lista
*/

#include <DHT.h>
#include <Wire.h>
#include <Servo.h>

// =====================================================================
// 1. PINES (Arduino UNO + sensor shield)
// =====================================================================
const int PIN_DHT    = 2;    // DHT11            -> estación 3
const int PIN_IR_RPM = 3;    // IR tacómetro     -> estación 1 (interrupción INT1)
const int PIN_RUIDO  = A1;   // RQ-S001 (AO)     -> estación 1
const int MPU_ADDR   = 0x68; // MPU6050 en A4 (SDA) y A5 (SCL) -> estación 2
const int LED_VERDE  = 10;
const int LED_ROJO   = 11;

// Ultrasónico HC-SR04, al final de la banda mirando hacia la entrada
const int PIN_TRIG = 13;
const int PIN_ECHO = A2;

// Garra
const int PIN_GARRA  = 9;
const int PIN_MUNECA = 8;
const int PIN_CODO   = 4;
const int PIN_BASE   = 12;

// Hacia el PLC: módulo de relés de 5 V (IN1, IN2, IN3)
const int OUT_POSICION = 5;
const int OUT_LISTA    = 6;
const int OUT_FALLA    = 7;
const int RELE_ON  = LOW;    // el módulo de relés se activa con LOW
const int RELE_OFF = HIGH;

// Desde el PLC: contactos del módulo de relés de 24 V (cierran a GND)
const int IN_MEDIR      = A0;
const int IN_CLASIFICAR = A3;

// =====================================================================
// 2. CALIBRACIÓN DE LA BANDA (las mismas que pruebasArduinoGarra)
// =====================================================================
// La entrada empieza 1 cm después de la estación 1 (44.5): si se enciman, el Arduino avisaría
// "llegó a la estación 1" antes de que el PLC arranque la banda.
const float DIST_ENTRADA_MIN = 45.5;              // zona donde se coloca la pieza
const float DIST_ENTRADA_MAX = 51.0;
const int   LECTURAS_PARA_CANCELAR = 10;          // ~1 s sin ver la pieza = se retiró
const float DIST_ESTACION[3] = {44.5, 38.1, 20.2}; // estación 1, 2 y 3
const float DIST_GARRA       = 5.2;               // donde la garra la recoge

const unsigned long T_CONFIRMAR_ENTRADA = 500;    // pieza vista en la entrada antes de avisar al PLC
const unsigned long T_ESTABILIZAR = 800;    // espera tras detenerse antes de medir
const unsigned long T_MAX_TRAMO   = 20000;  // incluye los 2 s que espera el PLC para arrancar
const unsigned long T_ESPERA_PLC  = 5000;   // tiempo máximo para que el PLC mande MEDIR o CLASIFICAR
const unsigned long T_RETIRO      = 5000;   // tiempo para que la garra libere la banda
const unsigned long T_PULSO       = 500;    // duración de los pulsos POSICION y LISTA
const unsigned long T_RESET_PLC   = 1000;   // los 3 relés encendidos este tiempo = RESET del PLC
const float SIN_LECTURA = 999.0;

// =====================================================================
// 3. PRUEBAS (los mismos límites de pruebasArduinoGarra y de la app)
// =====================================================================
const float tempMin = 18.0;
const float tempMax = 28.0;
const float humMin = 50.0;
const float humMax = 90.0;
const float rpmMin = 2000.0;
const float vibracionMax = 1.30;
const float ruidoMax = 50.0;

const unsigned long DURACION_ESTACION = 30000;   // 30 s de prueba en cada estación
const unsigned long INTERVALO_LECTURA = 1000;    // 1 lectura por segundo
#define MUESTRAS_EVALUACION 5                    // se evalúa el promedio de las últimas 5

const unsigned long ventanaRuidoMs = 50;
const int muestrasRuido = 5;
const float ppReferencia = 10.0;
const float dbReferencia = 40.0;

const unsigned long antiReboteUs = 2000;

// =====================================================================
// 4. POSICIONES DE LA GARRA {garra, muñeca, codo, base}
// =====================================================================
int POS_REPOSO[4]      = {90, 130, 40, 90};
int POS_RECOGER[4]     = {120, 130, 40, 90};
int POS_AGARRAR[4]     = {90,  180, 40, 90};
int POS_LEVANTAR[4]    = {90,  130, 40, 90};
int POS_DEPOSITAR_1[4] = {120, 180, 40, 60};   // recipiente 1 = APROBADAS
int POS_DEPOSITAR_2[4] = {120, 180, 40, 120};  // recipiente 2 = RECHAZADAS

const int PINES_SERVO[] = {PIN_GARRA, PIN_MUNECA, PIN_CODO, PIN_BASE};
const int N_SERVOS = 4;
Servo servos[N_SERVOS];
int angulosActuales[4] = {90, 130, 40, 90};

// =====================================================================
// 5. VARIABLES
// =====================================================================
DHT HT(PIN_DHT, DHT11);

enum Estado { ESPERANDO, CONFIRMANDO, AVANZANDO, ESPERA_MEDIR, ESTABILIZANDO, MIDIENDO,
              ESPERA_CLASIFICAR, RETIRO, DETENIDO, ERROR_LINEA };
Estado estado = ESPERANDO;

unsigned long tInicioEstado = 0;
unsigned long tUltimaDistancia = 0;
unsigned long tUltimoPrintDist = 0;
unsigned long tUltimoPrintEntradas = 0;
float distanciaActual = SIN_LECTURA;
bool  modoDistancia = false;
bool  modoEntradas = false;

int  piezaNum = 0;
int  destino = 0;           // 0,1,2 = estaciones; 3 = garra
int  confirmaciones = 0;
int  lecturasFuera = 0;
bool piezaAprobada = true;
bool soloMedir = false;
int  resultado = 0;         // 0 = sin resultado, 1 = aprobada, 2 = rechazada

bool falloRpm, falloRuido, falloVib, falloTemp, falloHum;

struct Ultimas {
  float v[MUESTRAS_EVALUACION];
  int n = 0, i = 0;
  void limpiar() { n = 0; i = 0; }
  void agregar(float x) {
    v[i] = x;
    i = (i + 1) % MUESTRAS_EVALUACION;
    if (n < MUESTRAS_EVALUACION) n++;
  }
  bool hay() { return n > 0; }
  float promedio() {
    float s = 0;
    for (int k = 0; k < n; k++) s += v[k];
    return n > 0 ? s / n : 0;
  }
};
Ultimas uRpm, uRuido, uVib, uTemp, uHum;

unsigned long tInicioMedicion = 0;
unsigned long tUltimaLectura = 0;

volatile unsigned long contadorPulsos = 0;
volatile unsigned long ultimoPulsoUs = 0;
float humedad = 0, tempC = 0, rpm = 0, vibracion = 0, ruido = 0;
int ruidoPP = 0;
bool tempValida = false, pruebaTempPasada = false, pruebaHumPasada = false;
bool rpmValida = false, pruebaRpmPasada = false;
bool vibracionValida = false, pruebaVibracionPasada = false;
bool ruidoValido = false, pruebaRuidoPasada = false;

unsigned long ultimoParpadeo = 0;
bool estadoParpadeo = false;

const char* NOMBRE_ESTACION[3] = {"Estacion 1 (RPM y ruido)",
                                  "Estacion 2 (vibracion)",
                                  "Estacion 3 (temperatura y humedad)"};

// =====================================================================
// 6. SEÑALES CON EL PLC
// =====================================================================
void rele(int pin, bool encendido) {
  digitalWrite(pin, encendido ? RELE_ON : RELE_OFF);
}

void pulso(int pin) {
  rele(pin, true);
  delay(T_PULSO);
  rele(pin, false);
}

// El contacto del relé de 24 V cierra la entrada a GND: LOW = el PLC la activó.
// Se lee dos veces para ignorar rebotes del contacto.
bool entradaPLC(int pin) {
  if (digitalRead(pin) != LOW) return false;
  delay(20);
  return digitalRead(pin) == LOW;
}

// Los 3 relés encendidos al mismo tiempo = RESET del PLC (detiene la banda y reinicia el contador)
void resetPLC() {
  rele(OUT_POSICION, true);
  rele(OUT_LISTA, true);
  rele(OUT_FALLA, true);
  delay(T_RESET_PLC);
  rele(OUT_POSICION, false);
  rele(OUT_LISTA, false);
  rele(OUT_FALLA, false);
  Serial.println(F("# PLC reiniciado (banda detenida)"));
}

// =====================================================================
// 7. SENSORES
// =====================================================================
void contarPulso() {
  unsigned long ahora = micros();
  if (ahora - ultimoPulsoUs >= antiReboteUs) {
    contadorPulsos++;
    ultimoPulsoUs = ahora;
  }
}

float medirDistanciaUnaVez() {
  digitalWrite(PIN_TRIG, LOW);
  delayMicroseconds(2);
  digitalWrite(PIN_TRIG, HIGH);
  delayMicroseconds(10);
  digitalWrite(PIN_TRIG, LOW);
  unsigned long us = pulseIn(PIN_ECHO, HIGH, 12000UL);
  if (us == 0) return SIN_LECTURA;
  return us * 0.0343 / 2.0;
}

float leerDistancia() {
  float a = medirDistanciaUnaVez(); delay(10);
  float b = medirDistanciaUnaVez(); delay(10);
  float c = medirDistanciaUnaVez();
  float t;
  if (a > b) { t = a; a = b; b = t; }
  if (b > c) { t = b; b = c; c = t; }
  if (a > b) { t = a; a = b; b = t; }
  return b;
}

bool enZonaEntrada(float d) {
  return d >= DIST_ENTRADA_MIN && d <= DIST_ENTRADA_MAX;
}

bool leerVibracionMax(unsigned long ventanaMs, float &maximo) {
  bool alguna = false;
  maximo = 0;
  unsigned long inicio = millis();
  while (millis() - inicio < ventanaMs) {
    Wire.beginTransmission(MPU_ADDR);
    Wire.write(0x3B);
    Wire.endTransmission(false);
    Wire.requestFrom(MPU_ADDR, 6, true);
    if (Wire.available() == 6) {
      int16_t ax = Wire.read() << 8 | Wire.read();
      int16_t ay = Wire.read() << 8 | Wire.read();
      int16_t az = Wire.read() << 8 | Wire.read();
      float gx = ax / 16384.0, gy = ay / 16384.0, gz = az / 16384.0;
      float m = sqrt(gx * gx + gy * gy + gz * gz);
      if (m > maximo) maximo = m;
      alguna = true;
    }
    delay(5);
  }
  return alguna;
}

int amplitudRuido(unsigned long ventanaMs) {
  int maximo = 0, minimo = 1023;
  unsigned long inicio = millis();
  while (millis() - inicio < ventanaMs) {
    int v = analogRead(PIN_RUIDO);
    if (v > maximo) maximo = v;
    if (v < minimo) minimo = v;
  }
  return maximo - minimo;
}

void medirRuido() {
  long suma = 0;
  for (int i = 0; i < muestrasRuido; i++) suma += amplitudRuido(ventanaRuidoMs);
  ruidoPP = suma / muestrasRuido;
  float pp = ruidoPP < 1 ? 1.0 : (float)ruidoPP;
  ruido = dbReferencia + 20.0 * log10(pp / ppReferencia);
  if (ruido < 0) ruido = 0;
  ruidoValido = true;
  pruebaRuidoPasada = (ruido <= ruidoMax);
}

// =====================================================================
// 8. GARRA
// =====================================================================
void moverSuave(Servo &s, int desde, int hasta) {
  if (desde == hasta) return;
  int paso = (hasta > desde) ? 1 : -1;
  for (int p = desde; p != hasta; p += paso) {
    s.write(p);
    delay(15);
  }
  s.write(hasta);
}

void moverABrazo(int objetivo[4]) {
  for (int i = 0; i < N_SERVOS; i++) {
    if (!servos[i].attached()) {
      servos[i].write(angulosActuales[i]);
      servos[i].attach(PINES_SERVO[i]);
      delay(50);
    }
  }
  delay(100);
  int orden[] = {3, 2, 1, 0};   // base -> codo -> muñeca -> garra
  for (int j = 0; j < 4; j++) {
    int i = orden[j];
    moverSuave(servos[i], angulosActuales[i], objetivo[i]);
    angulosActuales[i] = objetivo[i];
    delay(100);
  }
}

// tipo 1 = aprobada (recipiente 1), tipo 2 = rechazada (recipiente 2)
void cicloClasificacion(int tipo) {
  Serial.println(F("# Garra: recogiendo pieza"));
  moverABrazo(POS_RECOGER);   delay(500);
  moverABrazo(POS_AGARRAR);   delay(500);
  moverABrazo(POS_LEVANTAR);  delay(500);

  if (tipo == 1) {
    Serial.println(F("# Garra: recipiente 1 (APROBADAS)"));
    moverABrazo(POS_DEPOSITAR_1);
  } else {
    Serial.println(F("# Garra: recipiente 2 (RECHAZADAS)"));
    moverABrazo(POS_DEPOSITAR_2);
  }
  delay(800);

  moverABrazo(POS_REPOSO);
  for (int i = 0; i < N_SERVOS; i++) servos[i].detach();
  Serial.println(F("# Garra: en reposo"));
}

// =====================================================================
// 9. LEDS Y MENSAJES PARA LA APP
// =====================================================================
void apagarLeds() {
  digitalWrite(LED_VERDE, LOW);
  digitalWrite(LED_ROJO, LOW);
}

void mostrarResultado(bool paso) {
  digitalWrite(LED_VERDE, paso ? HIGH : LOW);
  digitalWrite(LED_ROJO,  paso ? LOW  : HIGH);
}

void parpadear(int led, int otro) {
  unsigned long ahora = millis();
  if (ahora - ultimoParpadeo >= 300) {
    ultimoParpadeo = ahora;
    estadoParpadeo = !estadoParpadeo;
    digitalWrite(otro, LOW);
    digitalWrite(led, estadoParpadeo ? HIGH : LOW);
  }
}

void actualizarLeds() {
  switch (estado) {
    case CONFIRMANDO: case AVANZANDO: case ESPERA_MEDIR: case ESTABILIZANDO:
    case MIDIENDO: case ESPERA_CLASIFICAR:
      parpadear(LED_VERDE, LED_ROJO);
      break;
    case ERROR_LINEA:
      parpadear(LED_ROJO, LED_VERDE);
      break;
    default:
      if (resultado == 0) apagarLeds();
      else mostrarResultado(resultado == 1);
  }
}

void imprimirBool(bool valida, bool valor) {
  if (!valida) Serial.print(F("null"));
  else Serial.print(valor ? F("true") : F("false"));
}

void imprimirNumero(bool valido, float valor, int decimales) {
  if (valido) Serial.print(valor, decimales); else Serial.print(F("null"));
}

void enviarDatos() {
  Serial.print(F("{\"pieza\":"));       Serial.print(piezaNum);
  Serial.print(F(",\"estacion\":"));    Serial.print(destino + 1);
  Serial.print(F(",\"temp\":"));        imprimirNumero(tempValida, tempC, 1);
  Serial.print(F(",\"hum\":"));         imprimirNumero(tempValida, humedad, 1);
  Serial.print(F(",\"rpm\":"));         imprimirNumero(rpmValida, rpm, 0);
  Serial.print(F(",\"vibracion\":"));   imprimirNumero(vibracionValida, vibracion, 2);
  Serial.print(F(",\"ruido\":"));       imprimirNumero(ruidoValido, ruido, 1);
  Serial.print(F(",\"ruidoPP\":"));
  if (ruidoValido) Serial.print(ruidoPP); else Serial.print(F("null"));
  Serial.print(F(",\"pruebaTemp\":"));      imprimirBool(tempValida, pruebaTempPasada);
  Serial.print(F(",\"pruebaHum\":"));       imprimirBool(tempValida, pruebaHumPasada);
  Serial.print(F(",\"pruebaRpm\":"));       imprimirBool(rpmValida, pruebaRpmPasada);
  Serial.print(F(",\"pruebaVibracion\":")); imprimirBool(vibracionValida, pruebaVibracionPasada);
  Serial.print(F(",\"pruebaRuido\":"));     imprimirBool(ruidoValido, pruebaRuidoPasada);
  Serial.println(F("}"));
}

void abrirEvento(const __FlashStringHelper* nombre) {
  Serial.print(F("{\"evento\":\""));
  Serial.print(nombre);
  Serial.print(F("\",\"pieza\":"));
  Serial.print(piezaNum);
}

void cerrarEvento() {
  Serial.println(F("}"));
}

void eventoSimple(const __FlashStringHelper* nombre) {
  abrirEvento(nombre);
  cerrarEvento();
}

void eventoConEstacion(const __FlashStringHelper* nombre, int estacion) {
  abrirEvento(nombre);
  Serial.print(F(",\"estacion\":"));
  Serial.print(estacion);
  cerrarEvento();
}

void imprimirFallas() {
  Serial.print(F(",\"fallas\":["));
  bool coma = false;
  if (falloRpm)   { Serial.print(F("\"rpm\""));                                    coma = true; }
  if (falloRuido) { if (coma) Serial.print(','); Serial.print(F("\"ruido\""));     coma = true; }
  if (falloVib)   { if (coma) Serial.print(','); Serial.print(F("\"vibracion\"")); coma = true; }
  if (falloTemp)  { if (coma) Serial.print(','); Serial.print(F("\"temp\""));      coma = true; }
  if (falloHum)   { if (coma) Serial.print(','); Serial.print(F("\"humedad\""));   coma = true; }
  Serial.print(']');
}

void enviarError(const __FlashStringHelper* mensaje) {
  Serial.print(F("{\"error\":\""));
  Serial.print(mensaje);
  Serial.print(F("\",\"pieza\":"));
  Serial.print(piezaNum);
  Serial.println(F("}"));
}

// =====================================================================
// 10. FLUJO DE LA LÍNEA
// =====================================================================
void cambiarEstado(Estado nuevo) {
  estado = nuevo;
  tInicioEstado = millis();
}

void irAEsperando() {
  cambiarEstado(ESPERANDO);
  // "modo":"plc" le dice a la app que la banda la controla el PLC
  abrirEvento(F("listo"));
  Serial.print(F(",\"modo\":\"plc\""));
  cerrarEvento();
  Serial.println(F("# Esperando pieza en la entrada"));
}

void irAError(const __FlashStringHelper* mensaje) {
  Serial.print(F("# ERROR: "));
  Serial.println(mensaje);
  enviarError(mensaje);
  resetPLC();            // el PLC detiene la banda
  resultado = 2;
  cambiarEstado(ERROR_LINEA);
}

void iniciarTramo() {
  confirmaciones = 0;
  eventoConEstacion(F("avanzando"), destino + 1);   // 4 = hacia la garra
  if (destino < 3) {
    Serial.print(F("# Esperando que el PLC lleve la pieza a la "));
    Serial.println(NOMBRE_ESTACION[destino]);
  } else {
    Serial.println(F("# Esperando que el PLC lleve la pieza a la garra"));
  }
  cambiarEstado(AVANZANDO);
}

// La pieza está en la entrada: se avisa al PLC (él espera 2 s y arranca la banda)
void nuevaPieza() {
  piezaNum++;
  piezaAprobada = true;
  falloRpm = falloRuido = falloVib = falloTemp = falloHum = false;
  soloMedir = false;
  resultado = 0;
  destino = 0;
  rele(OUT_FALLA, false);
  eventoSimple(F("pieza"));
  Serial.print(F("# ===== Pieza "));
  Serial.print(piezaNum);
  Serial.println(F(" ===== (aviso al PLC: pieza en la entrada)"));
  pulso(OUT_POSICION);
  iniciarTramo();
}

void iniciarMedicion() {
  uRpm.limpiar(); uRuido.limpiar(); uVib.limpiar(); uTemp.limpiar(); uHum.limpiar();
  tempValida = rpmValida = vibracionValida = ruidoValido = false;
  noInterrupts();
  contadorPulsos = 0;
  interrupts();
  tInicioMedicion = tUltimaLectura = millis();

  abrirEvento(F("estacion"));
  Serial.print(F(",\"estacion\":"));
  Serial.print(destino + 1);
  Serial.print(F(",\"duracion\":"));
  Serial.print(DURACION_ESTACION / 1000);
  cerrarEvento();
  Serial.print(F("# Midiendo "));
  Serial.print(NOMBRE_ESTACION[destino]);
  Serial.println(F(" durante 30 s"));
  cambiarEstado(MIDIENDO);
}

void tomarLectura() {
  unsigned long ahora = millis();
  unsigned long transcurrido = ahora - tUltimaLectura;
  tUltimaLectura = ahora;

  if (destino == 0) {
    noInterrupts();
    unsigned long pulsos = contadorPulsos;
    contadorPulsos = 0;
    interrupts();
    rpm = (pulsos * 60000.0) / (float)transcurrido;   // 1 pulso por vuelta
    rpmValida = true;
    pruebaRpmPasada = (rpm >= rpmMin);
    medirRuido();
    uRpm.agregar(rpm);
    uRuido.agregar(ruido);
  }
  else if (destino == 1) {
    float v;
    vibracionValida = leerVibracionMax(300, v);
    if (vibracionValida) {
      vibracion = v;
      pruebaVibracionPasada = (vibracion <= vibracionMax);
      uVib.agregar(v);
    }
  }
  else {
    float h = HT.readHumidity();
    float t = HT.readTemperature();
    tempValida = !(isnan(t) || isnan(h));
    if (tempValida) {
      tempC = t;
      humedad = h;
      pruebaTempPasada = (tempC >= tempMin && tempC <= tempMax);
      pruebaHumPasada = (humedad >= humMin && humedad <= humMax);
      uTemp.agregar(t);
      uHum.agregar(h);
    }
  }

  enviarDatos();
}

void detallePrueba(const __FlashStringHelper* nombre, bool hay, float valor, int dec,
                   const __FlashStringHelper* limite, bool ok) {
  Serial.print(F("#    "));
  Serial.print(nombre);
  Serial.print(F(" = "));
  if (hay) Serial.print(valor, dec); else Serial.print(F("sin lecturas"));
  Serial.print(F("  (requerido "));
  Serial.print(limite);
  Serial.print(F(")  -> "));
  Serial.println(hay && ok ? F("OK") : F("FALLA"));
}

void imprimirDetalle() {
  if (destino == 0) {
    float r = uRpm.promedio(), s = uRuido.promedio();
    detallePrueba(F("RPM"), uRpm.hay(), r, 0, F(">= 2000"), r >= rpmMin);
    detallePrueba(F("Ruido dB"), uRuido.hay(), s, 1, F("<= 50"), s <= ruidoMax);
  } else if (destino == 1) {
    float v = uVib.promedio();
    detallePrueba(F("Vibracion g"), uVib.hay(), v, 2, F("<= 1.30"), v <= vibracionMax);
  } else {
    float t = uTemp.promedio(), h = uHum.promedio();
    detallePrueba(F("Temperatura C"), uTemp.hay(), t, 1, F("18 a 28"), t >= tempMin && t <= tempMax);
    detallePrueba(F("Humedad %"), uHum.hay(), h, 1, F("50 a 90"), h >= humMin && h <= humMax);
  }
}

void evaluarEstacion() {
  bool paso = false;
  bool hayLecturas;

  abrirEvento(F("fin_estacion"));
  Serial.print(F(",\"estacion\":"));
  Serial.print(destino + 1);

  if (destino == 0) {
    hayLecturas = uRpm.hay() && uRuido.hay();
    float r = uRpm.promedio(), s = uRuido.promedio();
    bool okRpm = r >= rpmMin, okRuido = s <= ruidoMax;
    paso = hayLecturas && okRpm && okRuido;
    if (hayLecturas && !soloMedir) { falloRpm = !okRpm; falloRuido = !okRuido; }
    Serial.print(F(",\"rpm\":"));   imprimirNumero(hayLecturas, r, 0);
    Serial.print(F(",\"ruido\":")); imprimirNumero(hayLecturas, s, 1);
  }
  else if (destino == 1) {
    hayLecturas = uVib.hay();
    float v = uVib.promedio();
    paso = hayLecturas && v <= vibracionMax;
    if (hayLecturas && !soloMedir) falloVib = !paso;
    Serial.print(F(",\"vibracion\":")); imprimirNumero(hayLecturas, v, 2);
  }
  else {
    hayLecturas = uTemp.hay();
    float t = uTemp.promedio(), h = uHum.promedio();
    bool okTemp = t >= tempMin && t <= tempMax, okHum = h >= humMin && h <= humMax;
    paso = hayLecturas && okTemp && okHum;
    if (hayLecturas && !soloMedir) { falloTemp = !okTemp; falloHum = !okHum; }
    Serial.print(F(",\"temp\":")); imprimirNumero(hayLecturas, t, 1);
    Serial.print(F(",\"hum\":"));  imprimirNumero(hayLecturas, h, 1);
  }
  Serial.print(F(",\"aprobada\":"));
  Serial.print(paso ? F("true") : F("false"));
  cerrarEvento();

  Serial.print(F("# "));
  Serial.print(NOMBRE_ESTACION[destino]);
  Serial.println(paso ? F(": APROBADA") : F(": RECHAZADA"));
  imprimirDetalle();

  if (soloMedir) {   // M1/M2/M3: sin PLC
    soloMedir = false;
    resultado = paso ? 1 : 2;
    cambiarEstado(DETENIDO);
    return;
  }

  if (!hayLecturas) {
    irAError(F("No llegaron lecturas validas del sensor de la estacion"));
    return;
  }

  if (!paso) {
    piezaAprobada = false;
    rele(OUT_FALLA, true);     // se queda encendida hasta que la garra termine
    Serial.println(F("# Falla: aviso al PLC, se saltan las estaciones restantes"));
    destino = 3;
  } else {
    destino++;
  }
  pulso(OUT_LISTA);            // el PLC apaga MEDIR y vuelve a arrancar la banda
  iniciarTramo();
}

void clasificar() {
  resultado = piezaAprobada ? 1 : 2;
  mostrarResultado(piezaAprobada);
  abrirEvento(F("resultado"));
  Serial.print(F(",\"aprobada\":"));
  Serial.print(piezaAprobada ? F("true") : F("false"));
  imprimirFallas();
  cerrarEvento();
  Serial.print(F("# RESULTADO pieza "));
  Serial.print(piezaNum);
  Serial.println(piezaAprobada ? F(": APROBADA") : F(": RECHAZADA"));

  cicloClasificacion(piezaAprobada ? 1 : 2);
  pulso(OUT_LISTA);            // el PLC apaga CLASIFICAR y reinicia su contador
  rele(OUT_FALLA, false);
  cambiarEstado(RETIRO);
}

// =====================================================================
// 11. COMANDOS SERIALES
// =====================================================================
bool enCiclo() {
  return estado == AVANZANDO || estado == ESPERA_MEDIR || estado == ESTABILIZANDO
      || estado == MIDIENDO || estado == ESPERA_CLASIFICAR || estado == RETIRO;
}

void mostrarAyuda() {
  Serial.println(F("# Comandos: START, STOP, RESET, DIST, M1, M2, M3, GARRA1, GARRA2, PROBAR, ENTRADAS, AYUDA"));
}

void probarReles() {
  Serial.println(F("# Probando relés hacia el PLC (revisa I:0/0, I:0/1 e I:0/3 en RSLogix)"));
  Serial.println(F("#   POSICION (pin 5 -> I:0/0)"));
  rele(OUT_POSICION, true); delay(1500); rele(OUT_POSICION, false); delay(500);
  Serial.println(F("#   LISTA (pin 6 -> I:0/1)"));
  rele(OUT_LISTA, true);    delay(1500); rele(OUT_LISTA, false);    delay(500);
  Serial.println(F("#   FALLA (pin 7 -> I:0/3)"));
  rele(OUT_FALLA, true);    delay(1500); rele(OUT_FALLA, false);    delay(500);
  resetPLC();
  Serial.println(F("# Prueba terminada"));
}

void leerComandos() {
  if (Serial.available() <= 0) return;
  String c = Serial.readStringUntil('\n');
  c.trim();
  c.toUpperCase();
  if (c.length() == 0) return;

  if (c == "START") {
    if (enCiclo()) Serial.println(F("# Ya hay un ciclo en curso"));
    else nuevaPieza();
  }
  else if (c == "STOP") {
    soloMedir = false;
    rele(OUT_FALLA, false);
    resetPLC();
    cambiarEstado(DETENIDO);
    eventoSimple(F("detenido"));
    Serial.println(F("# DETENIDO. Manda RESET para volver al modo automatico"));
  }
  else if (c == "RESET") {
    soloMedir = false;
    resultado = 0;
    apagarLeds();
    resetPLC();
    irAEsperando();
  }
  else if (c == "OK" || c == "FAIL") {
    if (enCiclo()) Serial.println(F("# Ignorado: hay un ciclo en curso"));
    else resultado = (c == "OK") ? 1 : 2;
  }
  else if (c == "DIST") {
    modoDistancia = !modoDistancia;
    Serial.println(modoDistancia ? F("# Distancia: ON") : F("# Distancia: OFF"));
  }
  else if (c == "ENTRADAS") {
    modoEntradas = !modoEntradas;
    Serial.println(modoEntradas ? F("# Entradas del PLC: ON") : F("# Entradas del PLC: OFF"));
  }
  else if (c == "PROBAR") {
    if (estado != DETENIDO) Serial.println(F("# Manda STOP primero"));
    else probarReles();
  }
  else if (c == "M1" || c == "M2" || c == "M3") {
    if (enCiclo()) { Serial.println(F("# Ignorado: hay un ciclo en curso")); return; }
    destino = c.charAt(1) - '1';
    soloMedir = true;
    iniciarMedicion();
  }
  else if (c == "GARRA1" || c == "GARRA2" || c == "C") {
    if (enCiclo()) { Serial.println(F("# Ignorado: hay un ciclo en curso")); return; }
    cicloClasificacion(c == "GARRA2" ? 2 : 1);
  }
  else if (c == "AYUDA" || c == "?") {
    mostrarAyuda();
  }
  else {
    Serial.print(F("# Comando desconocido: "));
    Serial.println(c);
  }
}

// =====================================================================
// 12. SETUP Y LOOP
// =====================================================================
void setup() {
  // Relés apagados ANTES de poner los pines como salida, para que no hagan clic al encender
  digitalWrite(OUT_POSICION, RELE_OFF);
  digitalWrite(OUT_LISTA, RELE_OFF);
  digitalWrite(OUT_FALLA, RELE_OFF);
  pinMode(OUT_POSICION, OUTPUT);
  pinMode(OUT_LISTA, OUTPUT);
  pinMode(OUT_FALLA, OUTPUT);
  pinMode(IN_MEDIR, INPUT_PULLUP);
  pinMode(IN_CLASIFICAR, INPUT_PULLUP);

  Serial.begin(9600);
  Serial.setTimeout(50);
  HT.begin();

  pinMode(LED_ROJO, OUTPUT);
  pinMode(LED_VERDE, OUTPUT);
  pinMode(PIN_IR_RPM, INPUT);
  pinMode(PIN_TRIG, OUTPUT);
  pinMode(PIN_ECHO, INPUT);

  Wire.begin();
  Wire.beginTransmission(MPU_ADDR);
  Wire.write(0x6B);
  Wire.write(0);
  Wire.endTransmission(true);

  // Garra a reposo, un servo a la vez
  for (int i = 0; i < N_SERVOS; i++) {
    servos[i].write(angulosActuales[i]);
    servos[i].attach(PINES_SERVO[i]);
    delay(400);
  }
  delay(300);
  for (int i = 0; i < N_SERVOS; i++) servos[i].detach();

  apagarLeds();
  digitalWrite(LED_VERDE, HIGH); delay(300); digitalWrite(LED_VERDE, LOW);
  digitalWrite(LED_ROJO, HIGH);  delay(300); digitalWrite(LED_ROJO, LOW);

  attachInterrupt(digitalPinToInterrupt(PIN_IR_RPM), contarPulso, FALLING);

  Serial.println(F("# === Linea de pruebas lista (modo PLC) ==="));
  mostrarAyuda();
  resetPLC();
  irAEsperando();
}

void loop() {
  leerComandos();
  unsigned long ahora = millis();

  switch (estado) {
    case ESPERANDO:
      if (ahora - tUltimaDistancia >= 100) {
        tUltimaDistancia = ahora;
        distanciaActual = leerDistancia();
        if (enZonaEntrada(distanciaActual)) {
          eventoSimple(F("detectada"));
          Serial.println(F("# Pieza detectada en la entrada"));
          lecturasFuera = 0;
          cambiarEstado(CONFIRMANDO);
        }
      }
      break;

    case CONFIRMANDO:
      if (ahora - tUltimaDistancia >= 100) {
        tUltimaDistancia = ahora;
        distanciaActual = leerDistancia();
        if (enZonaEntrada(distanciaActual)) {
          lecturasFuera = 0;
        } else if (++lecturasFuera >= LECTURAS_PARA_CANCELAR) {
          Serial.println(F("# La pieza se retiro de la entrada"));
          irAEsperando();
          break;
        }
      }
      if (ahora - tInicioEstado >= T_CONFIRMAR_ENTRADA) nuevaPieza();
      break;

    case AVANZANDO: {
      // El PLC mueve la banda; el Arduino solo avisa cuando la pieza llega
      float objetivo = (destino < 3) ? DIST_ESTACION[destino] : DIST_GARRA;
      distanciaActual = leerDistancia();
      if (distanciaActual <= objetivo) {
        if (++confirmaciones >= 2) {
          pulso(OUT_POSICION);   // el PLC detiene la banda
          if (destino < 3) {
            Serial.println(F("# Pieza en la estacion, esperando MEDIR del PLC"));
            cambiarEstado(ESPERA_MEDIR);
          } else {
            Serial.println(F("# Pieza en la garra, esperando CLASIFICAR del PLC"));
            cambiarEstado(ESPERA_CLASIFICAR);
          }
          break;
        }
      } else {
        confirmaciones = 0;
      }
      if (millis() - tInicioEstado > T_MAX_TRAMO) {
        if (destino < 3) irAError(F("La pieza no llego a la estacion (revisa que el PLC arranque la banda)"));
        else irAError(F("La pieza no llego a la garra (revisa que el PLC arranque la banda)"));
      }
      break;
    }

    case ESPERA_MEDIR:
      if (entradaPLC(IN_MEDIR)) cambiarEstado(ESTABILIZANDO);
      else if (ahora - tInicioEstado > T_ESPERA_PLC) irAError(F("El PLC no mando la orden MEDIR"));
      break;

    case ESTABILIZANDO:
      if (ahora - tInicioEstado >= T_ESTABILIZAR) iniciarMedicion();
      break;

    case MIDIENDO:
      if (ahora - tUltimaLectura >= INTERVALO_LECTURA) tomarLectura();
      if (millis() - tInicioMedicion >= DURACION_ESTACION) evaluarEstacion();
      break;

    case ESPERA_CLASIFICAR:
      if (entradaPLC(IN_CLASIFICAR)) clasificar();
      else if (ahora - tInicioEstado > T_ESPERA_PLC) irAError(F("El PLC no mando la orden CLASIFICAR"));
      break;

    case RETIRO:
      if (ahora - tUltimaDistancia >= 100) {
        tUltimaDistancia = ahora;
        distanciaActual = leerDistancia();
        if (distanciaActual > DIST_ESTACION[2]) {
          Serial.println(F("# Banda libre"));
          irAEsperando();
        } else if (ahora - tInicioEstado > T_RETIRO) {
          irAError(F("La garra no retiro la pieza"));
        }
      }
      break;

    case DETENIDO:
    case ERROR_LINEA:
      break;
  }

  actualizarLeds();

  if (modoDistancia && millis() - tUltimoPrintDist >= 300) {
    tUltimoPrintDist = millis();
    float d = (estado == AVANZANDO) ? distanciaActual : leerDistancia();
    Serial.print(F("# dist = "));
    if (d >= SIN_LECTURA) Serial.println(F("sin lectura"));
    else { Serial.print(d, 1); Serial.println(F(" cm")); }
  }

  if (modoEntradas && millis() - tUltimoPrintEntradas >= 500) {
    tUltimoPrintEntradas = millis();
    Serial.print(F("# MEDIR (A0) = "));
    Serial.print(digitalRead(IN_MEDIR) == LOW ? F("ON") : F("off"));
    Serial.print(F("   CLASIFICAR (A3) = "));
    Serial.println(digitalRead(IN_CLASIFICAR) == LOW ? F("ON") : F("off"));
  }
}
