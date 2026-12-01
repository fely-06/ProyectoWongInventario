/*
  pruebasArduinoGarra
  -------------------
  Línea de pruebas automática solo con Arduino (fase previa al PLC).

  Flujo de cada pieza:
    1. ESPERANDO   : la banda está detenida. El ultrasónico (al final de la banda, mirando
                     hacia la entrada) ve la pieza en la zona de entrada.
    2. ARRANCANDO  : si la pieza sigue ahí 2 s, la banda arranca.
    3. AVANZANDO   : la banda corre hasta que la distancia llega a la de la estación y frena.
    4. MIDIENDO    : con la banda detenida se mide 30 s SOLO lo de esa estación:
                       Estación 1 -> RPM (IR) y ruido (micrófono)
                       Estación 2 -> vibración (MPU6050)
                       Estación 3 -> temperatura y humedad (DHT11)
                     Se evalúa con el promedio de las últimas 5 lecturas (igual que la app).
                     Si una estación falla, se saltan las demás y la pieza va directo a la garra.
    5. CLASIFICANDO: la banda llega a la garra, se detiene y la garra deja la pieza en
                     el recipiente 1 (APROBADA) o en el recipiente 2 (RECHAZADA).
    6. RETIRO      : se espera a que la banda quede libre y se vuelve a ESPERANDO.

  Lo que se manda por serial (la app ProyectoWong lo lee):
    {"pieza":1,"estacion":1,"rpm":...}        una lectura por segundo (mismo formato que SCOPY)
    {"evento":"estacion","pieza":1,...}       avisos de en qué va la línea
    {"error":"..."}                           la línea se detuvo por un problema
    # texto                                   mensajes para el monitor serial (la app los ignora)

  Comandos por el monitor serial (9600 baudios, con "Nueva línea"):
    START   inicia un ciclo ahora mismo (sin esperar al ultrasónico)
    STOP    detiene la banda y el ciclo (modo DETENIDO, para calibrar)
    RESET   apaga LEDs y vuelve a ESPERANDO (modo automático)
    DIST    activa/desactiva la impresión continua de la distancia (para calibrar)
    MOTOR   prende/apaga la banda a mano (solo en DETENIDO)
    M1 M2 M3      mide una estación en el lugar, sin mover la banda
    GARRA1 GARRA2 (o C) hace el ciclo de la garra hacia el recipiente 1 o 2
    AYUDA   muestra esta lista
*/

#include <DHT.h>
#include <Wire.h>
#include <Servo.h>

// =====================================================================
// 1. PINES (Arduino UNO)
// =====================================================================
// Sensores de prueba (los mismos de SCOPY)
const int PIN_DHT    = 2;    // DHT11            -> estación 3
const int PIN_IR_RPM = 3;    // IR tacómetro     -> estación 1 (interrupción INT1)
const int PIN_RUIDO  = A1;   // RQ-S001 (AO)     -> estación 1
const int MPU_ADDR   = 0x68; // MPU6050 en A4 (SDA) y A5 (SCL) -> estación 2
const int LED_VERDE  = 10;
const int LED_ROJO   = 11;

// Banda con L298N (los mismos pines de tu código de la banda)
const int PIN_IN1 = 6;
const int PIN_IN2 = 7;
const int PIN_ENA = 5;       // PWM (velocidad)

// Ultrasónico HC-SR04, al final de la banda mirando hacia la entrada
const int PIN_TRIG = 13;
const int PIN_ECHO = A2;

// Garra: CAMBIARON de pin porque el 3, 5 y 6 ya los usan el IR y la banda
const int PIN_GARRA  = 9;
const int PIN_MUNECA = 8;
const int PIN_CODO   = 4;
const int PIN_BASE   = 12;

// =====================================================================
// 2. CALIBRACIÓN DE LA BANDA (ajusta con el comando DIST)
// =====================================================================
// Distancias en cm medidas desde el ultrasónico hasta la pieza.
// Pon la pieza en cada lugar, manda DIST y copia aquí el valor que salga.
// Medidas reales: entrada 47, estación 1 a 41, estación 2 a 37, estación 3 a 22, garra a 6.
const float DIST_ENTRADA_MIN = 43.0;              // zona donde se coloca la pieza (47 ± 4)
const float DIST_ENTRADA_MAX = 51.0;
const int   LECTURAS_PARA_CANCELAR = 10;          // 10 lecturas seguidas sin ver la pieza (~1 s) = se retiró
const float DIST_ESTACION[3] = {44.5, 38.1, 20.2}; // estación 1, 2 y 3
const float DIST_GARRA       = 5.2;               // donde la garra la recoge

const int  VEL_NORMAL = 200;          // PWM 0-255. Si el motor no arranca, súbelo.
const bool USAR_FRENO = true;         // frenado corto del L298N para parar más exacto

const unsigned long T_ARRANQUE    = 2000;   // pieza quieta en la entrada antes de arrancar
const unsigned long T_ESTABILIZAR = 800;    // espera tras frenar antes de medir
const unsigned long T_MAX_TRAMO   = 15000;  // si no llega a la estación en este tiempo -> error
const unsigned long T_RETIRO      = 5000;   // tiempo para que la garra libere la banda
const float SIN_LECTURA = 999.0;            // el ultrasónico no vio nada

// =====================================================================
// 3. PRUEBAS (los mismos límites de SCOPY y de la app)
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

// Calibración del micrófono (igual que SCOPY)
const unsigned long ventanaRuidoMs = 50;
const int muestrasRuido = 5;
const float ppReferencia = 10.0;
const float dbReferencia = 40.0;

// IR del tacómetro
const unsigned long antiReboteUs = 2000;

// =====================================================================
// 4. POSICIONES DE LA GARRA (las que calibraste) {garra, muñeca, codo, base}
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

enum Estado { ESPERANDO, ARRANCANDO, AVANZANDO, ESTABILIZANDO, MIDIENDO,
              CLASIFICANDO, RETIRO, DETENIDO, ERROR_LINEA };
Estado estado = ESPERANDO;

unsigned long tInicioEstado = 0;
unsigned long tUltimaDistancia = 0;
unsigned long tUltimoPrintDist = 0;
float distanciaActual = SIN_LECTURA;
bool  modoDistancia = false;
bool  motorManual = false;

int  piezaNum = 0;
int  destino = 0;           // 0,1,2 = estaciones; 3 = garra
int  confirmaciones = 0;
int  lecturasFuera = 0;     // lecturas seguidas sin ver la pieza en la entrada
bool piezaAprobada = true;
bool soloMedir = false;     // comandos M1/M2/M3: medir sin mover la banda
int  resultado = 0;         // 0 = sin resultado, 1 = aprobada, 2 = rechazada

// Pruebas que fallaron en la pieza actual (ids que usa la app para el scrap)
bool falloRpm, falloRuido, falloVib, falloTemp, falloHum;

// Últimas lecturas de la estación, para sacar el promedio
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

// Última lectura (para el JSON, igual que SCOPY)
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
// 6. SENSORES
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
  unsigned long us = pulseIn(PIN_ECHO, HIGH, 12000UL);   // ~2 m máximo
  if (us == 0) return SIN_LECTURA;
  return us * 0.0343 / 2.0;
}

// Mediana de 3 lecturas: elimina lecturas sueltas falsas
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

// Toma la mayor magnitud de aceleración durante una ventana (más sensible que 1 sola muestra)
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
// 7. BANDA
// =====================================================================
void motorAvanzar(int velocidad) {
  digitalWrite(PIN_IN1, HIGH);
  digitalWrite(PIN_IN2, LOW);
  analogWrite(PIN_ENA, velocidad);
}

void motorDetener() {
  if (USAR_FRENO) {
    digitalWrite(PIN_IN1, HIGH);   // IN1 = IN2 -> el L298N frena el motor
    digitalWrite(PIN_IN2, HIGH);
    analogWrite(PIN_ENA, 255);
    delay(80);
  }
  analogWrite(PIN_ENA, 0);
  digitalWrite(PIN_IN1, HIGH);
  digitalWrite(PIN_IN2, LOW);
  motorManual = false;
}

// =====================================================================
// 8. GARRA (tu ciclo de la letra 'c', sin la pregunta por serial)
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
  // Se conectan uno por uno para no pedir mucha corriente de golpe al Arduino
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
    case ARRANCANDO: case AVANZANDO: case ESTABILIZANDO: case MIDIENDO:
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

// Una lectura (mismo formato que SCOPY + pieza y estación)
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

// Inicio de un evento: {"evento":"nombre","pieza":N   (se cierra con cerrarEvento)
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
  eventoSimple(F("listo"));
  Serial.println(F("# Esperando pieza en la entrada"));
}

void irAError(const __FlashStringHelper* mensaje) {
  motorDetener();
  Serial.print(F("# ERROR: "));
  Serial.println(mensaje);
  enviarError(mensaje);
  resultado = 2;
  cambiarEstado(ERROR_LINEA);
}

void iniciarTramo() {
  confirmaciones = 0;
  eventoConEstacion(F("avanzando"), destino + 1);   // 4 = hacia la garra
  if (destino < 3) {
    Serial.print(F("# Avanzando a la "));
    Serial.println(NOMBRE_ESTACION[destino]);
  } else {
    Serial.println(F("# Avanzando a la garra"));
  }
  cambiarEstado(AVANZANDO);
}

void nuevaPieza() {
  piezaNum++;
  piezaAprobada = true;
  falloRpm = falloRuido = falloVib = falloTemp = falloHum = false;
  soloMedir = false;
  resultado = 0;
  destino = 0;
  eventoSimple(F("pieza"));
  Serial.print(F("# ===== Pieza "));
  Serial.print(piezaNum);
  Serial.println(F(" ====="));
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

// Una lectura de la estación actual (se llama 1 vez por segundo)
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

// Una línea por prueba de la estación: promedio de las últimas 5, límite y si pasó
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

  // Comandos M1/M2/M3: solo se mide, la banda no se mueve
  if (soloMedir) {
    soloMedir = false;
    resultado = paso ? 1 : 2;
    cambiarEstado(DETENIDO);
    return;
  }

  // Sin lecturas es falla del sensor, no de la pieza: se detiene la línea para revisarlo
  if (!hayLecturas) {
    irAError(F("No llegaron lecturas validas del sensor de la estacion"));
    return;
  }

  if (!paso) {
    piezaAprobada = false;
    Serial.println(F("# Falla: se saltan las estaciones restantes"));
    destino = 3;
  } else {
    destino++;   // después de la estación 3, destino = 3 (garra)
  }
  iniciarTramo();
}

// =====================================================================
// 11. COMANDOS SERIALES
// =====================================================================
bool enCiclo() {
  return estado == ARRANCANDO || estado == AVANZANDO || estado == ESTABILIZANDO
      || estado == MIDIENDO || estado == CLASIFICANDO || estado == RETIRO;
}

void mostrarAyuda() {
  Serial.println(F("# Comandos: START, STOP, RESET, DIST, MOTOR, M1, M2, M3, GARRA1, GARRA2, AYUDA"));
}

void leerComandos() {
  if (Serial.available() <= 0) return;
  String c = Serial.readStringUntil('\n');
  c.trim();
  c.toUpperCase();
  if (c.length() == 0) return;

  if (c == "START") {
    if (enCiclo() && estado != ARRANCANDO) Serial.println(F("# Ya hay un ciclo en curso"));
    else nuevaPieza();
  }
  else if (c == "STOP") {
    motorDetener();
    soloMedir = false;
    cambiarEstado(DETENIDO);
    eventoSimple(F("detenido"));
    Serial.println(F("# DETENIDO. Manda RESET para volver al modo automatico"));
  }
  else if (c == "RESET") {
    motorDetener();
    soloMedir = false;
    resultado = 0;
    apagarLeds();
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
  else if (c == "MOTOR") {
    if (estado != DETENIDO) Serial.println(F("# Manda STOP primero"));
    else if (motorManual) { motorDetener(); Serial.println(F("# Banda apagada")); }
    else { motorAvanzar(VEL_NORMAL); motorManual = true; Serial.println(F("# Banda encendida")); }
  }
  else if (c == "M1" || c == "M2" || c == "M3") {
    if (enCiclo()) { Serial.println(F("# Ignorado: hay un ciclo en curso")); return; }
    motorDetener();
    destino = c.charAt(1) - '1';
    soloMedir = true;
    iniciarMedicion();
  }
  else if (c == "GARRA1" || c == "GARRA2" || c == "C") {
    if (enCiclo()) { Serial.println(F("# Ignorado: hay un ciclo en curso")); return; }
    motorDetener();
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
  Serial.begin(9600);
  Serial.setTimeout(50);
  HT.begin();

  pinMode(LED_ROJO, OUTPUT);
  pinMode(LED_VERDE, OUTPUT);
  pinMode(PIN_IR_RPM, INPUT);
  pinMode(PIN_TRIG, OUTPUT);
  pinMode(PIN_ECHO, INPUT);
  pinMode(PIN_IN1, OUTPUT);
  pinMode(PIN_IN2, OUTPUT);
  pinMode(PIN_ENA, OUTPUT);
  analogWrite(PIN_ENA, 0);
  digitalWrite(PIN_IN1, HIGH);
  digitalWrite(PIN_IN2, LOW);

  // Despertar el MPU6050
  Wire.begin();
  Wire.beginTransmission(MPU_ADDR);
  Wire.write(0x6B);
  Wire.write(0);
  Wire.endTransmission(true);

  // Garra a reposo, un servo a la vez: los servos se alimentan del Arduino (sensor shield)
  // y si arrancan los 4 juntos el pico de corriente puede reiniciar la placa
  for (int i = 0; i < N_SERVOS; i++) {
    servos[i].write(angulosActuales[i]);   // fija el ángulo antes de conectar, para que no brinque
    servos[i].attach(PINES_SERVO[i]);
    delay(400);
  }
  delay(300);
  for (int i = 0; i < N_SERVOS; i++) servos[i].detach();

  // Autoprueba de LEDs
  apagarLeds();
  digitalWrite(LED_VERDE, HIGH); delay(300); digitalWrite(LED_VERDE, LOW);
  digitalWrite(LED_ROJO, HIGH);  delay(300); digitalWrite(LED_ROJO, LOW);

  attachInterrupt(digitalPinToInterrupt(PIN_IR_RPM), contarPulso, FALLING);

  Serial.println(F("# === Linea de pruebas lista ==="));
  mostrarAyuda();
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
          Serial.println(F("# Pieza detectada en la entrada, la banda arranca en 2 s"));
          lecturasFuera = 0;
          cambiarEstado(ARRANCANDO);
        }
      }
      break;

    case ARRANCANDO:
      if (ahora - tUltimaDistancia >= 100) {
        tUltimaDistancia = ahora;
        distanciaActual = leerDistancia();
        // El ultrasónico a veces da lecturas sueltas fuera de rango (la mano, un borde de la pieza):
        // solo se cancela si la pieza no se ve durante ~1 s seguido.
        if (enZonaEntrada(distanciaActual)) {
          lecturasFuera = 0;
        } else if (++lecturasFuera >= LECTURAS_PARA_CANCELAR) {
          Serial.print(F("# La pieza se retiro antes de arrancar (ultima distancia: "));
          if (distanciaActual >= SIN_LECTURA) Serial.print(F("sin lectura"));
          else Serial.print(distanciaActual, 1);
          Serial.println(F(" cm)"));
          irAEsperando();
          break;
        }
      }
      if (ahora - tInicioEstado >= T_ARRANQUE) nuevaPieza();
      break;

    case AVANZANDO: {
      float objetivo = (destino < 3) ? DIST_ESTACION[destino] : DIST_GARRA;
      distanciaActual = leerDistancia();
      if (distanciaActual <= objetivo) {
        // 2 lecturas seguidas dentro del destino para no frenar por una lectura falsa
        if (++confirmaciones >= 2) {
          motorDetener();
          cambiarEstado(destino < 3 ? ESTABILIZANDO : CLASIFICANDO);
          break;
        }
      } else {
        confirmaciones = 0;
        motorAvanzar(VEL_NORMAL);
      }
      if (millis() - tInicioEstado > T_MAX_TRAMO) {
        if (destino < 3) irAError(F("La pieza no llego a la estacion"));
        else irAError(F("La pieza no llego a la garra"));
      }
      break;
    }

    case ESTABILIZANDO:
      if (ahora - tInicioEstado >= T_ESTABILIZAR) iniciarMedicion();
      break;

    case MIDIENDO:
      if (ahora - tUltimaLectura >= INTERVALO_LECTURA) tomarLectura();
      if (millis() - tInicioMedicion >= DURACION_ESTACION) evaluarEstacion();
      break;

    case CLASIFICANDO:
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
      cicloClasificacion(piezaAprobada ? 1 : 2);   // bloquea unos segundos, la banda está parada
      cambiarEstado(RETIRO);
      break;

    case RETIRO:
      if (ahora - tUltimaDistancia >= 100) {
        tUltimaDistancia = ahora;
        distanciaActual = leerDistancia();
        // Libre = no hay nada más cerca que la estación 3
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
}
