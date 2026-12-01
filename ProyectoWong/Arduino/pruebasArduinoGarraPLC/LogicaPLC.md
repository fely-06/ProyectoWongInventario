# Lógica del PLC (MicroLogix 1000 · 1761-L16BBB)

Programa en escalera para usar con `pruebasArduinoGarraPLC.ino`.
Se captura en **RSLogix 500** o **RSLogix Micro Starter Lite**: al crear el proyecto elige el procesador **MicroLogix 1000** (1761-L16BBB).
Para comunicarte usa el cable **1761-CBL-PM02** (si tu computadora no tiene puerto COM, con un adaptador USB-serial) y el driver **DF1** en RSLinx.

## Direcciones

| Dirección | Nombre | Qué es |
|---|---|---|
| I:0/0 | POSICION | Arduino avisa: la pieza llegó a la entrada, a una estación o a la garra (pulso 0.5 s) |
| I:0/1 | LISTA | Arduino avisa: terminó de medir, o la garra terminó (pulso 0.5 s) |
| I:0/3 | FALLA | Arduino avisa: la pieza falló (se queda encendida hasta que la garra termina) |
| O:0/2 | MOTOR | Relé de 24 V canal 1: prende la banda |
| O:0/3 | MEDIR | Relé de 24 V canal 2: le dice al Arduino que mida |
| O:0/4 | CLASIFICAR | Relé de 24 V canal 3: le dice al Arduino que mueva la garra |
| B3:0/0 | — | Memoria del OSR de POSICION |
| B3:0/1 | — | Memoria del OSR de LISTA |
| B3:0/2 | PIEZA_FALLO | La pieza actual falló una estación |
| B3:0/3 | ESPERA_ARRANQUE | Hay pieza en la entrada, contando los 2 s |
| B3:0/4 | P_POSICION | Pulso de un ciclo de scan cuando llega POSICION |
| B3:0/5 | P_LISTA | Pulso de un ciclo de scan cuando llega LISTA |
| T4:0 | ARRANQUE | Espera 2 s antes de arrancar la banda (base 0.01, PRE 200) |
| T4:1 | VIGILANCIA | Si la banda corre 25 s sin llegar a ningún lado, se detiene (base 0.01, PRE 2500) |
| C5:0 | POSICIONES | Cuenta en qué punto va la pieza (PRE 5) |

**Qué significa el contador C5:0.ACC**

| ACC | La pieza está en |
|---|---|
| 0 | Nada en la línea |
| 1 | Entrada |
| 2 | Estación 1 (RPM y ruido) |
| 3 | Estación 2 (vibración) |
| 4 | Estación 3 (temperatura y humedad) |
| 5 | Garra |

**RESET de la línea:** si POSICION, LISTA y FALLA llegan encendidas al mismo tiempo, es la señal de RESET que manda el Arduino. Lo hace al encender, con los comandos RESET o STOP, y cuando hay un error.

## Escalones (rungs)

`XIC` = contacto normalmente abierto · `OSR` = flanco de subida · `OTE` = bobina · `OTL`/`OTU` = enclavar/desenclavar · `|` = rama en paralelo

| # | Condiciones | Salidas | Para qué |
|---|---|---|---|
| 0 | `XIC I:0/0` `OSR B3:0/0` | `OTE B3:0/4` | Pulso cuando llega POSICION |
| 1 | `XIC I:0/1` `OSR B3:0/1` | `OTE B3:0/5` | Pulso cuando llega LISTA |
| 2 | `XIC B3:0/4` | `CTU C5:0` (PRE 5) | Cuenta en qué punto va la pieza |
| 3 | `XIC B3:0/4` `EQU C5:0.ACC 1` | `OTL B3:0/3` | Pieza en la entrada: empieza a contar el arranque |
| 4 | `XIC B3:0/3` | `TON T4:0` (0.01, PRE 200) | Espera 2 s |
| 5 | `XIC T4:0/DN` | `OTL O:0/2` · `OTU B3:0/3` | Arranca la banda |
| 6 | `XIC B3:0/4` `GEQ C5:0.ACC 2` | `OTU O:0/2` · `OTU B3:0/3` | Llegó a una estación o a la garra: detiene la banda |
| 7 | `XIC B3:0/4` `GEQ C5:0.ACC 2` `LEQ C5:0.ACC 4` | `OTL O:0/3` | En una estación: ordena MEDIR |
| 8 | `XIC B3:0/4` `EQU C5:0.ACC 5` | `OTL O:0/4` | En la garra: ordena CLASIFICAR |
| 9 | `XIC B3:0/5` `XIC O:0/3` `XIC I:0/3` | `OTL B3:0/2` · `MOV 4 C5:0.ACC` | La estación falló: salta directo a la garra (el siguiente POSICION será 5) |
| 10 | `XIC B3:0/5` `XIC O:0/3` | `OTU O:0/3` · `OTL O:0/2` | Terminó de medir: apaga MEDIR y vuelve a arrancar la banda |
| 11 | `XIC B3:0/5` `XIC O:0/4` | `OTU O:0/4` · `OTU B3:0/2` · `RES C5:0` | La garra terminó: listo para la siguiente pieza |
| 12 | `XIC O:0/2` | `TON T4:1` (0.01, PRE 2500) | Vigila que la banda no corra de más |
| 13 | `XIC S:1/15` **\|** `XIC I:0/0` `XIC I:0/1` `XIC I:0/3` **\|** `XIC T4:1/DN` | `OTU O:0/2` · `OTU O:0/3` · `OTU O:0/4` · `OTU B3:0/2` · `OTU B3:0/3` · `RES C5:0` | RESET: al encender el PLC, por señal del Arduino o si la banda corrió de más |

Notas:
- El orden importa. El escalón 9 va **antes** del 10, porque el 10 apaga MEDIR. El 13 va **al final**, para que el RESET gane sobre todo lo demás.
- `S:1/15` es el bit de "primer escaneo" (*first pass*): solo está encendido en el primer ciclo después de pasar a RUN.
- En los escalones con varias salidas, pon las salidas en ramas paralelas.

## Secuencia de una pieza

1. Pieza en la entrada → POSICION (ACC = 1) → T4:0 cuenta 2 s → **MOTOR ON**.
2. Llega a la estación 1 → POSICION (ACC = 2) → **MOTOR OFF**, **MEDIR ON**.
3. El Arduino mide 30 s → LISTA → **MEDIR OFF**, **MOTOR ON**.
   - Si además FALLA está encendida, ACC pasa a 4 y la siguiente parada será la garra.
4. Igual en las estaciones 2 (ACC = 3) y 3 (ACC = 4).
5. Llega a la garra → POSICION (ACC = 5) → **MOTOR OFF**, **CLASIFICAR ON**.
6. La garra termina → LISTA → **CLASIFICAR OFF**, ACC = 0 → espera la siguiente pieza.

## Cómo probarlo por partes

1. **Relés hacia el PLC.** Con la app cerrada, en el monitor serial del Arduino manda `STOP` y luego `PROBAR`. En RSLogix (en línea) deben encenderse I:0/0, I:0/1 e I:0/3 una por una.
2. **Relés hacia el Arduino.** Manda `ENTRADAS` en el monitor serial. En RSLogix fuerza O:0/3 y luego O:0/4: el monitor debe mostrar `MEDIR (A0) = ON` y luego `CLASIFICAR (A3) = ON`. Quita los forzados al terminar.
3. **Motor.** Fuerza O:0/2: la banda debe moverse. Quita el forzado.
4. **Ciclo completo.** Manda `RESET` en el monitor serial (o usa INICIAR LÍNEA en la app) y pon una pieza en la entrada.

El interruptor del portapilas del motor es el paro de emergencia.
