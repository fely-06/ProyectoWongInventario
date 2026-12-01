#include <Servo.h>

// ==========================================
// CALIBRACIÓN DE LA GARRA
// Monitor serial a 9600 baudios. Comandos (una letra o número):
//   c  -> ciclo completo de clasificación
//   t  -> prueba los 4 servos uno por uno
//   1  -> prueba solo la garra  (pin 9)
//   2  -> prueba solo la muñeca (pin 8)
//   3  -> prueba solo el codo   (pin 4)
//   4  -> prueba solo la base   (pin 12)
//   g120 / m130 / k40 / b90 -> mueve garra / muñeca / codo / base a ese ángulo
//   s  -> suelta todos los servos
// Usa "Nueva línea" en el monitor serial.
// ==========================================

// ==========================================
// 1. PINES (los mismos que pruebasArduinoGarra)
// ==========================================
const int PIN_GARRA  = 9;
const int PIN_MUNECA = 8;
const int PIN_CODO   = 4;
const int PIN_BASE   = 12;

const int PINES[] = {PIN_GARRA, PIN_MUNECA, PIN_CODO, PIN_BASE};
const char* NOMBRES[] = {"garra", "muneca", "codo", "base"};
const int N = 4;

Servo servos[N];

// Ángulos actuales {garra, muneca, codo, base}
int angulosActuales[4] = {90, 90, 90, 90};

// ==========================================
// 2. POSICIONES {garra, muñeca, codo, base}
// ==========================================
int POS_REPOSO[4]      = {90, 90, 90, 90};    // Posición de espera
int POS_RECOGER[4]     = {120, 130, 40, 90};  // Garra abierta sobre el objeto
int POS_AGARRAR[4]     = {90,  180, 40, 90};  // Garra se cierra
int POS_LEVANTAR[4]    = {90,  130, 40, 90};  // Muñeca levanta, codo quieto
int POS_DEPOSITAR_1[4] = {120, 180, 40, 60};  // Recipiente 1 (base a la izquierda)
int POS_DEPOSITAR_2[4] = {120, 180, 40, 120}; // Recipiente 2 (base a la derecha)

// ==========================================
// 3. MOVIMIENTO
// ==========================================
void moverSuave(Servo &s, int desde, int hasta) {
  if (desde == hasta) return;
  int paso = (hasta > desde) ? 1 : -1;
  for (int p = desde; p != hasta; p += paso) {
    s.write(p);
    delay(15);
  }
  s.write(hasta);
}

// Conecta los servos uno por uno (si se conectan los 4 juntos,
// el pico de corriente puede reiniciar el Arduino)
void conectarServos() {
  for (int i = 0; i < N; i++) {
    if (!servos[i].attached()) {
      servos[i].write(angulosActuales[i]);   // fija el ángulo antes, para que no brinque
      servos[i].attach(PINES[i]);
      delay(150);
    }
  }
}

void desconectarServos() {
  for (int i = 0; i < N; i++) servos[i].detach();
}

void moverABrazo(int objetivo[4]) {
  conectarServos();
  int orden[] = {3, 2, 1, 0};   // base -> codo -> muñeca -> garra
  for (int j = 0; j < 4; j++) {
    int i = orden[j];
    moverSuave(servos[i], angulosActuales[i], objetivo[i]);
    angulosActuales[i] = objetivo[i];
    delay(100);
  }
}

// Mueve un solo servo: 90 -> 90+r -> 90-r -> 90
void probarServo(int i) {
  Serial.print("Probando pin ");
  Serial.print(PINES[i]);
  Serial.print(" (");
  Serial.print(NOMBRES[i]);
  Serial.println(")");

  int r = (i == 0) ? 40 : 30;   // la garra con un rango un poco mayor
  servos[i].write(90);
  servos[i].attach(PINES[i]);
  delay(500);
  moverSuave(servos[i], 90, 90 + r);
  delay(500);
  moverSuave(servos[i], 90 + r, 90 - r);
  delay(500);
  moverSuave(servos[i], 90 - r, 90);
  delay(500);
  servos[i].detach();
  angulosActuales[i] = 90;
  Serial.println("Listo.\n");
}

// ==========================================
// 4. CICLO DE CLASIFICACIÓN
// ==========================================
int detectarProducto() {
  Serial.println("  -> Escribe '1' (recipiente 1) o '2' (recipiente 2) en 3 seg:");
  unsigned long inicio = millis();
  while (millis() - inicio < 3000) {
    if (Serial.available()) {
      char c = Serial.read();
      if (c == '1') return 1;
      if (c == '2') return 2;
    }
  }
  Serial.println("  -> Sin respuesta. Usando recipiente 1.");
  return 1;
}

void cicloClasificacion() {
  Serial.println("\n--- Iniciando ciclo de clasificacion ---");

  Serial.println("  -> Abriendo garra sobre el objeto...");
  moverABrazo(POS_RECOGER);
  delay(500);

  Serial.println("  -> Agarrando...");
  moverABrazo(POS_AGARRAR);
  delay(500);

  Serial.println("  -> Levantando...");
  moverABrazo(POS_LEVANTAR);
  delay(500);

  if (detectarProducto() == 1) {
    Serial.println("  -> Recipiente 1...");
    moverABrazo(POS_DEPOSITAR_1);
  } else {
    Serial.println("  -> Recipiente 2...");
    moverABrazo(POS_DEPOSITAR_2);
  }
  delay(800);

  Serial.println("  -> Volviendo a reposo...");
  moverABrazo(POS_REPOSO);
  desconectarServos();

  Serial.println("--- Ciclo finalizado ---\n");
}

// ==========================================
// 5. SETUP Y LOOP
// ==========================================
void setup() {
  Serial.begin(9600);

  // Lleva los servos a reposo, uno por uno
  conectarServos();
  delay(800);
  desconectarServos();

  Serial.println("=== Brazo clasificador listo ===");
  Serial.setTimeout(50);
  Serial.println("Comandos: 'c' ciclo, 't' probar todos, '1' garra, '2' muneca, '3' codo, '4' base");
  Serial.println("Angulo exacto: g120 (garra), m130 (muneca), k40 (codo), b90 (base). 's' suelta los servos");
}

// Mueve un servo a un ángulo y lo deja conectado (para ver dónde topa)
void moverAAngulo(int i, int angulo) {
  angulo = constrain(angulo, 0, 180);
  if (!servos[i].attached()) {
    servos[i].write(angulosActuales[i]);
    servos[i].attach(PINES[i]);
    delay(150);
  }
  moverSuave(servos[i], angulosActuales[i], angulo);
  angulosActuales[i] = angulo;
  Serial.print(NOMBRES[i]);
  Serial.print(" -> ");
  Serial.println(angulo);
}

void loop() {
  if (!Serial.available()) return;
  String linea = Serial.readStringUntil('\n');
  linea.trim();
  linea.toLowerCase();
  if (linea.length() == 0) return;
  char c = linea.charAt(0);

  // Ángulo exacto: g120 (garra), m130 (muñeca), k40 (codo), b90 (base)
  if (linea.length() > 1 && (c == 'g' || c == 'm' || c == 'k' || c == 'b')) {
    int i = (c == 'g') ? 0 : (c == 'm') ? 1 : (c == 'k') ? 2 : 3;
    moverAAngulo(i, linea.substring(1).toInt());
  }
  else if (linea == "s") {
    desconectarServos();
    Serial.println("Servos sueltos");
  }
  else if (c == 'c') {
    cicloClasificacion();
  }
  else if (c == 't') {
    for (int i = 0; i < N; i++) {
      probarServo(i);
      delay(500);
    }
  }
  else if (c >= '1' && c <= '4') {
    probarServo(c - '1');   // 1=garra, 2=muneca, 3=codo, 4=base
  }
}
