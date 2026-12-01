namespace ProyectoWong.Models.Sensores
{
    // Una lectura enviada por el Arduino (una línea JSON por el puerto serial).
    public class LecturaSensor
    {
        public DateTime FechaHora { get; set; } = DateTime.Now;
        public double? Temperatura { get; set; }   // °C (DHT11)
        public double? Humedad { get; set; }       // % (DHT11)
        public double? Rpm { get; set; }           // RPM (sensor infrarrojo)
        public double? Vibracion { get; set; }     // g (HW-123 / MPU6050)
        public double? Ruido { get; set; }         // dB aprox. (RQ-S001)
        public bool? PruebaTemperatura { get; set; } // true = aprobada, null = sin medir
        public bool? PruebaHumedad { get; set; }
        public bool? PruebaRpm { get; set; }
        public bool? PruebaVibracion { get; set; }
        public bool? PruebaRuido { get; set; }
        public string? Error { get; set; }          // ej. "ERROR_SENSOR_DHT"
        public string Cruda { get; set; } = "";     // línea tal cual llegó del Arduino
        public string Estado { get; set; } = "OK";
        public int? Pieza { get; set; }             // número de pieza en la banda (pruebasArduinoGarra)
        public int? Estacion { get; set; }          // estación de la banda donde se tomó (1, 2 o 3)
    }

    // Aviso de la línea de pruebas (pruebasArduinoGarra): en qué va la pieza sobre la banda.
    // Tipos: listo, detectada, pieza, avanzando, estacion, fin_estacion, resultado, detenido, error
    public class EventoLinea
    {
        public long Id { get; set; }
        public DateTime FechaHora { get; set; } = DateTime.Now;
        public string Tipo { get; set; } = "";
        public int? Pieza { get; set; }
        public int? Estacion { get; set; }          // en "avanzando", 4 = hacia la garra
        public int? Duracion { get; set; }          // segundos de medición de la estación
        public bool? Aprobada { get; set; }
        public List<string> Fallas { get; set; } = new();
        public string? Mensaje { get; set; }
        public string? Modo { get; set; }           // "plc" cuando la banda la controla el PLC (evento "listo")
        // Promedios con los que el Arduino evaluó la estación (fin_estacion)
        public double? Rpm { get; set; }
        public double? Ruido { get; set; }
        public double? Vibracion { get; set; }
        public double? Temperatura { get; set; }
        public double? Humedad { get; set; }
    }
}
