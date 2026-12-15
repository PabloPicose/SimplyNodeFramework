# Plan: `snf::Result` en SNFDatabase

Estado: fases 1 y 2 hechas.

## Objetivo

Que las operaciones síncronas de la base de datos devuelvan `snf::Result` con un error que distinga la causa (restricción violada, tabla inexistente, conexión caída). Se puede romper la API. Sigue a [iodevice-result.md](iodevice-result.md).

## Decisiones

- `SqlDatabase::Error {DatabaseError code; int nativeCode; std::string message;}`. `nativeCode` es el código del motor: `mysql_errno` / `mysql_stmt_errno` en MySQL y `sqlite3_extended_errcode` en SQLite. Vale 0 si el error no viene del motor.
- Pasan a `Result<void, SqlDatabase::Error>`: `SqlDatabase::open()`, `SqlDatabase::execute()`, `SqlQuery::exec(sql)`, `SqlQuery::prepare()`, `SqlQuery::exec()` (preparada) y `MySqlDatabase::ping()`.
- Se quedan como `bool`: `SqlQuery::next()` (significa "hay fila", no éxito), `bindValue` y los accesos a columnas. `rollbackIfInTransaction()` también (devuelve `true` si no había nada que deshacer).
- `lastError()` y `errorString()` siguen existiendo en `SqlDatabase` y `SqlQuery`, y se escriben a la vez que se devuelve el `Result`. Se añade `nativeError()`. `next()` sigue dejando su error ahí.
- `SqlQueryDriver` conserva `bool` + estado: es interno. Gana `virtual int nativeError() const noexcept` con valor por defecto 0.
- El `bool` explícito de `Result` hace que `ASSERT_TRUE(db.open())` y `a.execute() && b.execute()` sigan compilando sin cambios.
- `SqlPoolResult<T>` pasa a ser un alias de `Result<T, std::string>` y se borran las dos structs. Ojo al migrar: `result.error()` lanza si el resultado es Ok (antes `result.error` era una cadena vacía).

## Fases

Cada fase empieza con el test que falla.

### 1. `Error` y `Result` en base de datos y consulta

- [x] Tests SQLite: SQL inválido → `QueryFailed` con `nativeCode` distinto de 0 (`SQLITE_ERROR`); clave única duplicada → código extendido de restricción; `open` en un directorio inexistente → `OpenFailed` con `nativeCode`; `exec()` sin `prepare` → `InvalidOperation`.
- [x] Tests MySQL (contenedor): clave duplicada → 1062; tabla inexistente → 1146; contraseña errónea en `open` → 1045.
- [x] `SqlDatabase::Error`, `nativeError()`, y `Result` en `open`, `execute`, `exec`, `prepare`, `ping`.
- [x] `SqlQueryDriver::nativeError()` y su implementación en SQLite y MySQL.
- [x] Migrar los llamadores: `MySqlDatabaseManager::open()` y los tests. `SqlTableModel` no necesitó cambios.

### 2. Pool

- [x] Adaptar `SqlConnectionPoolTests` a `Result<T, std::string>` (falla a compilar hasta migrar).
- [x] Sustituir `SqlPoolResult` y migrar `SqlConnectionPool.h/.cpp`.

## Fuera de alcance

- Un tipo de error común a `File`, `Process` y la base de datos.
- Excepciones tipadas del trabajo del pool: el error del pool sigue siendo un `std::string`.

## Notas de trabajo

- Compilar con `SNF_ENABLE_SSL=ON` (`build/debug` ya lo tiene).
- MySQL: `docker compose -f lib/Database/test/docker-compose.test.yml up -d --wait`, y `down` al terminar.
- Pruebas solo de los binarios afectados, bajo 1 minuto.
