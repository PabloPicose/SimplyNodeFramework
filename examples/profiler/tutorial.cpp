// tutorial.cpp - Aprende a usar el profiler con una pizzeria.
//
// Un camarero (el hilo principal) apunta un pedido por segundo. Dos cocineros (un
// TaskPool de dos hilos) hacen las pizzas. Cada paso del codigo dice que mirar en
// el dashboard.
//
//   snf_profiler_tutorial            y abre http://<ip de esta maquina>:8765
//   nc <ip de esta maquina> 9000     escribe tu nombre para pedir una pizza
//   snf_profiler_tutorial trazas/pizzeria.json    lo mismo, y lo graba en disco (paso 6)
//
// Los dos puertos escuchan en todas las interfaces IPv4.

#include <atomic>
#include <chrono>
#include <csignal>
#include <cstdio>
#include <string>
#include <thread>

#include "Profiler/Macros.h"
#include "SNFCore/Application.h"
#include "SNFCore/Connection.h"
#include "SNFCore/Logging.h"
#include "SNFCore/Node.h"
#include "SNFCore/NodePtr.h"
#include "SNFCore/TaskPool.h"
#include "SNFCore/Timer.h"
#include "SNFNetwork/HostAddress.h"
#include "SNFNetwork/TcpServer.h"
#include "SNFNetwork/TcpSocket.h"

using namespace std::chrono_literals;

// ── PASO 1: medir cuanto tarda algo ───────────────────────────────────────────
// TRACE_EVENT("categoria", "nombre") mide desde esa linea hasta el final de la
// funcion. No hay que hacer nada mas.
//
// Mira "Statistics": en la fila "amasar", "calls" son las veces que se ha
// ejecutado y "avg" lo que tarda de media: unos 100 ms.

void amasar()
{
    TRACE_EVENT("cocina", "amasar");
    // Trabaja de verdad: ocupa la CPU 100 ms. Las demas solo esperan (sleep_for).
    const auto fin = std::chrono::steady_clock::now() + 100ms;
    while (std::chrono::steady_clock::now() < fin) {
    }
}

void ponerIngredientes()
{
    TRACE_EVENT("cocina", "poner ingredientes");
    std::this_thread::sleep_for(50ms);
}

void hornear(bool familiar)
{
    TRACE_EVENT("cocina", "hornear");
    std::this_thread::sleep_for(familiar ? 900ms : 300ms);
}

// ── PASO 2: ver que hay dentro de que ─────────────────────────────────────────
// "hacer pizza" llama a las tres funciones anteriores, que tambien se miden.
//
// Mira "Trace Timeline": cada barra es una ejecucion, y su ancho es lo que tardo.
// Debajo de "hacer pizza" estan "amasar", "poner ingredientes" y "hornear".
// Pulsa una barra para ver el detalle: "working" es el tiempo que uso la CPU y
// "waiting" el que solo espero. "amasar" trabaja; "hornear" espera.
//
// Encima de "hacer pizza" hay una barra "task", y encima de "apuntar pedido", una "timer".
// Salen solas: SNF las pone en cada timer y en cada tarea. Lo que midas dentro les da
// nombre. Pulsa una "task": "in queue" es lo que espero a que hubiera un cocinero libre.
//
// En "Statistics", "total" de "hacer pizza" incluye a las tres. "self" no: es casi
// cero, porque esta funcion no hace nada por si misma.

// ── Avisar a otro hilo ────────────────────────────────────────────────────────
// El cocinero avisa con una senal, y quien sirve es el camarero, en el hilo principal.
// Como estan en hilos distintos, SNF deja el aviso en cola.
//
// Mira "main": al terminar cada pizza sale una barra "slot", y dentro "servir". Pulsa la
// "slot": "in queue" es lo que tardo el camarero en atender el aviso.
//
// Si solo quieres ver lo que mides tu, pulsa "automatic bars" para ocultar las de SNF.

class Camarero : public snf::Node
{
public:
    snf::Signal<std::string> pizzaLista;

    Camarero() { pizzaLista.connect(snf::NodePtr<Camarero>(this), &Camarero::servir); }

    void update() override {}

    // ── Contar cuanto hay de algo ─────────────────────────────────────────────
    // TRACE_COUNTER dibuja un numero tuyo en el tiempo. Mira "Counters": sube al apuntar un
    // pedido y baja al servirlo. Si subiera sin parar, harian falta mas cocineros.
    //
    // Solo cambia en el hilo principal, asi que no necesita mutex.
    void pedidoNuevo() { TRACE_COUNTER("pizzas pendientes", ++pendientes); }

private:
    int pendientes = 0;

    void servir(std::string cliente)
    {
        TRACE_EVENT("sala", "servir");
        TRACE_MARK("Servidas", cliente + " ya come");
        TRACE_COUNTER("pizzas pendientes", --pendientes);
    }
};

void hacerPizza(Camarero& camarero, const std::string& cliente, bool familiar)
{
    // ── PASO 3: poner nombre a un hilo ────────────────────────────────────────
    // Mira a la izquierda de "Trace Timeline": "cocinero 1" y "cocinero 2". El
    // hilo principal se llama "main" sin hacer nada: es el camarero.
    static std::atomic<int> cocineros{0};
    thread_local const int numero = ++cocineros;
    SNF_PROFILER_THREAD_NAME("cocinero " + std::to_string(numero));

    // Y esto explica para que sirve: pon el raton sobre "cocinero 1" para leerlo.
    // Debajo del nombre sale la CPU que gasta de media. Es poca, y casi toda de "amasar":
    // durante "hornear" el cocinero solo espera. Una barra larga no siempre es trabajo.
    SNF_PROFILER_THREAD_INFO("Hace las pizzas de una en una");

    {
        TRACE_EVENT("cocina", "hacer pizza");
        amasar();
        ponerIngredientes();
        hornear(familiar);
    }

    // ── PASO 4: apuntar que ha pasado algo ────────────────────────────────────
    // TRACE_MARK no mide: deja un punto en el momento en que ocurre, con texto.
    //
    // Lo primero es la categoria: el nombre que quieras. Cada una sale con su color.
    //
    // Mira "Events": elige "Pizzas" en la lista de categorias, o escribe "paco" en
    // el filtro, y veras solo eso. Pulsa una fila y se resalta ese momento en las
    // graficas.
    TRACE_MARK("Pizzas", "lista la de " + cliente);
    camarero.pizzaLista.emit(cliente);
}

void apuntarPedido(snf::TaskPool& cocina, Camarero& camarero, const std::string& cliente, bool familiar)
{
    TRACE_EVENT("sala", "apuntar pedido");
    TRACE_MARK("Pedidos", cliente + (familiar ? " pide una familiar" : " pide una normal"));
    camarero.pedidoNuevo();

    // ── PASO 5: los logs salen solos ──────────────────────────────────────────
    // Mira "Events": los avisos aparecen en amarillo, sin usar ninguna macro.
    //
    // Las familiares tardan el triple en el horno. En "Statistics", "hornear" lo
    // delata: "max" (la mas lenta) es mucho mayor que "avg" (la media).
    if (familiar) sWarning() << "la pizza de " << cliente << " va a tardar";

    (void) cocina.start([&camarero, cliente, familiar]() { hacerPizza(camarero, cliente, familiar); });
}

int main(int argc, char** argv)
{
    // ── PASO 6: guardar lo que pasa, para verlo despues ───────────────────────
    // Archivos de 10 MB, los ultimos 2 dias y nunca mas de 100 MB. Va antes de crear la
    // Application.
    //
    // Pulsa "Recordings: choose a time" y elige "Since it started": veras todo desde el
    // arranque, aunque abrieras la pagina mucho despues.
    if (argc > 1) SNF_PROFILER_RECORD(argv[1], 10'000'000, std::chrono::hours(48), 100'000'000);

    snf::Application app(argc, argv);  // arranca tambien el dashboard
    app.watchUnixSignals({SIGINT, SIGTERM});
    app.unixSignal.connect([&app](int) { app.quit(); });

    SNF_PROFILER_THREAD_INFO("El camarero: apunta los pedidos");

    Camarero camarero;
    snf::TaskPool cocina(2);  // despues: al salir termina antes que el camarero

    // Un pedido por segundo. Uno de cada cinco es una pizza familiar.
    snf::Timer reloj;
    reloj.timeout.connect([&cocina, &camarero, pedido = 0]() mutable {
        static const char* const kClientes[] = {"paco", "lola", "manolo"};
        apuntarPedido(cocina, camarero, kClientes[pedido % 3], pedido % 5 == 4);
        ++pedido;
    });
    reloj.start(1s);

    // Los pedidos que llegan por red: cada linea es el nombre de un cliente.
    snf::TcpServer puerta;
    puerta.newConnection.connect([&]() {
        while (puerta.hasPendingConnections()) {
            snf::TcpSocket* visita = puerta.nextPendingConnection();
            visita->write("Escribe tu nombre para pedir una pizza:\n");
            visita->readyRead.connect([&cocina, &camarero, visita]() {
                std::string nombre = visita->readAll().toString();
                nombre.erase(nombre.find_last_not_of("\r\n") + 1);
                if (nombre.empty()) return;
                apuntarPedido(cocina, camarero, nombre, false);
                visita->write("Oido, " + nombre + ". Mira \"Events\" en el dashboard.\n");
            });
            visita->disconnected.connect([visita]() { visita->deleteLater(); });
        }
    });
    if (puerta.listen(snf::HostAddress::AnyIPv4, 9000).isErr()) std::puts("El puerto 9000 esta ocupado");

    return app.run();
}
