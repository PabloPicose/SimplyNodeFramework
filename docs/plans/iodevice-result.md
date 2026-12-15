# Plan: base común `IODevice` y `Result` en operaciones síncronas

Estado: fases 1 a 4 hechas.

## Objetivo

Que `File`, `StreamDevice` (y sus hijos) compartan una API mínima de bytes, como `QIODevice`, y que las operaciones síncronas devuelvan `snf::Result` con el error completo. Se puede romper la API.

## Decisiones

- `IODevice : Node` abstracta, solo con lo común: `isOpen()`, `close()`, `write(ByteArray)` → `size_t`, `readAll()` → `ByteArray`, `bytesAvailable()`, `errorString()` y las señales `readyRead`, `bytesWritten`, `errorOccurred`.
- `connected` y `disconnected` se quedan en `StreamDevice`. `open` no entra en la base.
- `File` hereda de `IODevice`. Nunca emite `readyRead` (igual que `QFile`).
- `File` tiene métodos ricos `try*` que devuelven `Result<..., File::Error>`. Los métodos genéricos de `IODevice` son envoltorios finos sobre ellos.
- `Process` no hereda de `IODevice`: se compone. Expone `standardInput()`, `standardOutput()` y `standardError()` como `IODevice*`. Sin buffers propios: al terminar cierra los pipes con `Pipe::finish()` (como un cierre remoto), que conserva lo no leído; `close()` sigue descartándolo.
- `IOEvent`, `UdpSocket` y los servidores no cambian.
- `Result<void, E>` se implementa como especialización parcial con `std::optional<E>` (C++17).
- Las operaciones asíncronas (`StreamDevice::write`, conectar) no usan `Result`: su error llega por `errorOccurred`.
- Contrato de hilos de `IODevice`: `write` y `readAll` se llaman desde el hilo del dueño. `StreamDevice` reenvía las llamadas externas al dueño; `File` no.
- `close()` es virtual: en `StreamDevice` envía lo pendiente y cierra; en `File` cierra al momento.

## Fases

Cada fase empieza con el test que falla.

### 1. `Result<void, E>`

- [x] Tests en `ResultTests.cpp`: `ok()`, `err()`, `value()` lanza con error, `error()` lanza con ok, `map`, `andThen`.
- [x] Especialización en `Result.h`.

### 2. `IODevice`

- [x] Test: función genérica `transfer(IODevice&, IODevice&)` con `Pipe` (`IODeviceTests.cpp`).
- [x] `IODevice.h` y `StreamDevice : IODevice`. `isOpen`, `bytesAvailable` y `errorString` son nuevos en `StreamDevice`.

### 3. `File`

- [x] Tests: `File` como `IODevice`; `try*` con error en ruta inexistente, fichero cerrado y modo incorrecto; señales `bytesWritten` y `errorOccurred`.
- [x] `File : IODevice`. `tryOpen`, `tryWrite`, `tryReadAll`, `tryFlush`, `tryRemove`, `trySize`. `open`, `flush`, `remove` y `size` siguen como envoltorios.
- [x] `write` pasa a `size_t write(ByteArray)`, `readAll` pasa a `ByteArray readAll()`, `errorString` devuelve `std::string`. Se quita `readAll(ByteArray&)`.
- [x] Migrados `FileTests`, `TempFileTests` y `test/WebAssemblySmokeTests.cpp` (este último no se compila en nativo: revisar en la build web).

### 4. `Process`

- [x] Tests: `start` devuelve error con programa inexistente, vacío y proceso ya en marcha; se puede arrancar de nuevo tras un fallo.
- [x] `Process::start` → `Result<void, Process::Error>`, con `ProcessError`. Un `exec` fallido se detecta con un pipe `O_CLOEXEC`: antes el proceso arrancaba y terminaba con código 127.
- [x] No había llamadores de producción. Los tests usan `ASSERT_TRUE(process.start(...))` sin cambios.
- [x] `standardInput/Output/Error()`; `readAllStandardOutput/Error()` leen del pipe. Tests: salida legible tras `finished` sin slot, escritura por `standardInput()`, salida anterior descartada al reiniciar.
- Desde otro hilo, `start` encola y devuelve Ok; el fallo solo llega por `errorOccurred`.

## Fuera de alcance

- `IOError` común a `File` y `Process`: `File::Error` y `Process::Error` quedaron distintos (códigos propios). Extraer uno común solo si aparece un consumidor.
- `UdpSocket` y `IOEvent`.

## Notas de trabajo

- Compilar con `SNF_ENABLE_SSL=ON` (`build/debug` ya lo tiene).
- Pruebas solo de los binarios afectados, bajo 1 minuto.
