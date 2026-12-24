# TODO: SNFProfiler

Estado: bloques 1, 2 y 5 hechos.

## Objetivo

Que cualquier aplicación pueda enlazar `SNFProfiler`, abrir el dashboard y entender qué ocurre y cuándo, sin que el profiler distorsione lo que mide.

## Decisiones

- El dashboard va embebido en la librería y comparte puerto con los datos (`/ws`). Tras cambiarlo hay que ejecutar `npm run build` y versionar `lib/Profiler/dashboard/`.
- Con `SNF_ENABLE_PROFILING=OFF` las macros existen y no hacen nada. Toda macro nueva necesita su versión vacía.
- Lo que se configura (`SNF_PROFILER_SET_PORT`, `SNF_PROFILER_RECORD`) va antes de crear la `Application`.
- Las marcas (`TRACE_MARK`) y los logs van en un buffer aparte del de spans: llevan texto propio y son pocos. El dashboard los conserva más tiempo que los spans.
- Grabación con límites: bloques con la hora de inicio en el nombre, que nunca se renombran. Cada uno empieza con su cabecera y los nombres de hilo, y no se parte ninguna línea, así que se lee por separado.
- Si CMake encuentra zlib, las grabaciones se comprimen (`.gz`) mientras se escriben, y se vuelcan a disco cada 100 ms: tras una caída se puede leer lo grabado. Los límites de tamaño cuentan bytes en disco. Sin zlib se graba en texto.
- El dashboard es un único HTML sin archivos externos, para poder abrirlo desde disco y cargar grabaciones sin ninguna aplicación en marcha. Se instala en `share/SNFProfiler/snf-profiler.html`.
- La aplicación solo sirve los archivos de su propia grabación (`/recordings`), en trozos de 1 MB porque los lee el hilo que recoge las mediciones.
- El profiler trabaja en un hilo propio, que no se traza y cuya memoria no se cuenta.
- Exportar a Perfetto queda descartado por ahora: no interesa.
- Los logs llegan por un `LogSink`, así que respetan el nivel configurado en `Logger`.

## Bloque 1: medir sin molestar y ver qué ocurrió

- [x] No serializar nada si no hay dashboard conectado ni grabación.
- [x] Archivo de traza solo si se pide, con `SNF_PROFILER_RECORD(path)`.
- [x] `TRACE_MARK(categoria, texto)`, con texto dinámico.
- [x] Logs de `Logger` como marcas.
- [x] Dashboard: marcas en el timeline y en la gráfica de memoria, y lista de eventos con filtro.
- [x] Dashboard: pausar.

## Bloque 2: entender los spans

- [x] Tabla por span: llamadas, total, media, p99 y máximo.
- [x] `SNF_PROFILER_THREAD_NAME(nombre)`, y nombres automáticos para el hilo principal y los del pool.
- [x] `SNF_PROFILER_THREAD_INFO(texto)` explica en el dashboard para qué es cada hilo, y se ve su uso de CPU.
- [x] Cada barra dice cuánto tiempo estuvo trabajando (CPU) y cuánto esperando.
- [x] Nombres de span dinámicos sin riesgo: `TRACE_EVENT` guarda el puntero, y con `c_str()` puede leer memoria liberada.
- [x] Un evento de cierre perdido (buffer lleno) no debe descolocar los spans siguientes del hilo.

## Pendiente menor

- [ ] El sistema reutiliza los identificadores de hilo: un hilo nuevo sin nombre puede heredar el de uno terminado.

## Bloque 3: ver SNF por dentro

- [x] Barras automáticas `timer` y `task` (`TaskPool` y `ThreadPool`). No llevan nombre propio: lo pone el usuario dentro, con `TRACE_EVENT`.
- [x] Tiempo que cada tarea esperó en cola, desde `start()` hasta que empezó.
- [x] Barra `slot` para los slots en cola y los `then()`, con su tiempo en cola, también los de un `PooledNode`. Los que llama `emit()` directamente no se miden.
- [x] Bases de datos: `query` en cada consulta, sin su texto (puede llevar datos privados); `first row` en SQLite, que busca al leer; y `job` en `SqlConnectionPool`, con su tiempo en cola. Sus hilos se llaman `sql-N`.
- [x] Botón para ocultar las barras automáticas.

## Bloque 4: más datos

- [x] `TRACE_COUNTER(nombre, valor)` con su gráfica: un punto cada 100 ms como mucho, con el mínimo y el máximo.
- [ ] Memoria reservada por span.
- [x] CPU y RAM del proceso, además de las del host. La CPU no cuenta la del profiler; la RAM sí.
- [x] Cada marca sale también en el hilo donde ocurrió.
- [ ] Marcas también en las gráficas de CPU, RAM y red.
- [x] Enviar al conectar el dashboard las últimas 1000 marcas, 20 000 barras y 10 minutos de memoria.

## Bloque 5: análisis posterior

- [x] Grabar en disco sin dashboard, en bloques, con límite de tamaño por archivo, antigüedad y tamaño total. Incluye muestras de sistema y eventos perdidos.
- [x] Comprimir las grabaciones con zlib, si está disponible.
- [x] Abrir grabaciones en el dashboard: las de la aplicación, también de ejecuciones anteriores, y archivos sueltos.
- [x] Elegir qué tiempo ver de lo grabado: desde el arranque, lo último o entre dos horas.
