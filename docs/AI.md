# SimplyNodeFramework: catalog for coding assistants

Read this before writing code on top of SNF. If SNF already provides something, use it instead of writing
your own or reaching for Qt, Boost or raw POSIX. This file only says what exists; open the header for the
exact signatures. Everything is in `namespace snf` (widgets in `snf::widgets`).

## Rules that are easy to get wrong

- Create one `Application` first, then `return app.run();`.
- `Node` is the base of the ownership tree: a parent destroys its children. Create with `new` when a node
  has a parent or calls `deleteLater()`.
- Delete nodes with `deleteLater()`, never `delete` from a slot.
- Keep references to nodes you do not own in `NodePtr<T>`, not in raw pointers.
- Signals are `Signal<Args...>` members, connected with `connect()`. There is no MOC and no `emit` keyword.
- The default `ConnectionType` is `Auto`: direct on the receiver's thread, queued from any other.
  Pass a `NodePtr` receiver, otherwise the slot runs on the emitter's thread.
- Never block an event loop. Heavy work goes to `TaskPool`.
- Errors: a call that can fail for a reason the caller can act on returns `Result<T, E>` (`listen`, `bind`,
  `File::open`, `JsonDocument::load`, `Process::start`, `moveToThread`, `ThreadPool::start`...). It is
  `[[nodiscard]]`: check it, or write `(void)` when ignoring is intended. `E` says why: `NetworkError`,
  `File::Error`, `PoolError`, `MoveError`... Failures that happen later, on an event loop, arrive through the
  `errorOccurred` signal. A plain `bool` is only for yes/no answers and for operations with one failure cause
  (`remove`, `Logger::flush`).
  Names have no `try` prefix, except `File::tryWrite`, `File::tryReadAll` and `JsonDocument::tryParse`
  (`parse` throws). `SnmpTrapReceiver::start` still returns `bool`.
- A job that fails on a pool is not a `Result`: with `AsyncTaskSequence`, read `taskError(id)` or connect
  `taskFailed`. A failed job cancels the jobs that depend on it.
- `moveToThreadPool()` pins a node to one thread. To spread work, derive from `PooledNode` and call
  `moveToTaskPool()`. `Process` cannot live in a `PooledNode`.

## SNFCore

| Need | Use | Header |
| --- | --- | --- |
| Application, main loop, Unix signals (`unixSignal`) | `Application` | `<SNFCore/Application.h>` |
| Object with owner and lifetime | `Node` | `<SNFCore/Node.h>` |
| Safe reference to a node | `NodePtr<T>` | `<SNFCore/NodePtr.h>` |
| Signals and slots | `Signal<Args...>`, `Connection` | `<SNFCore/Connection.h>` |
| Repeating or one-shot timer | `Timer`, `Timer::singleShot` | `<SNFCore/Timer.h>` |
| Post work to a thread | `EventLoop::post` | `<SNFCore/EventLoop.h>` |
| Background job | `TaskPool::globalInstance()->start` | `<SNFCore/TaskPool.h>` |
| Node served by any free thread | `PooledNode` | `<SNFCore/PooledNode.h>` |
| Node pinned to a worker thread | `ThreadPool`, `Node::moveToThreadPool` | `<SNFCore/ThreadPool.h>` |
| Job object with a `finished` signal | `Runnable` | `<SNFCore/Runnable.h>` |
| Graph of dependent jobs on a pool; a failed job cancels its dependents | `AsyncTaskSequence`, `AsyncTask` | `<SNFCore/AsyncTaskSequence.h>`, `<SNFCore/AsyncTask.h>` |
| Value that arrives later, chained with `then` | `AsyncResult<T>` | `<SNFCore/AsyncResult.h>` |
| Recoverable error | `Result<T, E>` | `<SNFCore/Result.h>` |
| Dynamically typed value | `Variant` | `<SNFCore/Variant.h>` |
| Byte buffer with a read offset | `ByteArray` | `<SNFCore/ByteArray.h>` |
| Read-only view of contiguous data | `Span<const T>` | `<SNFCore/Span.h>` |
| Read, write, remove files | `File` | `<SNFCore/File.h>` |
| Watch your own file descriptor (Linux) | `IOEvent` | `<SNFCore/IOEvent.h>` |
| Base of your own byte stream device (Linux) | `StreamDevice` | `<SNFCore/StreamDevice.h>` |
| Read or write one end of a pipe (Linux) | `Pipe` | `<SNFCore/Pipe.h>` |
| Own a POSIX file descriptor | `FileDescriptor` | `<SNFCore/FileDescriptor.h>` |
| Temporary file | `TempFile` | `<SNFCore/TempFile.h>` |
| Base of a device that reads and writes bytes | `IODevice` | `<SNFCore/IODevice.h>` |
| Why a pool refused a task | `PoolError` | `<SNFCore/PoolError.h>` |
| INI configuration | `IniParser` | `<SNFCore/IniParser.h>` |
| CSV files and text | `CsvParser` | `<SNFCore/CsvParser.h>` |
| Command line arguments | `CommandLineParser` | `<SNFCore/CommandLineParser.h>` |
| One command line option | `CommandLineOption` | `<SNFCore/CommandLineOption.h>` |
| Child processes | `Process` | `<SNFCore/Process.h>` |
| Elapsed time | `TimeLapse` | `<SNFCore/TimeLapse.h>` |
| Per-thread instance of a value | `ThreadStorage<T>` | `<SNFCore/ThreadStorage.h>` |
| Table data for views | `AbstractTableModel` | `<SNFCore/AbstractTableModel.h>` |
| Cell position in a model | `ModelIndex` | `<SNFCore/ModelIndex.h>` |

### Logging

Use `sDebug()`, `sInfo()`, `sWarning()`, `sError()`, `sCritical()` from `<SNFCore/Logging.h>`, not `std::cout`.
Add sinks with `app.logger().addSink(...)`. See [guides/logging.md](guides/logging.md).

| Need | Header |
| --- | --- |
| Central logger | `<SNFCore/Logger.h>` |
| Console output | `<SNFCore/ConsoleLogSink.h>` |
| Rotating log files | `<SNFCore/RotatingFileLogSink.h>` |
| Receive log messages as a signal | `<SNFCore/SignalLogSink.h>` |
| Custom sink | `<SNFCore/LogSink.h>` |
| Log record and level | `<SNFCore/LogMessage.h>`, `<SNFCore/LogLevel.h>` |

### Advanced and internal

Application code rarely needs these: `<SNFCore/Executor.h>`, `<SNFCore/Strand.h>`,
`<SNFCore/WorkerSelectionPolicy.h>` (custom `ThreadPool` placement), `<SNFCore/IoService.h>`,
`<SNFCore/TimerService.h>`, `<SNFCore/EpollPoller.h>`, `<SNFCore/NodeRegistry.h>`,
`<SNFCore/NodeLifetimeBlock.h>`. Internal, not installed: `<SNFCore/ProfilerHooks.h>`.

## SNFNetwork (Linux)

| Need | Use | Header |
| --- | --- | --- |
| TCP server | `TcpServer` | `<SNFNetwork/TcpServer.h>` |
| TCP client or accepted socket | `TcpSocket` | `<SNFNetwork/TcpSocket.h>` |
| UDP, multicast | `UdpSocket` | `<SNFNetwork/UdpSocket.h>` |
| Received UDP datagram | `NetworkDatagram` | `<SNFNetwork/NetworkDatagram.h>` |
| Unix domain sockets | `LocalServer`, `LocalSocket` | `<SNFNetwork/LocalServer.h>`, `<SNFNetwork/LocalSocket.h>` |
| Host or address | `HostAddress` | `<SNFNetwork/HostAddress.h>` |
| Cause of a failed network call | `NetworkError` | `<SNFNetwork/NetworkError.h>` |

`<SNFNetwork/ByteArray.h>` and `<SNFNetwork/IOEvent.h>` only forward to `<SNFCore/ByteArray.h>` and `<SNFCore/IOEvent.h>`.
Internal: `<SNFNetwork/OwnerCall.h>`, `<SNFNetwork/AcceptPause.h>`.

## SNFHttpServer and SNFHttpClient (Linux)

| Need | Use | Header |
| --- | --- | --- |
| HTTP server, static files, protocol upgrade | `HttpServer` | `<SNFHttpServer/HttpServer.h>` |
| Request and response | `HttpRequest`, `HttpResponse` | `<SNFHttpServer/HttpRequest.h>`, `<SNFHttpServer/HttpResponse.h>` |
| Asynchronous HTTP client, no TLS | `HttpClient` | `<SNFHttpClient/HttpClient.h>` |
| Parsers, normally internal | `HttpRequestParser`, `HttpResponseParser` | `<SNFHttpServer/HttpRequestParser.h>`, `<SNFHttpClient/HttpResponseParser.h>` |

## SNFWebSocket (Linux and WebAssembly)

| Need | Use | Header |
| --- | --- | --- |
| WebSocket client or accepted peer | `WebSocket` | `<SNFWebSocket/WebSocket.h>` |
| WebSocket server | `WebSocketServer` | `<SNFWebSocket/WebSocketServer.h>` |

Internal: `<SNFWebSocket/WebSocketBackend.h>`, `<SNFWebSocket/WebSocketFrame.h>`,
`<SNFWebSocket/WebSocketHandshake.h>`.

## SNFSsl (`SNF_ENABLE_SSL`, Linux)

| Need | Use | Header |
| --- | --- | --- |
| TLS client or accepted socket, STARTTLS | `SslSocket` | `<SNFSsl/SslSocket.h>` |
| TLS server | `SslServer` | `<SNFSsl/SslServer.h>` |
| Certificates, key and verification settings | `SslConfiguration` | `<SNFSsl/SslConfiguration.h>` |
| Certificate and private key | `SslCertificate`, `SslKey` | `<SNFSsl/SslCertificate.h>`, `<SNFSsl/SslKey.h>` |
| Verification failure | `SslError` | `<SNFSsl/SslError.h>` |

HTTPS and `wss://` server: pass an `SslServer` to the `HttpServer` or `WebSocketServer` constructor.
`wss://` client: `WebSocket::connectToHostEncrypted()`.

## SNFJson

Do not include nlohmann/json directly.

| Need | Use | Header |
| --- | --- | --- |
| Parse, load, save | `JsonDocument` | `<SNFJson/JsonDocument.h>` |
| Values | `JsonValue`, `JsonObject`, `JsonArray` | `<SNFJson/JsonValue.h>`, `<SNFJson/JsonObject.h>`, `<SNFJson/JsonArray.h>` |
| Parse error details | `JsonParseError` | `<SNFJson/JsonParseError.h>` |
| Convert to and from `Variant` | `toVariant`, `toJsonValue` | `<SNFJson/JsonVariant.h>` |

Internal: `<SNFJson/JsonStorage.h>`.

## SNFDatabase (`SNF_ENABLE_SQLITE`, `SNF_ENABLE_MYSQL`)

| Need | Use | Header |
| --- | --- | --- |
| Common database interface | `SqlDatabase` | `<SNFDatabase/SqlDatabase.h>` |
| SQLite | `SqliteDatabase` | `<SNFDatabase/SqliteDatabase.h>` |
| MySQL, ping, reconnect, TLS, client and server versions | `MySqlDatabase` | `<SNFDatabase/MySqlDatabase.h>` |
| Queries and prepared statements | `SqlQuery` | `<SNFDatabase/SqlQuery.h>` |
| Queries off the event loop | `SqlConnectionPool` | `<SNFDatabase/SqlConnectionPool.h>` |
| Editable table model | `SqlTableModel` | `<SNFDatabase/SqlTableModel.h>` |
| Supplier of a database instance | `SqlDatabaseProvider`, `MySqlDatabaseManager` | `<SNFDatabase/SqlDatabaseProvider.h>`, `<SNFDatabase/MySqlDatabaseManager.h>` |

## SNFSnmp (`SNF_ENABLE_SNMP`, Linux)

| Need | Use | Header |
| --- | --- | --- |
| SNMPv3 get, set, walk | `SnmpV3Session` | `<SNFSnmp/SnmpV3Session.h>` |
| Receive traps | `SnmpTrapReceiver` | `<SNFSnmp/SnmpTrapReceiver.h>` |
| Configuration and credentials | `SnmpV3Config`, `SnmpV3Credentials` | `<SNFSnmp/SnmpV3Config.h>`, `<SNFSnmp/SnmpV3Credentials.h>` |
| Data types | OID, value, variable binding, trap | `<SNFSnmp/SnmpOid.h>`, `<SNFSnmp/SnmpValue.h>`, `<SNFSnmp/SnmpVarBind.h>`, `<SNFSnmp/SnmpTrapInfo.h>`, `<SNFSnmp/SnmpTypes.h>` |

## SNFWidgets (Dear ImGui, desktop and WebAssembly)

| Need | Header |
| --- | --- |
| Application window and frame loop | `<SNFWidgets/ApplicationNode.h>`, `<SNFWidgets/WebApplicationNode.h>` |
| Base widget | `<SNFWidgets/Widget.h>` |
| Window, popup, modal | `<SNFWidgets/Window.h>` |
| Layouts | `<SNFWidgets/Layout.h>`, `<SNFWidgets/Splitter.h>`, `<SNFWidgets/ScrollArea.h>` |
| Verify a screen headless (overlaps, overflow) | `<SNFWidgets/LayoutCheck.h>`, `checkLayout()` |
| Pages | `<SNFWidgets/Tabs.h>`, `<SNFWidgets/StackedWidget.h>` |
| Text | `<SNFWidgets/Label.h>`, `<SNFWidgets/LineEdit.h>`, `<SNFWidgets/TextEdit.h>` |
| Buttons and choices | `<SNFWidgets/PushButton.h>`, `<SNFWidgets/CheckBox.h>`, `<SNFWidgets/RadioButton.h>`, `<SNFWidgets/ComboBox.h>` |
| Numbers and progress | `<SNFWidgets/SpinBox.h>`, `<SNFWidgets/Slider.h>`, `<SNFWidgets/ProgressBar.h>` |
| Dialogs and files | `<SNFWidgets/MessageBox.h>`, `<SNFWidgets/FileOpenButton.h>`, `<SNFWidgets/FileSaveButton.h>` |
| Table view and form binding | `<SNFWidgets/TableView.h>`, `<SNFWidgets/DataWidgetMapper.h>` |
| Dear ImGui demo | `<SNFWidgets/ImGuiDemoWindow.h>` |

## SNFProfiler (`SNF_ENABLE_PROFILING`, Linux)

Link `SNFProfiler` and use the macros unconditionally, without `#ifdef`. With
`SNF_ENABLE_PROFILING=OFF`, and always on WebAssembly, the target only provides
`<Profiler/Macros.h>` and the macros do nothing, not even evaluate their arguments.

| Need | Header |
| --- | --- |
| `TRACE_EVENT` and memory macros (each `Timer` timeout, pool task and queued slot already shows as a `timer`, `task` or `slot` bar, and each database query and `SqlConnectionPool` job as `query` and `job`: put `TRACE_EVENT` inside to name it); `SNF_PROFILER_SET_PORT(port)` before creating the `Application` (default 8765); `TRACE_MARK(category, text)` for one-off events, next to the `Logger` messages; `TRACE_COUNTER(name, value)` for a graph of a number (hold its mutex if several threads change it); `SNF_PROFILER_THREAD_NAME(name)` and `SNF_PROFILER_THREAD_INFO(text)` (its tooltip); `SNF_PROFILER_RECORD(path, maxFileBytes, maxAge, maxTotalBytes)` to record on disk, limits optional, gzip (`.gz`) when built with zlib; the dashboard opens recordings with its "Recordings" button | `<Profiler/Macros.h>` |
| Web dashboard and its data stream, on one port | `<Profiler/ProfilerServer.h>` |
| CPU and memory of the application, and CPU, memory and network of the host | `<Profiler/SysMonitor.h>` |

Internal: `<Profiler/TraceEvent.h>`, `<Profiler/TraceBuffer.h>`, `<Profiler/MemoryTracker.h>`,
`<Profiler/ProfilerNode.h>`, `<Profiler/Serialization.h>`, `<Profiler/integration.h>`.
