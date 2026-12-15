# Plan: migrar el resto de APIs síncronas a `Result`

Estado: fases 0 a 4 hechas, con el modelo de fallo de `AsyncTaskSequence` y la pasada de Doxygen. Queda mergear a `main` y etiquetar `v1.0` (ver "Pendiente antes de `v1.0`"). Rama `fix/pooled-node-bugs`. Objetivo: cerrarlo antes de etiquetar `v1.0`.

## Objetivo

Que toda operación síncrona que puede fallar por varias causas devuelva `snf::Result<T, E>` con el motivo, como ya hacen `File`, `Process::start`, `SqlDatabase` y `SqlQuery`. Se puede romper la API. Las operaciones asíncronas siguen informando por `errorOccurred`.

## Decisiones

- Los métodos `bool` con varias causas de fallo pasan a `Result<void, E>`. No se mantienen las dos versiones.
- Los `bool` que son un sí/no genuino se quedan (ver "Se quedan como `bool`").
- Las parejas `X` / `tryX` se unifican con el nombre sin prefijo (`open`, `load`, `save`). Los `try*` desaparecen y `X` devuelve el `Result`. Excepción: `JsonDocument::parse` lanza una excepción, así que su versión con `Result` sigue siendo `tryParse`.
- Excepción: lo que sobrescribe un método de `IODevice` (`write`, `readAll`) mantiene su firma, porque `StreamDevice::write` es asíncrono y su error llega por `errorOccurred`. Su versión rica sigue siendo `File::tryWrite` y `File::tryReadAll`.
- `Result.h` no se toca. Hoy `Result` ya lleva `[[nodiscard]]` y se queda así: el compilador marcará los sitios que ignoran el resultado (por ejemplo los 43 envíos de WebSocket en tests). Cada uno se trata a mano: se comprueba el resultado o se ignora con `(void)` y un comentario.
- Si el método ya emitía `errorOccurred`, lo sigue emitiendo además de devolver el `Result`.
- Contrato fuera del hilo del dueño: `TcpServer::listen`, `LocalServer::listen` y `UdpSocket::bind` se ejecutan en el hilo del dueño y esperan su resultado real (`detail::invokeOnOwnerThreadAndWait`, 2 s de límite; si el dueño no la ejecuta, no se hace nada y el error es `Unknown`). Los que no pueden esperar, como `Process::start`, devuelven `Ok` al aceptar y el fallo llega solo por `errorOccurred`. Se documenta en cada método.
- Cada error es un struct `{ Code code; std::string message; }`, como `File::Error`. Los de red añaden `int sysError` (el `errno` o el código de `getaddrinfo`).

## Tipos de error nuevos

Se crean en la fase donde se usan por primera vez.

| Tipo | Dónde | Códigos |
|---|---|---|
| `NetworkError` | `SNFNetwork/NetworkError.h` | `InvalidAddress`, `ResolveFailed`, `AddressInUse`, `AddressNotAvailable`, `PermissionDenied`, `PathTooLong`, `SocketFailed`, `NotConnected`, `MessageTooLarge`, `WouldBlock`, `Unsupported`, `SendFailed`, `Unknown` |
| `HttpClientError` | ya existe | se añade `Busy` |
| `IniError` | `SNFCore/IniParser.h` | `NoPath`, `OpenFailed`, `WriteFailed`, `ParseFailed` (con `line`) |
| `JsonParseError` | ya existe | se añade `code`: `ParseFailed`, `OpenFailed`, `ReadFailed`, `WriteFailed` |
| `CommandLineError` | `SNFCore/CommandLineParser.h` | `UnknownOption`, `UnknownArgument`, `MissingValue`, `UnexpectedValue` |
| `PoolError` | `SNFCore` (compartido por `ThreadPool` y `TaskPool`) | `NullTask`, `Stopped`, `NoWorkers` |
| `Process::WaitError` | `SNFCore/Process.h` | `Timeout`, `OsError`, `NotRunning`, `Gone` |
| `MoveError` | `SNFCore/Node.h` | `NoApplication`, `NoTargetLoop`, `TargetRetired`, `ParentOwnedElsewhere` |
| `SnmpError` | `SNFSnmp` | `InvalidCredentials`, `TransportFailed`, `BindFailed` |
| `SequenceError` | `SNFCore/AsyncTaskSequence.h` | `AlreadyRunning`, `NullPool`, `InvalidGraph`, `UnknownTask`, `SelfDependency` |

`TempFile::open` reutiliza `File::Error`. `WebSocket::sendTextMessage`, `sendBinaryMessage` y `ping` reutilizan `NetworkError`.

## Se quedan como `bool`

Son un sí/no genuino o un contrato heredado. Se documenta y no se tocan.

- `IniParser::remove`, `removeSection`, `JsonObject::remove`, `JsonArray::remove`: "existía o no".
- `Logger::flush(timeout)` y `SqlConnectionPool::stop(timeout)`: un solo fallo posible, el timeout.
- `AbstractTableModel::setData`, `removeRows`, `removeColumns` y el override de `SqlTableModel`: contrato del modelo, 36 llamadores en tests.
- `SslSocket::prepareSession` y `acceptPeer`, `RotatingFileLogSink::openActiveFile` y `rotate`: privados, la causa ya sale por `errorOccurred` o `errorString()`.

## Fases

Cada fase empieza con el test que falla, se commitea por separado y termina con la verificación del final.

### 0. Preparación

- [x] `Result` tiene `explicit operator bool` (`Result.h:61` y `:191`) y compila con gtest (comprobado): `ASSERT_TRUE(x.f())`, `EXPECT_FALSE(x.f())` e `if (!x.f())` funcionan sin cambios y con el mismo significado (`true` = `Ok`). No hace falta reescribir los ~560 sitios de test ni crear un helper `ASSERT_OK`. Solo no compilan, y por tanto se ven, los que guardan el resultado en un `bool` o lo devuelven desde una función `bool`.
- [x] MySQL de pruebas: contenedor `snf-mysql-test` (`mysql:8.4`, la imagen del CI) en `127.0.0.1:3307`, el puerto por defecto de los tests, con `test_db`, `test_user` y `test_pass`. Con él, los 50 tests de MySQL pasan. Arrancar: `docker start snf-mysql-test`.

### 1. Red

Orden: `NetworkError` y `HostAddress::resolve` primero, el resto depende de ellos.

- [x] `NetworkError` + `HostAddress::resolve` → `Result<std::vector<sockaddr_storage>, NetworkError>`. Quita los parámetros de salida `addresses` y `errorMessage`. Tests: host inválido → `InvalidAddress` o `ResolveFailed`, host vacío en modo conexión, host vacío en bind es comodín. 12 llamadores, 9 en `src` (`TcpSocket`, `TcpServer`, `UdpSocket`, `HttpClient`).
- [x] `TcpServer::listen` (2 sobrecargas) → `Result<void, NetworkError>`. Tests: puerto ocupado → `AddressInUse`, puerto privilegiado → `PermissionDenied`, host inválido. 46 llamadores: `HttpServer.cpp:118`, `WebSocketServer.cpp:69`, 3 en `README.md`, 41 en tests. `SslServer` hereda.
- [x] `LocalServer::listen` → `Result<void, NetworkError>`. Tests: ruta de más de 108 bytes → `PathTooLong`, directorio inexistente. 35 llamadores, todos en tests. De paso, informar si `unlink` falla.
- [x] `UdpSocket::bind` → `Result<void, NetworkError>`. Hoy el mensaje de resolución es siempre "No route to host". 42 llamadores, todos en tests.
- [x] `UdpSocket::sendDatagramToAddress` → `Result<size_t, NetworkError>`. Distingue `WouldBlock` de los fallos fatales (`MessageTooLarge`, `SendFailed`). Arregla el `errno` obsoleto de `UdpSocket.cpp:353`. Un solo llamador, en `sendDatagram`.
- [x] `UdpSocket::joinMulticastGroup` y `leaveMulticastGroup`: hoy descartan el error de `resolve`. Emitir `errorOccurred` con él.
- [x] `HttpServer::listen` → `Result<void, NetworkError>`. Arreglar el doble `on_error` (uno de `TcpServer` y otro "Failed to bind"): test que cuente las emisiones. 21 llamadores: `examples/ems_save/server/main.cpp:100`, `standalone/app/http/http-main.cpp:54` y 19 en tests.
- [x] `WebSocketServer::listen` → `Result<void, NetworkError>`. 31 llamadores: `ProfilerServer.cpp:16,19`, `examples/ems_save/server/main.cpp:129`, `standalone/app/http/http-main.cpp:67`, `lib/WebSocket/conformance/EchoServer.cpp:30` y 26 en tests.
- [x] `HttpClient::send` → `Result<void, HttpClientError>` (añadir `Busy`). Los fallos asíncronos siguen por `errorOccurred`. 5 llamadores, todos en tests.
- [x] `WebSocket::sendTextMessage`, `sendBinaryMessage`, `ping` y `WebSocketBackend` (con `WebSocketImplNative` y `WebSocketImplEmscripten`) → `Result<void, NetworkError>`. Códigos: `NotConnected`, `SendFailed` (escritura parcial), `MessageTooLarge` (ping con más de 125 bytes, hoy silencioso), `Unsupported` (ping en Emscripten, hoy siempre `false`). Añadir guarda para `m_backend` nulo. 53 llamadores: `ProfilerServer.cpp:53,76`, `examples/ems_save/server/main.cpp:120`, `conformance/EchoServer.cpp:37,39`, `conformance/AutobahnClient.cpp:41-42` y 43 en tests que hoy ignoran el resultado.

### 2. Ficheros y configuración

- [x] `File`: `tryOpen`, `tryFlush`, `tryRemove` y `trySize` pasan a `open`, `flush`, `remove` y `size`. `tryWrite` y `tryReadAll` se quedan. Se eliminan `File::size()` (optional), `File::readAll(path)` (optional) y `readAll(path, ByteArray&)` (0 llamadores); `tryReadAll(path)` estático queda como única vía. `File::remove(path)` y `File::writeAll` estáticos pasan a `Result<void, Error>` (`writeAll` no estaba en el plan inicial). Se eliminan los códigos `FlushFailed` y `PositionFailed`, que nunca se producen. Tests: reescribir `FileTests.cpp` (`:252,267,287` desreferencian sin comprobar). Unos 70 llamadores, casi todos en `FileTests.cpp`, más `TempFileTests`, `ProcessTests:274` y `WebAssemblySmokeTests`.
- [x] `TempFile::open` → `Result<void, File::Error>`, con el mensaje de `mkstemp` o `TMPDIR`. 18 llamadores en tests (`SqliteDatabaseTests`, `SqlTableModelTests`, `SqlConnectionPoolTests`, `SqliteCoreIntegrationTests`, `ProcessTests`, `TempFileTests`).
- [x] `JsonDocument`: `parse` ya existe y lanza excepciones, así que `tryParse` se queda (la versión con `Result`); `load`, `loadFromString` y `save` → `Result<..., JsonParseError>` con el `code` nuevo. `save` hoy no da mensaje. Arreglar `readFile`, que no comprueba errores de lectura y puede pasar contenido parcial al parser (test con un directorio o `/dev/full`). 8 llamadores, 1 en `src` (`JsonDocument.cpp:124`).
- [x] `IniParser::load`, `loadFromString`, `save()`, `save(path)` → `Result<void, IniError>` con la línea en `ParseFailed`. 32 llamadores: 2 en `src` (`IniParser.cpp:108,196`) y el resto en `IniParserTests.cpp`.
- [x] `CommandLineParser::parse` → `Result<void, CommandLineError>`. Los 10 mensajes actuales se reparten en 4 códigos. 33 llamadores en `CommandLineParserTests.cpp`, más el ejemplo del comentario de `CommandLineParser.h:40`.
- [x] `RotatingFileLogSink`: sin cambios de firma. `errorString()` no se limpia tras un éxito: documentarlo.

### 3. Hilos, procesos y varios

- [x] `PoolError` + `ThreadPool::start` y `TaskPool::start` (las dos sobrecargas) → `Result<void, PoolError>`. Tests: `NullTask`, `Stopped` tras `shutdown`, `NoWorkers`. 41 llamadores: 1 en `src` (`AsyncTaskSequence.cpp:238`), `README.md:426`, `docs/guides/thread-affinity.md:223`, 5 de `ThreadPool` y 35 de `TaskPool` en tests.
- [x] `Process::waitForFinished` → `Result<void, Process::Error>` (se reutiliza `Error`; `ProcessError` gana `Timeout`, `WaitFailed` y `Gone`). Hoy no distingue timeout, error de `waitpid`, objeto destruido y estado no válido. 12 llamadores: `Process.cpp:152` y 11 en `ProcessTests.cpp`.
- [ ] (aplazado a `1.x`, no entra en `v1.0`) `SnmpTrapReceiver::start` → `Result<void, SnmpError>`. Arreglar que los usuarios USM ya añadidos no se eliminen si un paso posterior falla. 18 llamadores: `examples/snmp_trap_concurrent/main.cpp:152` y 17 en `SnmpTrapReceiverTests.cpp`.
- [x] `AsyncTaskSequence::start` y `addDependency` → `Result<void, SequenceError>` (`AlreadyRunning`, `NullPool`, `InvalidGraph`, `UnknownTask`, `SelfDependency`). **Entra en `v1.0`.** El fallo de `ThreadPool::start` dentro de `scheduleTask` ya se propaga como fallo de la tarea. 10 llamadores, todos en `AsyncTaskSequenceTests.cpp`.
- [x] `Node::moveToThread` y `moveToThreadPool` → `Result<void, MoveError>` (`NoApplication`, `NoTargetLoop`, `TargetRetired`, `NoOwner`, `ParentOwnedElsewhere`, `NoWorker`). Se hace el último: 96 llamadores, 92 en tests (`CoreTests` 38, `PooledNodeTests`, `HandoffTests`, `MySqlDatabaseTests`...), más `examples/core/thread_affinity_conn.cpp:58`, `README.md:336` y `docs/guides/thread-affinity.md:111`. La ruta asíncrona devuelve `Ok` antes de mover y puede fallar después sin avisar: se documenta, no se cambia en este plan.

### 4. Documentación

- [x] `docs/AI.md`: regla de errores (cuándo `Result`, cuándo `bool`, cuándo señal). Tabla de clases y convenciones (cuándo `Result`, cuándo `bool`, cuándo señal).
- [x] `README.md` (`:44`, `:124`, `:274` ignoran `listen`; `:336`; `:426`), `docs/guides/thread-affinity.md` y `docs/guides/logging.md`.
- [x] Doxygen de cada método cambiado: `@return` con los códigos posibles y el contrato fuera del hilo del dueño.
- [ ] Marcar este plan como hecho (al mergear).

## Verificación de cada fase

1. El test nuevo falla antes del cambio.
2. Build con `SNF_ENABLE_SSL=ON` en `build/debug`, sin warnings nuevos por `[[nodiscard]]`.
3. `ctest -j` completo en menos de 1 minuto.
4. Con MySQL levantado: hoy los 27 tests de `MySqlDatabaseTest` y `MySqlPreparedTest` fallan solo porque no hay servidor en `127.0.0.1`. Hay que arrancarlo antes de dar una fase por buena, sobre todo la de `moveToThread`, que se usa en esos tests.
5. Compilar también `examples/`, `standalone/` y `lib/WebSocket/conformance/`, que `ctest` no cubre.

## Notas y pendientes encontrados durante la migración

- **Warnings de `[[nodiscard]]` en `lib/Database`** (25): resueltos. Los tests comprueban el resultado; `MySqlDatabase::onPingTimeout` y `handleConnectionLost` ignoran con `(void)` porque el fallo sale por `errorOccurred`.
- **Test intermitente:** `PooledSocketFixture.pooledServerMovedBackToMainKeepsServing` falló una vez en una ejecución completa con `ctest -j`. No se reprodujo en 20 repeticiones sueltas ni en 7 ejecuciones completas. Si reaparece, mirar primero si lo provoca la espera de `TcpServer::listen` al dueño. Reapareció 1 vez en 6 ejecuciones completas (2026-12-15), sin relación con `AsyncTaskSequence`.
- **Sin verificar por falta de build:** `WebSocketImplEmscripten.cpp` y `test/WebAssemblySmokeTests.cpp` (revisados solo leyendo) y `lib/WebSocket/conformance/` (desactivado en este build).
- **Heredado de la fase 1, sin decidir:** los errores de `sendto` por datagrama (`EMSGSIZE`, `ENETUNREACH`) siguen llevando `UdpSocket` al estado `Error`; probablemente no deberían. `joinMulticastGroup` y `leaveMulticastGroup` siguen devolviendo `bool` aunque ya emiten su causa.
- **Decisiones de la fase 2:**
  - `JsonDocument::fromFile` lanza `JsonParseError` también en fallos de apertura y lectura (sigue siendo un `std::runtime_error`).
  - `TempFile::open` emite `errorOccurred` al fallar, como `File::open`.
  - `File::writeAll` pasó a `Result` y no estaba en el plan inicial.
- **Fase 4 (documentación):** `docs/AI.md`, `README.md` y las guías ya están actualizados. Solo falta la pasada de Doxygen.

### Estado de la fase 3

- `SnmpTrapReceiver::start` sigue pendiente: `net-snmp` no está instalado aquí y `SNF_ENABLE_SNMP` está apagado, así que no se puede compilar ni probar.
- `AsyncTaskSequence` (ya en `SNFCore`, ver abajo). Un fallo de `ThreadPool::start` dentro de `scheduleTask` ya se propaga como fallo de la tarea.
- `Node::moveToThread` fuera del hilo del dueño devuelve `Ok` al encolar; si el destino se retira antes o el nodo cambia de padre, la petición se descarta sin aviso.
- Los constructores de `ProfilerNode` y `SysMonitor` ignoran el resultado de `moveToThreadPool()` a propósito: sin worker el nodo sigue en su hilo.
- `Process::waitForFinished` desde otro hilo: la petición ya no bloquea al dueño si el llamador agotó el tiempo, y si el bucle del dueño se destruye con la petición en cola el llamador recibe `Gone` en vez de colgarse. `Gone` y `WaitFailed` no tienen test: hacen falta un bucle destruido a mano y un fallo real de `waitpid`.
- `TaskPool::start` con `NoWorkers` solo ocurre en el build WebAssembly de un hilo: sin test nativo.
- `AsyncTaskSequence` sale en `v1.0`. Su modelo de fallo está hecho (ver su sección).

## Cómo retomar (tras un `/clear`)

Estado: rama `fix/pooled-node-bugs`, fases 0 a 4 hechas, incluida la pasada de Doxygen; todo commiteado, árbol limpio, sin push. Quedan solo los pendientes de abajo.

- Build normal: `cd build/debug && cmake --build . -j$(nproc)`, con `SNF_ENABLE_SSL=ON`. Tests: `timeout 58 ctest -j$(nproc)` (1476 en verde).
- MySQL de pruebas: `docker start snf-mysql-test` (`127.0.0.1:3307`). Sin él fallan 27 tests de MySQL.
- `AsyncTask` y `AsyncTaskSequence` salieron de `lib/experimental` a `lib/Core` (`<SNFCore/AsyncTask.h>`, `<SNFCore/AsyncTaskSequence.h>`). La opción `SNF_EXPERIMENTAL` y el preset `native-debug-experimental` ya no existen. `build/debug` los compila y prueba (1509 tests).
- `SNF_ENABLE_SNMP` está apagado y `net-snmp` no está instalado: no se puede compilar `lib/Snmp`.
- Para ver warnings de `[[nodiscard]]`: `touch` las fuentes y compilar filtrando `warning: ignoring returned`.
- Método de trabajo: primero el test que falla, después el cambio; al terminar cada bloque, un revisor (`caveman:cavecrew-reviewer`) sobre el diff; commitear solo cuando el usuario lo pida; nunca `push`.
- Decisiones ya tomadas: `Result` lleva `[[nodiscard]]`; nombres sin prefijo `try` (excepto `File::tryWrite`, `File::tryReadAll` y `JsonDocument::tryParse`); `listen`/`bind` fuera del hilo del dueño esperan al dueño (2 s); `moveToThread` fuera del hilo del dueño devuelve `Ok` al encolar.

## Pendiente antes de `v1.0`

- [x] `AsyncTaskSequence`: modelo de fallo de tarea y propagación del `PoolError` de `ThreadPool::start` (ver "Modelo de fallo de `AsyncTaskSequence`"). 1509 tests en verde en `build/debug`.
- [x] Pasada de Doxygen `@return` por los métodos migrados: códigos posibles y contrato fuera del hilo del dueño. Hecha en 16 cabeceras (`File`, `IniParser`, `Node`, `Process`, `SqlDatabase`, `SqlQuery`, `SqliteDatabase`, `MySqlDatabase`, `JsonDocument`, `TcpServer`, `HttpServer`, `WebSocket`, `WebSocketServer`, `WebSocketBackend`, `UdpSocket`). No se pudo ejecutar `doxygen`: no está instalado, así que no se comprobó que genere sin avisos.
- [x] Los 25 warnings `[[nodiscard]]` de `lib/Database`: resueltos (los tests comprueban el resultado; `MySqlDatabase::onPingTimeout` y `handleConnectionLost` ignoran con `(void)` porque el fallo sale por `errorOccurred`).
- [ ] Mergear la rama a `main` y etiquetar `v1.0`.

## Modelo de fallo de `AsyncTaskSequence`

Decidido antes de la etiqueta `v1.0`. Un fallo de tarea es asíncrono, así que no se devuelve como `Result`: se guarda en la tarea y la secuencia lo expone.

### Contrato

- Una tarea falla si `run()` lanza una excepción o si el pool rechaza la tarea (`PoolError` de `ThreadPool::start`). La causa se consulta con `AsyncTaskSequence::taskError(id)` (un `std::exception_ptr`); `AsyncTask::exception()` sigue guardando solo la excepción de `run()`.
- Las dependientes, directas y transitivas, de una tarea fallida no se ejecutan. Quedan fallidas por dependencia y su `taskError` contiene un `DependencyFailedError { origin }` con la primera tarea que falló.
- La salida de una tarea fallida no se pasa a nadie.
- `finished` de la secuencia se emite siempre, también con fallos. Nunca se cuelga.
- Una tarea fallida emite `taskFailed(TaskId)` y no emite `taskFinished`.
- API de consulta: `failedTaskCount()` (cuenta origen y canceladas por dependencia) y `taskError(TaskId)`, además de la señal `taskFailed`.

### Hitos (cada uno empieza con el test en rojo)

- [x] 1. Una tarea lanza una excepción: la secuencia termina, la tarea queda fallida y `exception()` conserva la excepción original.
- [x] 2. Cadena A→B→C con A fallida: B y C no se ejecutan (contador de ejecuciones a 0), ambas quedan fallidas y `finished` se emite una vez.
- [x] 3. Diamante A→(B,C)→D con B fallida: C se ejecuta, D no, y D queda fallida por B.
- [x] 4. Ramas independientes: una fallida no frena a la otra.
- [x] 5. El pool rechaza la tarea (`ThreadPool` detenido, `Stopped`): la tarea queda fallida con el `PoolError`, no con salida vacía, y la secuencia termina.
- [x] 6. Todas las tareas bien: nada cambia. Los 10 tests existentes siguen en verde.
- [x] 7. `taskFinished` y `taskFailed` se emiten una vez por tarea y nunca las dos.
- [x] 8. Contadores coherentes: `finishedTaskCount()` más `failedTaskCount()` suman el total al terminar.
- [x] 9. Reiniciar la secuencia limpia el estado de fallo.

Corregido de paso: `wait()` volvía antes de que terminaran los handlers de `finished`, `taskFinished` y `taskFailed`, así que se podía destruir la secuencia mientras emitía. Ahora cuenta los callbacks en curso (`m_activeCallbacks`) y `wait()` espera a que terminen. Consecuencia: `wait()` no se puede llamar desde un handler de la propia secuencia (se esperaría a sí misma); está documentado en `AsyncTaskSequence.h`. Tests en `AsyncTaskSequenceEdgeTests`.

Corregidos también, cada uno con su test en `AsyncTaskSequenceHandlerTests`:

- Un handler de `finished`, `taskFinished`, `taskFailed` o de `AsyncTask::finished` que lanza una excepción ya no cuelga `wait()` ni deja sin programar las tareas siguientes. La excepción se descarta y está documentado.
- Un mismo `AsyncTask` añadido como varios nodos ya no pierde ni confunde errores: `AsyncTask::execute(input, error)` devuelve el error de esa ejecución en vez de leer `exception()`, que es compartido.
- Sin carreras con ThreadSanitizer: `cmake --preset tsan -B build/tsan-experimental -DSNF_ENABLE_SSL=ON`, `TSAN_OPTIONS="halt_on_error=1 suppressions=cmake/tsan.supp"`, 20 repeticiones de `AsyncTask*` sin avisos.

Verificación: la de siempre, en `build/debug` (`SNF_ENABLE_SSL=ON`), sin warnings nuevos y `ctest` en menos de 1 minuto. No usa MySQL.

## `AsyncTask` sale de experimental

Hecho al cerrar el modelo de fallo. Se mueve a `SNFCore` (`lib/Core/src/SNFCore/AsyncTask*.{h,cpp}`, tests en `lib/Core/test/AsyncTaskSequenceTests.cpp`). Rompe el include `<SNFExperimental/...>`, que era experimental. Se elimina `lib/experimental`, la opción `SNF_EXPERIMENTAL` y el preset `native-debug-experimental`.

- Sin verificar por falta de build: la compilación WebAssembly de `AsyncTaskSequence` dentro de `SNFCore`. Con un solo hilo, `ThreadPool::start` da `NoWorkers` y la secuencia falla sus tareas con ese error.
- `build/experimental` y `build/tsan-experimental` son directorios de build antiguos; se pueden borrar.

## Aplazado a `1.x`

- `SnmpTrapReceiver::start` → `Result<void, SnmpError>` y arreglar los usuarios USM que quedan tras un fallo.
