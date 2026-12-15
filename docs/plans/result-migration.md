# Plan: migrar el resto de APIs síncronas a `Result`

Estado: pendiente. Rama `fix/pooled-node-bugs`. Objetivo: cerrarlo antes de etiquetar `v1.0`.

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
| `SequenceError` | `SNFExperimental/AsyncTaskSequence.h` | `AlreadyRunning`, `NullPool`, `InvalidGraph`, `UnknownTask`, `SelfDependency` |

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
- [x] `AsyncTaskSequence::start` y `addDependency` → `Result<void, SequenceError>` (`AlreadyRunning`, `NullPool`, `InvalidGraph`, `UnknownTask`, `SelfDependency`). **Entra en `v1.0`, pero su modelo de fallo de tarea se hace más adelante, antes de la etiqueta.** Pendiente: un fallo de `ThreadPool::start` dentro de `scheduleTask` hoy se traga y termina la tarea con salida vacía: pasa a propagarse como fallo de la tarea. 10 llamadores, todos en `AsyncTaskSequenceTests.cpp`.
- [x] `Node::moveToThread` y `moveToThreadPool` → `Result<void, MoveError>` (`NoApplication`, `NoTargetLoop`, `TargetRetired`, `NoOwner`, `ParentOwnedElsewhere`, `NoWorker`). Se hace el último: 96 llamadores, 92 en tests (`CoreTests` 38, `PooledNodeTests`, `HandoffTests`, `MySqlDatabaseTests`...), más `examples/core/thread_affinity_conn.cpp:58`, `README.md:336` y `docs/guides/thread-affinity.md:111`. La ruta asíncrona devuelve `Ok` antes de mover y puede fallar después sin avisar: se documenta, no se cambia en este plan.

### 4. Documentación

- [x] `docs/AI.md`: regla de errores (cuándo `Result`, cuándo `bool`, cuándo señal). Tabla de clases y convenciones (cuándo `Result`, cuándo `bool`, cuándo señal).
- [x] `README.md` (`:44`, `:124`, `:274` ignoran `listen`; `:336`; `:426`), `docs/guides/thread-affinity.md` y `docs/guides/logging.md`.
- [ ] Doxygen de cada método cambiado: `@return` con los códigos posibles y el contrato fuera del hilo del dueño.
- [ ] Marcar este plan como hecho.

## Verificación de cada fase

1. El test nuevo falla antes del cambio.
2. Build con `SNF_ENABLE_SSL=ON` en `build/debug`, sin warnings nuevos por `[[nodiscard]]`.
3. `ctest -j` completo en menos de 1 minuto.
4. Con MySQL levantado: hoy los 27 tests de `MySqlDatabaseTest` y `MySqlPreparedTest` fallan solo porque no hay servidor en `127.0.0.1`. Hay que arrancarlo antes de dar una fase por buena, sobre todo la de `moveToThread`, que se usa en esos tests.
5. Compilar también `examples/`, `standalone/` y `lib/WebSocket/conformance/`, que `ctest` no cubre.

## Notas y pendientes encontrados durante la migración

- **Warnings de `[[nodiscard]]` ya existentes en `lib/Database`** (25, del commit de `SqlDatabase`/`SqlQuery`): `MySqlDatabase.cpp` (2), `MySqlDatabaseTests.cpp` (4), `SqlConnectionPoolTests.cpp` (12), `SqliteCoreIntegrationTests.cpp` (4) y `SqliteDatabaseTests.cpp` (3). Hay que resolver cada uno: comprobar el resultado o ignorarlo con `(void)` y un comentario.
- **Test intermitente:** `PooledSocketFixture.pooledServerMovedBackToMainKeepsServing` falló una vez en una ejecución completa con `ctest -j`. No se reprodujo en 20 repeticiones sueltas ni en 7 ejecuciones completas. Si reaparece, mirar primero si lo provoca la espera de `TcpServer::listen` al dueño.
- **Sin verificar por falta de build:** `WebSocketImplEmscripten.cpp` y `test/WebAssemblySmokeTests.cpp` (revisados solo leyendo) y `lib/WebSocket/conformance/` (desactivado en este build).
- **Heredado de la fase 1, sin decidir:** los errores de `sendto` por datagrama (`EMSGSIZE`, `ENETUNREACH`) siguen llevando `UdpSocket` al estado `Error`; probablemente no deberían. `joinMulticastGroup` y `leaveMulticastGroup` siguen devolviendo `bool` aunque ya emiten su causa.
- **Decisiones de la fase 2:**
  - `JsonDocument::fromFile` lanza `JsonParseError` también en fallos de apertura y lectura (sigue siendo un `std::runtime_error`).
  - `TempFile::open` emite `errorOccurred` al fallar, como `File::open`.
  - `File::writeAll` pasó a `Result` y no estaba en el plan inicial.
- **Pendiente de la fase 4 (documentación):** `docs/AI.md`, `README.md` y las guías aún muestran las firmas con `bool` y los `try*` de `File`.

### Estado de la fase 3

- `SnmpTrapReceiver::start` sigue pendiente: `net-snmp` no está instalado aquí y `SNF_ENABLE_SNMP` está apagado, así que no se puede compilar ni probar.
- `AsyncTaskSequence` se compila con `-DSNF_EXPERIMENTAL=ON` en `build/experimental` (1249 tests en verde). Un fallo de `ThreadPool::start` dentro de `scheduleTask` sigue terminando la tarea con salida vacía: no se propaga todavía.
- `Node::moveToThread` fuera del hilo del dueño devuelve `Ok` al encolar; si el destino se retira antes o el nodo cambia de padre, la petición se descarta sin aviso.
- Los constructores de `ProfilerNode` y `SysMonitor` ignoran el resultado de `moveToThreadPool()` a propósito: sin worker el nodo sigue en su hilo.
- `Process::waitForFinished` desde otro hilo: la petición ya no bloquea al dueño si el llamador agotó el tiempo, y si el bucle del dueño se destruye con la petición en cola el llamador recibe `Gone` en vez de colgarse. `Gone` y `WaitFailed` no tienen test: hacen falta un bucle destruido a mano y un fallo real de `waitpid`.
- `TaskPool::start` con `NoWorkers` solo ocurre en el build WebAssembly de un hilo: sin test nativo.
- `AsyncTaskSequence` sale en `v1.0`. Antes de la etiqueta hay que decidir cómo se expresa el fallo de una tarea (hoy solo existe `AsyncTask::exception()`) y propagar ahí el `PoolError` de `ThreadPool::start`. Mientras tanto, `scheduleTask` debería al menos registrar un aviso cuando el pool rechaza la tarea.

## Cómo retomar (tras un `/clear`)

Estado: rama `fix/pooled-node-bugs`, fases 0 a 4 hechas y commiteadas, árbol limpio, sin push. Quedan solo los pendientes de abajo.

- Build normal: `cd build/debug && cmake --build . -j$(nproc)`, con `SNF_ENABLE_SSL=ON`. Tests: `timeout 58 ctest -j$(nproc)` (1476 en verde).
- MySQL de pruebas: `docker start snf-mysql-test` (`127.0.0.1:3307`). Sin él fallan 27 tests de MySQL.
- `AsyncTaskSequence` está en `lib/experimental`, solo se compila con `-DSNF_EXPERIMENTAL=ON`: `build/experimental` ya está configurado (`cmake --build build/experimental -j$(nproc)`, 1250 tests).
- `SNF_ENABLE_SNMP` está apagado y `net-snmp` no está instalado: no se puede compilar `lib/Snmp`.
- Para ver warnings de `[[nodiscard]]`: `touch` las fuentes y compilar filtrando `warning: ignoring returned`.
- Método de trabajo: primero el test que falla, después el cambio; al terminar cada bloque, un revisor (`caveman:cavecrew-reviewer`) sobre el diff; commitear solo cuando el usuario lo pida; nunca `push`.
- Decisiones ya tomadas: `Result` lleva `[[nodiscard]]`; nombres sin prefijo `try` (excepto `File::tryWrite`, `File::tryReadAll` y `JsonDocument::tryParse`); `listen`/`bind` fuera del hilo del dueño esperan al dueño (2 s); `moveToThread` fuera del hilo del dueño devuelve `Ok` al encolar.

## Pendiente antes de `v1.0`

- [ ] `AsyncTaskSequence`: decidir el modelo de fallo de tarea y propagar el `PoolError` de `ThreadPool::start` (ver arriba).
- [ ] Pasada de Doxygen `@return` por los métodos migrados: códigos posibles y contrato fuera del hilo del dueño.
- [x] Los 25 warnings `[[nodiscard]]` de `lib/Database`: resueltos (los tests comprueban el resultado; `MySqlDatabase::onPingTimeout` y `handleConnectionLost` ignoran con `(void)` porque el fallo sale por `errorOccurred`).
- [ ] Mergear la rama a `main` y etiquetar `v1.0`.

## Aplazado a `1.x`

- `SnmpTrapReceiver::start` → `Result<void, SnmpError>` y arreglar los usuarios USM que quedan tras un fallo.
