using ProyectoWong.Models.Sensores;

namespace ProyectoWong.Helpers
{
    // Guarda en memoria las últimas lecturas del Arduino.
    // Se registra como Singleton: lo escribe SensorSerialService y lo lee el controlador.
    public class SensorDataStore
    {
        private const int MaxHistorial = 200; // cabe una pieza completa de la banda (3 estaciones x 30 s)
        private const int MaxEventos = 200;
        private readonly object _lock = new();
        private readonly List<LecturaSensor> _historial = new();
        private readonly List<EventoLinea> _eventos = new(); // del más viejo al más nuevo
        private long _ultimoEventoId;

        private LecturaSensor? _ultima;
        private string _estado = "Sin iniciar";
        private bool _conectado;
        private string _puerto = "";

        public void RegistrarLectura(LecturaSensor lectura)
        {
            lock (_lock)
            {
                // Una lectura de error no pisa los últimos valores buenos, solo se agrega al historial.
                if (lectura.Error == null) _ultima = lectura;

                _historial.Insert(0, lectura);
                if (_historial.Count > MaxHistorial)
                    _historial.RemoveRange(MaxHistorial, _historial.Count - MaxHistorial);
            }
        }

        public void RegistrarEvento(EventoLinea evento)
        {
            lock (_lock)
            {
                evento.Id = ++_ultimoEventoId;
                _eventos.Add(evento);
                if (_eventos.Count > MaxEventos)
                    _eventos.RemoveRange(0, _eventos.Count - MaxEventos);
            }
        }

        // Eventos posteriores al id indicado (la pantalla manda el último que ya procesó).
        public (List<EventoLinea> Eventos, long UltimoId) ObtenerEventos(long desdeId)
        {
            lock (_lock)
            {
                return (_eventos.Where(e => e.Id > desdeId).ToList(), _ultimoEventoId);
            }
        }

        public void SetEstado(string estado, bool conectado, string puerto)
        {
            lock (_lock)
            {
                _estado = estado;
                _conectado = conectado;
                _puerto = puerto;
            }
        }

        public (LecturaSensor? Ultima, List<LecturaSensor> Historial, string Estado, bool Conectado, string Puerto) Obtener()
        {
            lock (_lock)
            {
                return (_ultima, _historial.ToList(), _estado, _conectado, _puerto);
            }
        }

        public void Limpiar()
        {
            lock (_lock)
            {
                _ultima = null;
                _historial.Clear();
            }
        }
    }
}
