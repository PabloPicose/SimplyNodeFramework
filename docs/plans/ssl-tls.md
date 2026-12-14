# Plan: conexiones cifradas y certificados (SNFSsl)

Estado: fases 1 a 5 hechas.

## Objetivo

Ofrecer TLS y gestión de certificados con una API parecida a la de Qt (`QSslSocket`).

## Decisiones

- Módulo nuevo `lib/Ssl` (`SNFSsl`), activado con `SNF_ENABLE_SSL` (por defecto `OFF`), solo nativo. En Emscripten el TLS lo pone el navegador.
- Backend OpenSSL.
- OpenSSL trabaja sobre memory BIOs: `TcpSocket` sigue haciendo `recv`/`send` y OpenSSL solo transforma bytes. Así se conservan `MSG_NOSIGNAL` (un BIO de socket puede lanzar `SIGPIPE`) y el epoll actual.

## API

| Qt | SNF | Contenido |
|---|---|---|
| `QSslCertificate` | `SslCertificate` | PEM/DER, subject, issuer, SAN, validez, huella |
| `QSslKey` | `SslKey` | RSA/EC, passphrase |
| `QSslConfiguration` | `SslConfiguration` | cadena local, clave, CAs, modo de verificación, versión mínima (TLS 1.2), ALPN |
| `QSslError` | `SslError` | código y certificado |
| `QSslSocket` | `SslSocket` | `connectToHostEncrypted`, `startClientEncryption`, `startServerEncryption`, `ignoreSslErrors`; señales `encrypted`, `sslErrors` |
| `QSslServer` | `SslServer` | entrega sockets ya cifrados |

## Requisitos de diseño

- `bytesWritten` cuenta bytes en claro. `HttpServer` lo compara con lo enviado para cerrar la conexión.
- `sslErrors` se emite de forma síncrona (sin `post()`), para que `ignoreSslErrors()` funcione dentro del slot. Hasta resolver los errores no se envían datos de aplicación. El slot puede destruir el socket: protegerlo con `NodePtr`.
- Cliente: verificación obligatoria por defecto y CAs del sistema (`SSL_CTX_set_default_verify_paths`).
- Cliente: enviar SNI y verificar el nombre contra `HostAddress::host()`, con comprobación distinta para direcciones IP. OpenSSL no verifica el nombre si no se le pide.
- Servidor: no pide certificado de cliente salvo `VerifyPeer`, y entonces solo confía en `caCertificates`, no en las CAs del sistema.
- `SslServer`: límite de tiempo para el handshake (5 s por defecto); los handshakes en curso cuentan en `maxPendingConnections`.
- Cierre: vaciar los datos pendientes y enviar `close_notify` antes de cerrar el fd.

## Fases

### 1. Preparar SNFNetwork (sin OpenSSL)

- [x] Corregir la pérdida de datos en `TcpSocket::handleReadable()`: si llegan datos y FIN en la misma pasada, `applyDisconnectedState()` borra `m_readBuffer` sin emitir `readyRead`. Añadir test que lo reproduzca.
- [x] Quitar `final` de `TcpSocket` y añadir virtuales protegidos para bytes entrantes, bytes salientes, conexión establecida y cierre.
- [x] Añadir `createSocket(fd)` virtual en `TcpServer` (hoy `acceptPendingConnections()` hace `new TcpSocket`). Requiere quitar `final` de `TcpServer`.

### 2. Cliente TLS

- [x] Esqueleto de `lib/Ssl` y opción `SNF_ENABLE_SSL`.
- [x] `SslCertificate`, `SslKey`, `SslError`, `SslConfiguration`.
- [x] `SslSocket` en modo cliente.

### 3. Servidor TLS

- [x] `SslSocket::startServerEncryption` y `SslServer`.
- [x] Tests en loopback con certificados de prueba: válido, caducado, nombre erróneo y CA desconocida.

### 4. Protocolos superiores

- [x] HTTPS en `HttpServer`: recibe un `SslServer` por constructor, sin depender de OpenSSL.
- [x] `wss://` en `WebSocket` y `WebSocketServer`. El servidor recibe un `SslServer`; el cliente usa `connectToHostEncrypted` y, con `SNF_ENABLE_SSL`, `SNFWebSocket` enlaza `SNFSsl`.

### 5. Empaquetado y CI

- [x] `cmake/SNFSslConfig.cmake.in` con `find_dependency(OpenSSL)`.
- [x] Paquetes de desarrollo de OpenSSL en los workflows y `SNF_ENABLE_SSL` en el preset `actions`.

## Pendiente de decidir

- Nada. Versión mínima de OpenSSL: 1.1.1 (RHEL 8.10).
