# TODO: SNFProfiler

Estado: bloques 1 y 2 hechos.

## Objetivo

Que cualquier aplicación pueda enlazar `SNFProfiler`, abrir el dashboard y entender qué ocurre y cuándo, sin que el profiler distorsione lo que mide.

## Decisiones

- El dashboard va embebido en la librería y comparte puerto con los datos (`/ws`). Tras cambiarlo hay que ejecutar `npm run build` y versionar `lib/Profiler/dashboard/`.
- Con `SNF_ENABLE_PROFILING=OFF` las macros existen y no hacen nada. Toda macro nueva necesita su versión vacía.
- Lo que se configura (`SNF_PROFILER_SET_PORT`, `SNF_PROFILER_RECORD`) va antes de crear la `Application`.
- Las marcas (`TRACE_MARK`) y los logs van en un buffer aparte del de spans: llevan texto propio y son pocos. El dashboard los conserva más tiempo que los spans.
- Grabación con límites: bloques con la hora de inicio en el nombre, que nunca se renombran. Cada uno empieza con su cabecera y los nombres de hilo, y no se parte ninguna línea, así que se lee por separado.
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
- [x] Nombres de span dinámicos sin riesgo: `TRACE_EVENT` guarda el puntero, y con `c_str()` puede leer memoria liberada.
- [x] Un evento de cierre perdido (buffer lleno) no debe descolocar los spans siguientes del hilo.

## Pendiente menor

- [ ] El sistema reutiliza los identificadores de hilo: un hilo nuevo sin nombre puede heredar el de uno terminado.

## Bloque 3: ver SNF por dentro

- [ ] Spans automáticos de timers, tareas del `TaskPool` y slots en cola.
- [ ] Latencia de cola: tiempo entre `post()` y la ejecución.

## Bloque 4: más datos

- [ ] `TRACE_COUNTER(nombre, valor)` con su gráfica.
- [ ] Memoria reservada por span.
- [ ] CPU y RAM del proceso, además de las del host.
- [ ] Marcas también en las gráficas de CPU, RAM y red.
- [x] Enviar las últimas 1000 marcas al conectar el dashboard.

## Bloque 5: análisis posterior

- [x] Grabar en disco sin dashboard, en bloques, con límite de tamaño por archivo, antigüedad y tamaño total. Incluye muestras de sistema y eventos perdidos.
- [ ] Abrir una grabación (uno o varios bloques) en el dashboard.
- [ ] Exportar una grabación a formato Chrome Trace, para abrirla en Perfetto.
