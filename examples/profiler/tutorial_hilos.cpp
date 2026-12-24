// tutorial_hilos.cpp - Que se ve en el profiler segun como repartas el trabajo en hilos.
//
// La misma pizzeria de tutorial.cpp. Cada 3 segundos hay una escena, siempre en el mismo
// orden, y cada una usa una herramienta de SNF distinta:
//
//   1. TaskPool           tres tareas a la vez
//   2. PooledNode         tres avisos a la vez a un mismo nodo
//   3. PooledNode         seis avisos separados: el nodo cambia de hilo
//   4. moveToThreadPool   tres avisos a la vez a un nodo con hilo fijo
//   5. SQLite             una consulta que trabaja
//   6. MySQL              tres consultas que esperan, con solo dos conexiones
//
// Como mirarlo: abre http://<ip de esta maquina>:8765, pulsa "Pause", busca en "Events" la
// escena (categoria "Escena") y pulsala: el timeline salta a ese momento. Arriba del todo,
// "5 s" muestra una escena entera. Si no caben todos los hilos, usa la barra vertical que sale
// a la derecha del timeline.
//
// La escena 6 necesita un MySQL de pruebas (sin el, sale un aviso y las demas funcionan):
//
//   docker run -d --rm --name snf-profiler-mysql --tmpfs /var/lib/mysql \
//     -p 127.0.0.1:3307:3306 -e MYSQL_ROOT_PASSWORD=root -e MYSQL_DATABASE=test_db \
//     -e MYSQL_USER=test_user -e MYSQL_PASSWORD=test_pass mysql:8.4
//
// Se compila con -DSNF_ENABLE_SQLITE=ON, y la escena 6 ademas con -DSNF_ENABLE_MYSQL=ON.

#include <atomic>
#include <chrono>
#include <csignal>
#include <memory>
#include <stdexcept>
#include <string>
#include <thread>

#include "Profiler/Macros.h"
#include "SNFCore/Application.h"
#include "SNFCore/Connection.h"
#include "SNFCore/Logging.h"
#include "SNFCore/Node.h"
#include "SNFCore/NodePtr.h"
#include "SNFCore/PooledNode.h"
#include "SNFCore/TaskPool.h"
#include "SNFCore/Timer.h"
#include "SNFDatabase/SqlConnectionPool.h"
#include "SNFDatabase/SqlQuery.h"
#include "SNFDatabase/SqliteDatabase.h"
#ifdef TUTORIAL_MYSQL
#include "SNFDatabase/MySqlDatabase.h"
#endif

using namespace std::chrono_literals;

// Ocupa la CPU, como un calculo de verdad.
void trabajar(std::chrono::milliseconds tiempo)
{
    const auto fin = std::chrono::steady_clock::now() + tiempo;
    while (std::chrono::steady_clock::now() < fin) {
    }
}

// ── ESCENA 1: tareas de un TaskPool ───────────────────────────────────────────
// Se lanzan tres a la vez, y las tres corren A LA VEZ, cada una en un hilo.
//
//   ayudante 1   task > fregar
//   ayudante 2   task > fregar          las tres empiezan juntas
//   ayudante 3   task > fregar

void escenaTareas(snf::TaskPool& ayudantes)
{
    TRACE_MARK("Escena", "1. TaskPool: tres tareas a la vez, en tres hilos");
    for (int i = 0; i < 3; ++i) {
        (void) ayudantes.start([]() {
            // Nombra cada hilo una vez. Sin esto se llamarian "task-1", "task-2" y "task-3".
            static std::atomic<int> contador{0};
            thread_local const int numero = ++contador;
            SNF_PROFILER_THREAD_NAME("ayudante " + std::to_string(numero));

            TRACE_EVENT("cocina", "fregar");
            trabajar(200ms);
        });
    }
}

// ── ESCENA 2: un PooledNode ───────────────────────────────────────────────────
// Usa LOS MISMOS HILOS que las tareas, pero se ve distinto: la barra es "slot", no "task",
// porque lo que se ejecuta es un slot del nodo.
//
// Se le avisa tres veces a la vez, y los atiende DE UNO EN UNO y en orden. Por eso no
// necesita mutex. El hilo puede cambiar de un aviso a otro: le toca el que este libre.
//
//   ayudante 2   slot > apuntar venta | slot > apuntar venta | slot > apuntar venta
//
// Pulsa la tercera "slot": "in queue" es unos 400 ms, lo que tardaron las dos anteriores.

class Contable : public snf::PooledNode
{
public:
    void apuntarVenta(int)
    {
        TRACE_EVENT("oficina", "apuntar venta");
        trabajar(200ms);
        TRACE_MARK("Ventas", "venta apuntada");  // su punto sale en el hilo que la apunto
    }
};

// ── ESCENA 3: el mismo PooledNode, cambiando de hilo ──────────────────────────
// En la escena 2 los avisos llegan juntos y un solo hilo los atiende todos. Aqui llegan
// separados: entre uno y otro el nodo se queda sin nada que hacer y suelta el hilo. El
// siguiente aviso lo coge cualquiera que este libre.
//
//   ayudante 1   slot                      slot
//   ayudante 2          slot                      slot
//   ayudante 3                 slot                      slot
//
// Cada venta deja ademas un punto en su hilo, y otro arriba del todo.
//
// El orden no esta garantizado, y puede repetir hilo. Lo que nunca veras es dos "slot" del
// nodo a la vez.

// ── ESCENA 4: un nodo movido con moveToThreadPool() ───────────────────────────
// Tambien de uno en uno, pero SIEMPRE EN EL MISMO HILO, que tiene su propio EventLoop. Por
// eso encima de los "slot" hay ademas una barra "processing": una vuelta de ese EventLoop.
//
//   horno   processing > slot > cambiar temperatura
//
// El hilo se llamaria "pool-N". Como este nodo no cambia de hilo, puede ponerle nombre. Un
// PooledNode no deberia: comparte los hilos con todo lo que use ese TaskPool.

class Horno : public snf::Node
{
public:
    void update() override {}

    void cambiarTemperatura(int)
    {
        SNF_PROFILER_THREAD_NAME("horno");
        TRACE_EVENT("cocina", "cambiar temperatura");
        trabajar(200ms);
    }
};

// ── ESCENAS 5 y 6: bases de datos ─────────────────────────────────────────────
// Un SqlConnectionPool tiene un hilo por conexion, y cada submit() es una barra "job".
// Dentro, lo que tu midas, y dentro de eso las consultas, que salen solas como "query".
//
// El resultado vuelve al hilo principal: en "main" sale otra "slot", con "cobrar".

//
// "Counters" dibuja cuantas consultas faltan por contestar: con MySQL sube a 3, y baja segun
// llegan. Y en "Application", la RAM incluye los datos de SQLite, que "Memory" no ve porque
// SQLite los pide con malloc().

class Caja : public snf::Node
{
public:
    void update() override {}

    // Las dos se llaman solo en el hilo principal: no hace falta mutex.
    void preguntar() { TRACE_COUNTER("consultas pendientes", ++pendientes); }

    void cobrar(const snf::SqlPoolResult<std::string>& resultado)
    {
        TRACE_EVENT("sala", "cobrar");
        TRACE_COUNTER("consultas pendientes", --pendientes);
        if (resultado.isErr())
            sWarning() << "La base de datos ha fallado: " << resultado.error();
        else
            TRACE_MARK("Resultado", resultado.value());
    }

private:
    int pendientes = 0;
};

// La primera celda de la primera fila.
std::string leer(snf::SqlDatabase& base, const std::string& sql)
{
    snf::SqlQuery consulta(base);
    if (! consulta.exec(sql) || ! consulta.next()) throw std::runtime_error(consulta.errorString());
    return consulta.value(0);
}

// SQLite trabaja DENTRO de tu aplicacion, en tu CPU.
//
//   sqlite   job > mejor cliente > query, first row
//
// "query" es cortisima: SQLite no busca hasta que lees. El trabajo esta en "first row".
// Pulsala: casi todo es "working". Para que tarde menos, hay que mejorar la consulta.

void escenaSqlite(snf::SqlConnectionPool& sqlite, Caja& caja)
{
    TRACE_MARK("Escena", "5. SQLite: una consulta que trabaja en tu CPU");
    caja.preguntar();
    sqlite.submit(
        &caja,
        [](snf::SqlDatabase& base) {
            SNF_PROFILER_THREAD_NAME("sqlite");
            TRACE_EVENT("datos", "mejor cliente");
            return "mejor cliente: " +
                   leer(base, "SELECT cliente FROM ventas GROUP BY cliente ORDER BY SUM(euros * euros % 97) DESC");
        },
        [&caja](const snf::SqlPoolResult<std::string>& resultado) { caja.cobrar(resultado); });
}

// MySQL trabaja FUERA: tu hilo solo espera la respuesta.
//
//   mysql 1   job > pedir ingredientes > query
//   mysql 2   job > pedir ingredientes > query
//   mysql 1                              job > pedir ingredientes > query   (la tercera)
//
// Pulsa una "query": casi todo es "waiting". Y pulsa la tercera "job": "in queue" es unos
// 300 ms, porque solo hay dos conexiones y estaban ocupadas.

void escenaMysql(snf::SqlConnectionPool& mysql, Caja& caja)
{
    TRACE_MARK("Escena", "6. MySQL: tres consultas que esperan, con dos conexiones");
    for (int i = 0; i < 3; ++i) {
        caja.preguntar();
        mysql.submit(
            &caja,
            [](snf::SqlDatabase& base) {
                TRACE_EVENT("datos", "pedir ingredientes");
                // Una consulta lenta: el servidor tarda 300 ms en contestar.
                return "MySQL contesta: " + leer(base, "SELECT CONCAT('ingredientes', LEFT(SLEEP(0.3), 0))");
            },
            [&caja](const snf::SqlPoolResult<std::string>& resultado) { caja.cobrar(resultado); });
    }
}

int main(int argc, char** argv)
{
    // Con una ruta, ademas lo graba: snf_profiler_tutorial_hilos trazas/hilos.json
    if (argc > 1) SNF_PROFILER_RECORD(argv[1], 10'000'000, std::chrono::hours(48), 100'000'000);

    snf::Application app(argc, argv);
    app.watchUnixSignals({SIGINT, SIGTERM});
    app.unixSignal.connect([&app](int) { app.quit(); });

    Caja caja;

    // Los hilos de las escenas 1 y 2.
    snf::TaskPool ayudantes(3);

    auto* contable = new Contable();
    snf::Signal<int> venta;
    venta.connect(snf::NodePtr<Contable>(contable), &Contable::apuntarVenta);
    contable->moveToTaskPool(&ayudantes);

    auto* horno = new Horno();
    snf::Signal<int> temperatura;
    temperatura.connect(snf::NodePtr<Horno>(horno), &Horno::cambiarTemperatura);
    (void) horno->moveToThreadPool();

    snf::SqlConnectionPool::Options una;
    una.maxConnections = 1;
    snf::SqlConnectionPool sqlite([]() { return std::make_unique<snf::SqliteDatabase>(":memory:"); }, una);
    (void) sqlite.submit([](snf::SqlDatabase& base) {
        TRACE_EVENT("datos", "preparar ventas");
        (void) base.execute("CREATE TABLE ventas (cliente TEXT, euros INTEGER)");
        (void) base.execute(
            "WITH RECURSIVE n(i) AS (SELECT 1 UNION ALL SELECT i + 1 FROM n WHERE i < 1000000) "
            "INSERT INTO ventas SELECT 'cliente ' || (i % 50), i % 30 FROM n");
    });

#ifdef TUTORIAL_MYSQL
    snf::SqlConnectionPool::Options dos;
    dos.maxConnections = 2;
    snf::SqlConnectionPool mysql(
        []() {
            snf::MySqlDatabase::ConnectionOptions opciones;
            opciones.hostName = "127.0.0.1";
            opciones.port = 3307;
            opciones.databaseName = "test_db";
            opciones.userName = "test_user";
            opciones.password = "test_pass";
            opciones.connectTimeout = 2s;
            // Se llama una vez en el hilo de cada conexion: buen sitio para ponerle nombre.
            static std::atomic<int> conexiones{0};
            SNF_PROFILER_THREAD_NAME("mysql " + std::to_string(++conexiones));
            return std::make_unique<snf::MySqlDatabase>(opciones);
        },
        dos);
#endif

    // Para la escena 3: un aviso cada 300 ms, hasta seis.
    int avisos = 0;
    snf::Timer goteo;
    goteo.timeout.connect([&]() {
        venta.emit(avisos);
        if (--avisos == 0) goteo.stop();
    });

    snf::Timer reloj;
    reloj.timeout.connect([&, escena = 0]() mutable {
        TRACE_EVENT("sala", "empezar escena");
        switch (escena++ % 6) {
        case 0:
            escenaTareas(ayudantes);
            break;
        case 1:
            TRACE_MARK("Escena", "2. PooledNode: tres avisos, de uno en uno");
            for (int i = 0; i < 3; ++i) venta.emit(i);
            break;
        case 2:
            TRACE_MARK("Escena", "3. PooledNode: seis avisos separados, cambia de hilo");
            avisos = 6;
            goteo.start(300ms);
            break;
        case 3:
            TRACE_MARK("Escena", "4. moveToThreadPool: tres avisos, siempre en el mismo hilo");
            for (int i = 0; i < 3; ++i) temperatura.emit(i);
            break;
        case 4:
            escenaSqlite(sqlite, caja);
            break;
        case 5:
#ifdef TUTORIAL_MYSQL
            escenaMysql(mysql, caja);
#endif
            break;
        }
    });
    reloj.start(3s);

    return app.run();
}
