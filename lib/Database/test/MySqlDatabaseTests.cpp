#include <arpa/inet.h>
#include <gtest/gtest.h>
#include <netdb.h>
#include <netinet/in.h>
#include <poll.h>
#include <sys/socket.h>
#include <unistd.h>

#include <atomic>
#include <cstdint>
#include <cstdlib>
#include <functional>
#include <future>
#include <limits>
#include <memory>
#include <set>
#include <stdexcept>
#include <string>
#include <thread>
#include <vector>

#include "PooledDatabaseWorker.h"
#include "SNFCore/Application.h"
#include "SNFCore/EventLoop.h"
#include "SNFCore/Node.h"
#include "SNFCore/Runnable.h"
#include "SNFCore/TaskPool.h"
#include "SNFCore/ThreadPool.h"
#include "SNFDatabase/MySqlDatabase.h"
#include "SNFDatabase/MySqlDatabaseManager.h"
#include "SNFDatabase/SqlConnectionPool.h"
#include "SNFDatabase/SqlQuery.h"
#include "SNFDatabase/SqlTableModel.h"

using namespace snf;
using namespace std::chrono_literals;

namespace {

class MySqlDatabaseTest : public ::testing::Test
{
public:
    void SetUp() override { app = new Application(0, nullptr); }

    void TearDown() override
    {
        delete app;
        app = nullptr;
    }

    Application* app = nullptr;
};

std::string envOr(const char* name, std::string fallback)
{
    const char* value = std::getenv(name);
    return value != nullptr && value[0] != '\0' ? std::string(value) : std::move(fallback);
}

unsigned int envPortOr(const char* name, unsigned int fallback)
{
    const char* value = std::getenv(name);
    if (value == nullptr || value[0] == '\0') {
        return fallback;
    }

    try {
        return static_cast<unsigned int>(std::stoul(value));
    } catch (...) {
        return fallback;
    }
}

MySqlDatabase::ConnectionOptions testOptions()
{
    MySqlDatabase::ConnectionOptions options;
    options.hostName = envOr("SNF_MYSQL_HOST", "127.0.0.1");
    options.port = envPortOr("SNF_MYSQL_PORT", 3307);
    options.databaseName = envOr("SNF_MYSQL_DATABASE", "test_db");
    options.userName = envOr("SNF_MYSQL_USER", "test_user");
    options.password = envOr("SNF_MYSQL_PASSWORD", "test_pass");
    return options;
}

bool resetSchema(MySqlDatabase& database)
{
    return database.execute("SET FOREIGN_KEY_CHECKS = 0")
        && database.execute("DROP TABLE IF EXISTS orders")
        && database.execute("DROP TABLE IF EXISTS users")
        && database.execute("SET FOREIGN_KEY_CHECKS = 1")
        && database.execute(
            "CREATE TABLE users ("
            "id BIGINT UNSIGNED NOT NULL AUTO_INCREMENT,"
            "email VARCHAR(255) NOT NULL,"
            "name VARCHAR(100) NOT NULL,"
            "status ENUM('active', 'disabled') NOT NULL DEFAULT 'active',"
            "created_at TIMESTAMP NOT NULL DEFAULT CURRENT_TIMESTAMP,"
            "PRIMARY KEY (id),"
            "UNIQUE KEY uq_users_email (email),"
            "CHECK (CHAR_LENGTH(name) >= 2)"
            ") ENGINE=InnoDB")
        && database.execute(
            "CREATE TABLE orders ("
            "id BIGINT UNSIGNED NOT NULL AUTO_INCREMENT,"
            "user_id BIGINT UNSIGNED NOT NULL,"
            "reviewed_by_user_id BIGINT UNSIGNED NULL,"
            "order_number VARCHAR(32) NOT NULL,"
            "amount_cents INT UNSIGNED NOT NULL,"
            "status ENUM('pending', 'paid', 'cancelled') NOT NULL DEFAULT 'pending',"
            "created_at TIMESTAMP NOT NULL DEFAULT CURRENT_TIMESTAMP,"
            "PRIMARY KEY (id),"
            "UNIQUE KEY uq_orders_order_number (order_number),"
            "KEY idx_orders_user_id (user_id),"
            "KEY idx_orders_reviewed_by_user_id (reviewed_by_user_id),"
            "CONSTRAINT fk_orders_user FOREIGN KEY (user_id) REFERENCES users(id) "
            "ON DELETE CASCADE ON UPDATE RESTRICT,"
            "CONSTRAINT fk_orders_reviewed_by_user FOREIGN KEY (reviewed_by_user_id) REFERENCES users(id) "
            "ON DELETE SET NULL ON UPDATE RESTRICT,"
            "CHECK (amount_cents > 0)"
            ") ENGINE=InnoDB")
        && database.execute(
            "INSERT INTO users (email, name, status) VALUES "
            "('alice@example.com', 'Alice', 'active'),"
            "('bob@example.com', 'Bob', 'active'),"
            "('disabled@example.com', 'Disabled User', 'disabled')")
        && database.execute(
            "INSERT INTO orders (user_id, reviewed_by_user_id, order_number, amount_cents, status) VALUES "
            "(1, 2, 'ORD-0001', 1299, 'pending'),"
            "(1, NULL, 'ORD-0002', 4999, 'paid'),"
            "(2, 1, 'ORD-0003', 2500, 'cancelled')");
}

class WorkerNode : public Node
{
public:
    using Node::Node;

};

// Nodes may only be destroyed on their owner thread. Nodes moved to a pool
// worker are therefore deleted through this helper, which runs the delete on
// the owner loop and waits for it (also when a test returns early).
void destroyOnOwnerThread(Node* node)
{
    if (! node) {
        return;
    }
    EventLoop* loop = node->ownerEventLoop();
    if (! loop || loop->isInThisThread() || ! loop->isRunning()) {
        delete node;
        return;
    }
    auto done = std::make_shared<std::promise<void>>();
    std::future<void> future = done->get_future();
    loop->post([node, done]() {
        delete node;
        done->set_value();
    });
    future.wait();
}

struct DestroyOnOwnerThread
{
    void operator()(Node* node) const { destroyOnOwnerThread(node); }
};

template <typename T>
using OwnerThreadNode = std::unique_ptr<T, DestroyOnOwnerThread>;

struct WorkerCapture
{
    bool ok{false};
    std::thread::id threadId{};
    const MySqlDatabase* database{nullptr};
    std::string connectionId;
    std::string error;
};

class DoSomeSql final : public Node
{
public:
    explicit DoSomeSql(MySqlDatabaseManager& manager)
        : m_manager(manager)
    {
        sendPetition.connect(NodePtr<DoSomeSql>(this), &DoSomeSql::onSendPetition, ConnectionType::Queued);
    }

    Signal<std::string> sendPetition;
    Signal<std::thread::id, std::vector<std::string>> dataReady;
    Signal<std::string> error;

protected:
    void update() override {}

private:
    void onSendPetition(std::string userEmail)
    {
        MySqlDatabase& database = m_manager.database();
        if (! database.isOpen() && ! database.open()) {
            error.emit(database.errorString());
            return;
        }

        SqlQuery query(database);
        if (! query.exec(
                "SELECT orders.order_number "
                "FROM orders INNER JOIN users ON users.id = orders.user_id "
                "WHERE users.email = '" + userEmail + "' "
                "ORDER BY orders.order_number")) {
            error.emit(query.errorString());
            return;
        }

        std::vector<std::string> orderNumbers;
        while (query.next()) {
            orderNumbers.push_back(query.value(0));
        }

        dataReady.emit(std::this_thread::get_id(), std::move(orderNumbers));
    }

private:
    MySqlDatabaseManager& m_manager;
};

class PetitionResultReceiver final : public Node
{
public:
    void onData(std::thread::id workerThread, std::vector<std::string> values)
    {
        callbackThread = std::this_thread::get_id();
        queryThread = workerThread;
        rows = std::move(values);
        completed = true;
        if (EventLoop* loop = ownerEventLoop()) {
            loop->post([loop]() { loop->stop(); });
        }
    }

    void onError(std::string message)
    {
        callbackThread = std::this_thread::get_id();
        errorMessage = std::move(message);
        completed = true;
        if (EventLoop* loop = ownerEventLoop()) {
            loop->post([loop]() { loop->stop(); });
        }
    }

    bool completed{false};
    std::thread::id queryThread{};
    std::thread::id callbackThread{};
    std::vector<std::string> rows;
    std::string errorMessage;

protected:
    void update() override {}
};

WorkerCapture captureCurrentWorkerDatabase(MySqlDatabaseManager& manager, WorkerNode& node)
{
    auto promise = std::make_shared<std::promise<WorkerCapture>>();
    std::future<WorkerCapture> future = promise->get_future();

    EventLoop* loop = node.ownerEventLoop();
    if (loop == nullptr) {
        return {false, {}, nullptr, {}, "Worker node has no owner event loop"};
    }

    loop->post([&manager, promise]() {
        WorkerCapture capture;
        capture.threadId = std::this_thread::get_id();

        MySqlDatabase& database = manager.database();
        capture.database = &database;

        if (! database.isOpen() && ! database.open()) {
            capture.error = database.errorString();
            promise->set_value(std::move(capture));
            return;
        }

        SqlQuery query(database);
        if (! query.exec("SELECT CONNECTION_ID()")) {
            capture.error = query.errorString();
            promise->set_value(std::move(capture));
            return;
        }

        if (! query.next()) {
            capture.error = query.errorString();
            promise->set_value(std::move(capture));
            return;
        }

        capture.connectionId = query.value(0);
        capture.ok = true;
        promise->set_value(std::move(capture));
    });

    return future.get();
}

}  // namespace

TEST_F(MySqlDatabaseTest, OpenUsesStoredConnectionOptionsAndEmitsSignal)
{
    MySqlDatabase database(testOptions());

    int connectedCount = 0;
    database.connectionChanged.connect([&](bool connected) {
        if (connected) {
            ++connectedCount;
        }
    });

    if (! database.open()) {
        GTEST_SKIP() << "MySQL test database is not available: " << database.errorString();
    }

    EXPECT_TRUE(database.isOpen());
    EXPECT_EQ(connectedCount, 1);
}

TEST_F(MySqlDatabaseTest, QueryIteratesSeededRowsAndReportsColumns)
{
    MySqlDatabase database(testOptions());
    if (! database.open()) {
        GTEST_SKIP() << "MySQL test database is not available: " << database.errorString();
    }
    ASSERT_TRUE(resetSchema(database)) << database.errorString();

    SqlQuery query(database);
    ASSERT_TRUE(query.exec(
        "SELECT users.name, orders.order_number, orders.amount_cents "
        "FROM orders INNER JOIN users ON users.id = orders.user_id "
        "ORDER BY orders.order_number"))
        << query.errorString();

    EXPECT_EQ(query.columnCount(), 3);
    EXPECT_EQ(query.columnName(0), "name");
    EXPECT_EQ(query.columnName(1), "order_number");
    EXPECT_EQ(query.columnName(2), "amount_cents");

    ASSERT_TRUE(query.next()) << query.errorString();
    EXPECT_EQ(query.value(0), "Alice");
    EXPECT_EQ(query.value(1), "ORD-0001");
    EXPECT_EQ(query.typedValue(2).toInt64(), 1299);

    ASSERT_TRUE(query.next()) << query.errorString();
    EXPECT_EQ(query.value(1), "ORD-0002");

    ASSERT_TRUE(query.next()) << query.errorString();
    EXPECT_EQ(query.value(0), "Bob");
    EXPECT_FALSE(query.next());
}

TEST_F(MySqlDatabaseTest, QueryReportsNullValues)
{
    MySqlDatabase database(testOptions());
    if (! database.open()) {
        GTEST_SKIP() << "MySQL test database is not available: " << database.errorString();
    }
    ASSERT_TRUE(resetSchema(database)) << database.errorString();

    SqlQuery query(database);
    ASSERT_TRUE(query.exec("SELECT reviewed_by_user_id FROM orders WHERE order_number = 'ORD-0002'"))
        << query.errorString();
    ASSERT_TRUE(query.next()) << query.errorString();

    EXPECT_TRUE(query.isNull(0));
    EXPECT_EQ(query.value(0), "");
}

TEST_F(MySqlDatabaseTest, InvalidSqlReportsQueryError)
{
    MySqlDatabase database(testOptions());
    if (! database.open()) {
        GTEST_SKIP() << "MySQL test database is not available: " << database.errorString();
    }

    SqlQuery query(database);

    EXPECT_FALSE(query.exec("SELCT broken"));
    EXPECT_EQ(query.lastError(), SqlDatabase::DatabaseError::QueryFailed);
    EXPECT_FALSE(query.errorString().empty());
    EXPECT_EQ(database.lastError(), SqlDatabase::DatabaseError::QueryFailed);
}

TEST_F(MySqlDatabaseTest, CloseAndOpenReusesStoredConnectionOptions)
{
    MySqlDatabase database(testOptions());
    if (! database.open()) {
        GTEST_SKIP() << "MySQL test database is not available: " << database.errorString();
    }

    int disconnectedCount = 0;
    database.connectionChanged.connect([&](bool connected) {
        if (! connected) {
            ++disconnectedCount;
        }
    });

    database.close();
    EXPECT_FALSE(database.isOpen());
    EXPECT_EQ(disconnectedCount, 1);

    ASSERT_TRUE(database.open()) << database.errorString();
    EXPECT_TRUE(database.ping()) << database.errorString();
}

TEST_F(MySqlDatabaseTest, FeatureFlagsEnablePingAndAutoReconnect)
{
    MySqlDatabase database(testOptions());
    database.setPingInterval(30ms);
    database.enableFeature(MySqlDatabase::PingTimeout | MySqlDatabase::AutoReconnect);

    EXPECT_EQ(database.pingInterval(), 30ms);
    EXPECT_TRUE(database.testFeature(MySqlDatabase::PingTimeout));
    EXPECT_TRUE(database.testFeature(MySqlDatabase::AutoReconnect));

    if (! database.open()) {
        GTEST_SKIP() << "MySQL test database is not available: " << database.errorString();
    }

    EXPECT_TRUE(database.ping()) << database.errorString();
}

TEST_F(MySqlDatabaseTest, AutoReconnectReopensAfterKilledConnection)
{
    MySqlDatabase database(testOptions());
    database.enableFeature(MySqlDatabase::AutoReconnect);
    if (! database.open()) {
        GTEST_SKIP() << "MySQL test database is not available: " << database.errorString();
    }

    SqlQuery idQuery(database);
    ASSERT_TRUE(idQuery.exec("SELECT CONNECTION_ID()")) << idQuery.errorString();
    ASSERT_TRUE(idQuery.next()) << idQuery.errorString();
    const std::string connectionId = idQuery.value(0);
    idQuery.finish();

    int disconnectedCount = 0;
    int connectedCount = 0;
    database.connectionChanged.connect([&](bool connected) {
        connected ? ++connectedCount : ++disconnectedCount;
    });

    MySqlDatabase killer(testOptions());
    ASSERT_TRUE(killer.open()) << killer.errorString();
    if (! killer.execute("KILL CONNECTION " + connectionId)) {
        GTEST_SKIP() << "Current MySQL user cannot kill its own test connection: " << killer.errorString();
    }

    EXPECT_FALSE(database.ping());
    EXPECT_TRUE(database.isOpen());
    EXPECT_GE(disconnectedCount, 1);
    EXPECT_GE(connectedCount, 1);

    SqlQuery query(database);
    ASSERT_TRUE(query.exec("SELECT 1")) << query.errorString();
    ASSERT_TRUE(query.next()) << query.errorString();
    EXPECT_EQ(query.value(0), "1");
}

TEST_F(MySqlDatabaseTest, ThreadLocalManagerReusesConnectionOnSameWorker)
{
    MySqlDatabase probe(testOptions());
    if (! probe.open()) {
        GTEST_SKIP() << "MySQL test database is not available: " << probe.errorString();
    }

    ThreadPool* pool = app->threadPool();
    ASSERT_NE(pool, nullptr);

    const std::vector<std::thread::id> workerIds = pool->workerThreadIds();
    ASSERT_GE(workerIds.size(), 1u);

    MySqlDatabaseManager manager(testOptions());

    OwnerThreadNode<WorkerNode> node(new WorkerNode());
    ASSERT_TRUE(node->moveToThread(workerIds.front()));

    const WorkerCapture first = captureCurrentWorkerDatabase(manager, *node);
    ASSERT_TRUE(first.ok) << first.error;
    ASSERT_NE(first.database, nullptr);

    const WorkerCapture second = captureCurrentWorkerDatabase(manager, *node);
    ASSERT_TRUE(second.ok) << second.error;
    ASSERT_NE(second.database, nullptr);

    EXPECT_EQ(first.threadId, second.threadId);
    EXPECT_EQ(first.database, second.database);
    EXPECT_EQ(first.connectionId, second.connectionId);
}

TEST_F(MySqlDatabaseTest, ThreadLocalManagerCreatesIndependentConnectionsPerWorker)
{
    MySqlDatabase probe(testOptions());
    if (! probe.open()) {
        GTEST_SKIP() << "MySQL test database is not available: " << probe.errorString();
    }

    ThreadPool* pool = app->threadPool();
    ASSERT_NE(pool, nullptr);

    const std::vector<std::thread::id> workerIds = pool->workerThreadIds();
    if (workerIds.size() < 2) {
        GTEST_SKIP() << "This test needs at least two worker threads";
    }

    MySqlDatabaseManager manager(testOptions());

    OwnerThreadNode<WorkerNode> firstNode(new WorkerNode());
    OwnerThreadNode<WorkerNode> secondNode(new WorkerNode());

    ASSERT_TRUE(firstNode->moveToThread(workerIds[0]));
    ASSERT_TRUE(secondNode->moveToThread(workerIds[1]));

    const WorkerCapture first = captureCurrentWorkerDatabase(manager, *firstNode);
    ASSERT_TRUE(first.ok) << first.error;
    ASSERT_NE(first.database, nullptr);

    const WorkerCapture second = captureCurrentWorkerDatabase(manager, *secondNode);
    ASSERT_TRUE(second.ok) << second.error;
    ASSERT_NE(second.database, nullptr);

    EXPECT_NE(first.threadId, second.threadId);
    EXPECT_NE(first.database, second.database);
    EXPECT_NE(first.connectionId, second.connectionId);
}

TEST_F(MySqlDatabaseTest, SqlTableModelCanUseThreadLocalManagerOnWorker)
{
    MySqlDatabase probe(testOptions());
    if (! probe.open()) {
        GTEST_SKIP() << "MySQL test database is not available: " << probe.errorString();
    }

    ThreadPool* pool = app->threadPool();
    ASSERT_NE(pool, nullptr);

    const std::vector<std::thread::id> workerIds = pool->workerThreadIds();
    ASSERT_FALSE(workerIds.empty());

    MySqlDatabaseManager manager(testOptions());

    OwnerThreadNode<WorkerNode> node(new WorkerNode());
    ASSERT_TRUE(node->moveToThread(workerIds.front()));

    auto promise = std::make_shared<std::promise<WorkerCapture>>();
    std::future<WorkerCapture> future = promise->get_future();

    node->ownerEventLoop()->post([&manager, promise]() {
        WorkerCapture capture;
        capture.threadId = std::this_thread::get_id();

        MySqlDatabase& database = manager.database();
        if (! database.isOpen() && ! database.open()) {
            capture.error = database.errorString();
            promise->set_value(std::move(capture));
            return;
        }

        if (! resetSchema(database)) {
            capture.error = database.errorString();
            promise->set_value(std::move(capture));
            return;
        }

        SqlTableModel model(manager);
        model.setTable("users");
        model.setPrimaryKeyColumn("id");

        if (! model.select()) {
            capture.error = model.errorString();
            promise->set_value(std::move(capture));
            return;
        }

        capture.connectionId = std::to_string(model.rowCount());
        capture.ok = true;
        promise->set_value(std::move(capture));
    });

    const WorkerCapture result = future.get();
    ASSERT_TRUE(result.ok) << result.error;
    EXPECT_FALSE(result.connectionId.empty());
}

TEST_F(MySqlDatabaseTest, UserLevelSignalFlowRunsQueryOnWorkerAndReturnsDataToMainThread)
{
    MySqlDatabase probe(testOptions());
    if (! probe.open()) {
        GTEST_SKIP() << "MySQL test database is not available: " << probe.errorString();
    }
    ASSERT_TRUE(resetSchema(probe)) << probe.errorString();

    ThreadPool* pool = app->threadPool();
    ASSERT_NE(pool, nullptr);

    const std::vector<std::thread::id> workerIds = pool->workerThreadIds();
    ASSERT_FALSE(workerIds.empty());

    MySqlDatabaseManager manager(testOptions());
    EXPECT_FALSE(manager.isOpen());

    OwnerThreadNode<DoSomeSql> doSomeSqlOwner(new DoSomeSql(manager));
    DoSomeSql* doSomeSql = doSomeSqlOwner.get();
    auto* receiver = new PetitionResultReceiver();

    doSomeSql->dataReady.connect(
        NodePtr<PetitionResultReceiver>(receiver),
        &PetitionResultReceiver::onData,
        ConnectionType::Queued);
    doSomeSql->error.connect(
        NodePtr<PetitionResultReceiver>(receiver),
        &PetitionResultReceiver::onError,
        ConnectionType::Queued);

    ASSERT_TRUE(doSomeSql->moveToThread(workerIds.front()));

    doSomeSql->sendPetition.emit("alice@example.com");
    app->run();

    EXPECT_TRUE(receiver->completed);
    ASSERT_TRUE(receiver->errorMessage.empty()) << receiver->errorMessage;
    EXPECT_EQ(receiver->rows.size(), 2u);
    EXPECT_EQ(receiver->rows[0], "ORD-0001");
    EXPECT_EQ(receiver->rows[1], "ORD-0002");

    EXPECT_EQ(receiver->callbackThread, std::this_thread::get_id());
    EXPECT_NE(receiver->queryThread, std::this_thread::get_id());
    EXPECT_EQ(receiver->queryThread, workerIds.front());

    EXPECT_FALSE(manager.isOpen());

    delete receiver;
    // doSomeSql lives on the worker: destroyed there by doSomeSqlOwner.
}

namespace {

class MySqlPreparedTest : public MySqlDatabaseTest
{
public:
    void SetUp() override
    {
        MySqlDatabaseTest::SetUp();
        database = std::make_unique<MySqlDatabase>(testOptions());
        ASSERT_TRUE(database->open()) << database->errorString();
        // Temporary: private to this connection, so it does not touch the shared schema.
        ASSERT_TRUE(database->execute(
            "CREATE TEMPORARY TABLE items ("
            "id BIGINT AUTO_INCREMENT PRIMARY KEY, name LONGTEXT CHARACTER SET utf8mb4, flag BOOLEAN,"
            "big BIGINT, real_value DOUBLE)"))
            << database->errorString();
    }

    void TearDown() override
    {
        database.reset();
        MySqlDatabaseTest::TearDown();
    }

    std::unique_ptr<MySqlDatabase> database;
};

// Accepts TCP connections in the backlog and never sends the server greeting.
class SilentServer
{
public:
    SilentServer()
    {
        m_socket = ::socket(AF_INET, SOCK_STREAM, 0);
        sockaddr_in address{};
        address.sin_family = AF_INET;
        address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
        socklen_t length = sizeof(address);
        if (::bind(m_socket, reinterpret_cast<sockaddr*>(&address), length) == 0 && ::listen(m_socket, 4) == 0
            && ::getsockname(m_socket, reinterpret_cast<sockaddr*>(&address), &length) == 0) {
            port = ntohs(address.sin_port);
        }
    }

    ~SilentServer() { ::close(m_socket); }

    int socket() const { return m_socket; }

    unsigned int port = 0;

private:
    int m_socket = -1;
};

}  // namespace

TEST_F(MySqlPreparedTest, TextIsStoredUnchanged)
{
    const std::string text = std::string("'quotes' \"double\" back\\slash ? ; -- ñ 漢字 🙂") + '\0' + "tail";
    const std::string large(100000, 'z');

    SqlQuery insert(*database);
    ASSERT_TRUE(insert.prepare("INSERT INTO items (name) VALUES (?)")) << insert.errorString();
    for (const std::string& value : {text, large, std::string()}) {
        ASSERT_TRUE(insert.bindValue(0, value));
        ASSERT_TRUE(insert.exec()) << insert.errorString();
    }

    SqlQuery select(*database);
    ASSERT_TRUE(select.prepare("SELECT name FROM items ORDER BY id")) << select.errorString();
    ASSERT_TRUE(select.exec()) << select.errorString();
    for (const std::string& value : {text, large, std::string()}) {
        ASSERT_TRUE(select.next()) << select.errorString();
        EXPECT_FALSE(select.isNull(0));
        EXPECT_EQ(select.value(0), value);
    }

    ASSERT_TRUE(select.exec("SELECT name FROM items ORDER BY id LIMIT 1")) << select.errorString();
    ASSERT_TRUE(select.next());
    EXPECT_EQ(select.value(0), text);
}

TEST_F(MySqlPreparedTest, NullVariantIsStoredAsNull)
{
    SqlQuery insert(*database);
    ASSERT_TRUE(insert.prepare("INSERT INTO items (name, big) VALUES (?, ?)")) << insert.errorString();
    ASSERT_TRUE(insert.bindValue(0, Variant{}));
    ASSERT_TRUE(insert.bindValue(1, Variant{}));
    ASSERT_TRUE(insert.exec()) << insert.errorString();

    SqlQuery select(*database);
    ASSERT_TRUE(select.prepare("SELECT name, big FROM items WHERE name IS NULL AND big IS NULL"));
    ASSERT_TRUE(select.exec()) << select.errorString();
    ASSERT_TRUE(select.next()) << select.errorString();
    EXPECT_TRUE(select.isNull(0));
    EXPECT_TRUE(select.typedValue(1).isNull());
}

TEST_F(MySqlPreparedTest, BoolInt64AndDoubleKeepTheirValues)
{
    const std::int64_t minimum = std::numeric_limits<std::int64_t>::min();
    const std::int64_t maximum = std::numeric_limits<std::int64_t>::max();
    const double real = 0.1 + 0.2;

    SqlQuery insert(*database);
    ASSERT_TRUE(insert.prepare("INSERT INTO items (flag, big, real_value) VALUES (?, ?, ?)")) << insert.errorString();
    for (const auto& [flag, big] : {std::pair<bool, std::int64_t>{true, minimum}, {false, maximum}}) {
        ASSERT_TRUE(insert.bindValue(0, flag));
        ASSERT_TRUE(insert.bindValue(1, big));
        ASSERT_TRUE(insert.bindValue(2, real));
        ASSERT_TRUE(insert.exec()) << insert.errorString();
    }

    const std::string sql = "SELECT flag, big, real_value FROM items ORDER BY id";
    SqlQuery prepared(*database);
    ASSERT_TRUE(prepared.prepare(sql));
    ASSERT_TRUE(prepared.exec()) << prepared.errorString();
    SqlQuery plain(*database);
    ASSERT_TRUE(plain.exec(sql)) << plain.errorString();

    // Both protocols must give the same values.
    for (SqlQuery* query : {&prepared, &plain}) {
        ASSERT_TRUE(query->next());
        EXPECT_TRUE(query->typedValue(0).toBool());
        EXPECT_EQ(query->typedValue(1), Variant(minimum));
        EXPECT_EQ(query->typedValue(2), Variant(real));
        ASSERT_TRUE(query->next());
        EXPECT_FALSE(query->typedValue(0).toBool(true));
        EXPECT_EQ(query->typedValue(1), Variant(maximum));
        EXPECT_FALSE(query->next());
    }
}

TEST_F(MySqlPreparedTest, OtherColumnTypesMatchTheTextProtocol)
{
    const std::string sql =
        "SELECT CAST(18446744073709551615 AS UNSIGNED), CAST(1.50 AS DECIMAL(6,2)), CAST('2024-02-29' AS DATE),"
        " CAST('2024-02-29 13:14:15' AS DATETIME), b'1', b'0'";
    SqlQuery prepared(*database);
    ASSERT_TRUE(prepared.prepare(sql)) << prepared.errorString();
    ASSERT_TRUE(prepared.exec()) << prepared.errorString();
    SqlQuery plain(*database);
    ASSERT_TRUE(plain.exec(sql)) << plain.errorString();
    ASSERT_TRUE(prepared.next()) << prepared.errorString();
    ASSERT_TRUE(plain.next());

    for (int column = 0; column < plain.columnCount(); ++column) {
        EXPECT_EQ(prepared.value(column), plain.value(column)) << column;
        EXPECT_EQ(prepared.typedValue(column), plain.typedValue(column)) << column;
    }

    ASSERT_TRUE(database->execute("CREATE TEMPORARY TABLE bits (value BIT(1), single_value FLOAT)"));
    ASSERT_TRUE(database->execute("INSERT INTO bits VALUES (b'1', 0.1), (b'0', 2.5)"));
    ASSERT_TRUE(prepared.prepare("SELECT value, single_value FROM bits ORDER BY single_value"));
    ASSERT_TRUE(prepared.exec()) << prepared.errorString();
    ASSERT_TRUE(prepared.next()) << prepared.errorString();
    EXPECT_EQ(prepared.typedValue(0), Variant(true));
    EXPECT_EQ(prepared.value(1), "0.1");
    ASSERT_TRUE(prepared.next());
    EXPECT_EQ(prepared.typedValue(0), Variant(false));
}

TEST_F(MySqlPreparedTest, StatementRunsSeveralTimes)
{
    SqlQuery insert(*database);
    ASSERT_TRUE(insert.prepare("INSERT INTO items (name, big) VALUES (?, ?)")) << insert.errorString();
    ASSERT_TRUE(insert.bindValue(0, "same"));
    for (int i = 0; i < 3; ++i) {
        ASSERT_TRUE(insert.bindValue(1, i));
        ASSERT_TRUE(insert.exec()) << insert.errorString();
    }

    SqlQuery select(*database);
    ASSERT_TRUE(select.exec("SELECT COUNT(*), CAST(SUM(big) AS SIGNED) FROM items WHERE name = 'same'"));
    ASSERT_TRUE(select.next());
    EXPECT_EQ(select.value(0), "3");
    EXPECT_EQ(select.value(1), "3");
}

TEST_F(MySqlPreparedTest, MissingOrOutOfRangeParameterFails)
{
    SqlQuery query(*database);
    ASSERT_TRUE(query.prepare("INSERT INTO items (name, big) VALUES (?, ?)")) << query.errorString();

    for (const int index : {-1, 2}) {
        EXPECT_FALSE(query.bindValue(index, 1)) << index;
        EXPECT_EQ(query.lastError(), SqlDatabase::DatabaseError::InvalidOperation);
        EXPECT_FALSE(query.errorString().empty());
    }

    ASSERT_TRUE(query.bindValue(0, "only one"));
    EXPECT_FALSE(query.exec());
    EXPECT_EQ(query.lastError(), SqlDatabase::DatabaseError::InvalidOperation);
    EXPECT_FALSE(query.errorString().empty());

    ASSERT_TRUE(query.bindValue(1, 2));
    EXPECT_TRUE(query.exec()) << query.errorString();
}

TEST_F(MySqlPreparedTest, PreparedSelectReturnsRows)
{
    ASSERT_TRUE(database->execute("INSERT INTO items (name, big) VALUES ('a', 1), ('b', 2), ('c', 3)"));

    SqlQuery query(*database);
    ASSERT_TRUE(query.prepare("SELECT name FROM items WHERE big >= ? ORDER BY big")) << query.errorString();
    EXPECT_EQ(query.columnCount(), 0);
    ASSERT_TRUE(query.bindValue(0, 2));
    ASSERT_TRUE(query.exec()) << query.errorString();
    EXPECT_EQ(query.columnName(0), "name");
    ASSERT_TRUE(query.next());
    EXPECT_EQ(query.value(0), "b");
    ASSERT_TRUE(query.next());
    EXPECT_EQ(query.value(0), "c");
    EXPECT_FALSE(query.next());
    EXPECT_EQ(query.lastError(), SqlDatabase::DatabaseError::NoError);

    // Leave a result half read: the connection must stay usable.
    ASSERT_TRUE(query.exec()) << query.errorString();
    ASSERT_TRUE(query.next());
    EXPECT_TRUE(database->execute("SELECT 1")) << database->errorString();
    ASSERT_TRUE(query.exec()) << query.errorString();
    ASSERT_TRUE(query.next());
    EXPECT_EQ(query.value(0), "b");
}

TEST_F(MySqlPreparedTest, PrepareAndExecErrors)
{
    SqlQuery query(*database);
    EXPECT_FALSE(query.exec());
    EXPECT_FALSE(query.bindValue(0, 1));
    EXPECT_FALSE(query.prepare("SELCT ?"));
    EXPECT_EQ(query.lastError(), SqlDatabase::DatabaseError::QueryFailed);
    EXPECT_FALSE(query.errorString().empty());
    EXPECT_FALSE(query.exec());

    ASSERT_TRUE(query.prepare("INSERT INTO items (id) VALUES (?)")) << query.errorString();
    ASSERT_TRUE(query.bindValue(0, 1));
    ASSERT_TRUE(query.exec()) << query.errorString();
    EXPECT_FALSE(query.exec());  // Duplicate primary key.
    EXPECT_EQ(query.lastError(), SqlDatabase::DatabaseError::QueryFailed);
    EXPECT_TRUE(database->isOpen());
}

TEST_F(MySqlPreparedTest, StatementIsInvalidAfterReconnecting)
{
    SqlQuery query(*database);
    ASSERT_TRUE(query.prepare("SELECT 1"));
    ASSERT_TRUE(query.exec());
    ASSERT_TRUE(query.next());
    database->close();
    EXPECT_FALSE(query.next());
    EXPECT_FALSE(query.exec());
    ASSERT_TRUE(database->open()) << database->errorString();
    EXPECT_FALSE(query.exec());
    EXPECT_EQ(query.lastError(), SqlDatabase::DatabaseError::InvalidOperation);
    ASSERT_TRUE(query.prepare("SELECT 1"));
    EXPECT_TRUE(query.exec()) << query.errorString();
}

TEST_F(MySqlDatabaseTest, ReadTimeoutFailsTheQueryAndAllowsReopening)
{
    auto options = testOptions();
    options.readTimeout = std::chrono::seconds(1);
    MySqlDatabase database(options);
    ASSERT_TRUE(database.open()) << database.errorString();

    for (const bool prepared : {false, true}) {
        SqlQuery query(database);
        if (prepared) {
            ASSERT_TRUE(query.prepare("SELECT SLEEP(5)")) << query.errorString();
        }

        const auto start = std::chrono::steady_clock::now();
        EXPECT_FALSE(prepared ? query.exec() : query.exec("SELECT SLEEP(5)"));
        EXPECT_LT(std::chrono::steady_clock::now() - start, 5s) << prepared;
        EXPECT_EQ(query.lastError(), SqlDatabase::DatabaseError::QueryFailed);
        EXPECT_EQ(database.lastError(), SqlDatabase::DatabaseError::QueryFailed);
        EXPECT_FALSE(database.errorString().empty());

        ASSERT_TRUE(database.open()) << database.errorString();
        EXPECT_TRUE(database.execute("SELECT 1")) << database.errorString();
    }
}

TEST_F(MySqlDatabaseTest, ConnectTimeoutBoundsOpen)
{
    SilentServer server;
    ASSERT_NE(server.port, 0U);

    auto options = testOptions();
    options.port = server.port;
    options.connectTimeout = std::chrono::seconds(1);
    MySqlDatabase database(options);

    const auto start = std::chrono::steady_clock::now();
    EXPECT_FALSE(database.open());
    EXPECT_LT(std::chrono::steady_clock::now() - start, 5s);
    EXPECT_EQ(database.lastError(), SqlDatabase::DatabaseError::OpenFailed);
}

TEST_F(MySqlDatabaseTest, WithoutTimeoutsSlowQueriesSucceed)
{
    MySqlDatabase database(testOptions());
    ASSERT_TRUE(database.open()) << database.errorString();
    EXPECT_TRUE(database.execute("SELECT SLEEP(2)")) << database.errorString();
}

namespace {

std::string serverConnectionId(MySqlDatabase& database)
{
    SqlQuery query(database);
    return query.exec("SELECT CONNECTION_ID()") && query.next() ? query.value(0) : std::string();
}

bool killConnection(const std::string& connectionId)
{
    MySqlDatabase killer(testOptions());
    return killer.open() && killer.execute("KILL CONNECTION " + connectionId);
}

// Runs the main event loop until the condition holds or two seconds pass.
template <typename Condition>
bool loopUntil(Application& app, Condition condition)
{
    const auto deadline = std::chrono::steady_clock::now() + 2s;
    while (! condition() && std::chrono::steady_clock::now() < deadline) {
        app.loopOnce();
        std::this_thread::sleep_for(1ms);
    }
    return condition();
}

}  // namespace

TEST_F(MySqlDatabaseTest, SettersStoreTheValueAndCloseTheConnection)
{
    const auto options = testOptions();
    MySqlDatabase database;

    const auto reopen = [&]() {
        database.setConnectionOptions(options);
        return database.open();
    };

    ASSERT_TRUE(reopen()) << database.errorString();
    database.setHostName("host");
    EXPECT_FALSE(database.isOpen());
    EXPECT_EQ(database.hostName(), "host");

    ASSERT_TRUE(reopen()) << database.errorString();
    database.setPort(1234);
    EXPECT_FALSE(database.isOpen());
    EXPECT_EQ(database.port(), 1234U);

    ASSERT_TRUE(reopen()) << database.errorString();
    database.setDatabaseName("name");
    EXPECT_FALSE(database.isOpen());
    EXPECT_EQ(database.databaseName(), "name");

    ASSERT_TRUE(reopen()) << database.errorString();
    database.setUserName("user");
    EXPECT_FALSE(database.isOpen());
    EXPECT_EQ(database.userName(), "user");

    ASSERT_TRUE(reopen()) << database.errorString();
    database.setPassword("secret");
    EXPECT_FALSE(database.isOpen());
    EXPECT_EQ(database.password(), "secret");

    ASSERT_TRUE(reopen()) << database.errorString();
    database.setConnectionOptions(MySqlDatabase::ConnectionOptions{});
    EXPECT_FALSE(database.isOpen());
    EXPECT_EQ(database.connectionOptions().databaseName, "");
}

TEST_F(MySqlDatabaseTest, FeatureFlagsCanBeDisabledAndIntervalIsNotNegative)
{
    MySqlDatabase database(testOptions());
    database.enableFeature(MySqlDatabase::PingTimeout | MySqlDatabase::AutoReconnect);
    database.disableFeature(MySqlDatabase::PingTimeout);
    EXPECT_EQ(database.featureFlags(), static_cast<MySqlDatabase::FeatureFlags>(MySqlDatabase::AutoReconnect));
    EXPECT_FALSE(database.testFeature(MySqlDatabase::PingTimeout));

    database.setPingInterval(-5ms);
    EXPECT_EQ(database.pingInterval(), 0ms);
}

TEST_F(MySqlDatabaseTest, OpenFailuresAreReported)
{
    auto options = testOptions();
    options.databaseName.clear();
    MySqlDatabase unnamed(options);
    EXPECT_FALSE(unnamed.open());
    EXPECT_EQ(unnamed.lastError(), SqlDatabase::DatabaseError::OpenFailed);

    options = testOptions();
    options.password = "wrong";
    MySqlDatabase refused(options);
    int errors = 0;
    refused.errorOccurred.connect([&](const std::string& message) { errors += message.empty() ? 0 : 1; });
    EXPECT_FALSE(refused.open());
    EXPECT_FALSE(refused.isOpen());
    EXPECT_EQ(refused.lastError(), SqlDatabase::DatabaseError::OpenFailed);
    EXPECT_EQ(errors, 1);
}

TEST_F(MySqlDatabaseTest, ClosedDatabaseRejectsPingExecAndPrepare)
{
    MySqlDatabase database(testOptions());
    EXPECT_FALSE(database.ping());
    EXPECT_EQ(database.lastError(), SqlDatabase::DatabaseError::InvalidOperation);

    SqlQuery query(database);
    EXPECT_FALSE(query.exec("SELECT 1"));
    EXPECT_EQ(query.lastError(), SqlDatabase::DatabaseError::InvalidOperation);
    EXPECT_FALSE(query.prepare("SELECT 1"));
    EXPECT_EQ(query.lastError(), SqlDatabase::DatabaseError::InvalidOperation);
}

TEST_F(MySqlDatabaseTest, OpenOnAnOpenConnectionKeepsItOrReplacesADeadOne)
{
    MySqlDatabase database(testOptions());
    ASSERT_TRUE(database.open()) << database.errorString();
    const std::string first = serverConnectionId(database);

    ASSERT_TRUE(database.open()) << database.errorString();
    EXPECT_EQ(serverConnectionId(database), first);

    ASSERT_TRUE(killConnection(first));
    ASSERT_TRUE(database.open()) << database.errorString();
    EXPECT_NE(serverConnectionId(database), first);
}

TEST_F(MySqlDatabaseTest, LostConnectionWithoutAutoReconnectStaysClosed)
{
    for (const bool prepared : {false, true}) {
        MySqlDatabase database(testOptions());
        ASSERT_TRUE(database.open()) << database.errorString();
        SqlQuery query(database);
        ASSERT_TRUE(query.prepare("SELECT 1")) << query.errorString();
        ASSERT_TRUE(killConnection(serverConnectionId(database)));

        EXPECT_FALSE(prepared ? query.exec() : query.exec("SELECT 1")) << prepared;
        EXPECT_EQ(query.lastError(), SqlDatabase::DatabaseError::QueryFailed) << prepared;
        EXPECT_FALSE(database.isOpen()) << prepared;
    }
}

TEST_F(MySqlDatabaseTest, PingTimerDetectsALostConnection)
{
    MySqlDatabase database(testOptions());
    database.setPingInterval(10ms);
    database.enableFeature(MySqlDatabase::PingTimeout);
    ASSERT_TRUE(database.open()) << database.errorString();
    ASSERT_TRUE(killConnection(serverConnectionId(database)));

    EXPECT_TRUE(loopUntil(*app, [&]() { return ! database.isOpen(); }));
}

TEST_F(MySqlDatabaseTest, PingTimerKeepsRunningAfterMovingToAWorker)
{
    const std::vector<std::thread::id> workerIds = app->threadPool()->workerThreadIds();
    ASSERT_FALSE(workerIds.empty());

    std::atomic<bool> lost{false};
    OwnerThreadNode<MySqlDatabase> database(new MySqlDatabase(testOptions()));
    database->setPingInterval(10ms);
    database->enableFeature(MySqlDatabase::PingTimeout);
    ASSERT_TRUE(database->open()) << database->errorString();
    const std::string connectionId = serverConnectionId(*database);
    database->connectionChanged.connect([&](bool connected) {
        if (! connected) {
            lost = true;
        }
    });

    ASSERT_TRUE(database->moveToThread(workerIds.front()));
    ASSERT_TRUE(killConnection(connectionId));

    EXPECT_TRUE(loopUntil(*app, [&]() { return lost.load(); }));
}

TEST_F(MySqlPreparedTest, StoredProcedureResultsAreDrained)
{
    ASSERT_TRUE(database->execute("DROP PROCEDURE IF EXISTS snf_two_results")) << database->errorString();
    ASSERT_TRUE(database->execute("CREATE PROCEDURE snf_two_results() BEGIN SELECT 1; SELECT 2; END"))
        << database->errorString();

    SqlQuery query(*database);
    ASSERT_TRUE(query.prepare("CALL snf_two_results()")) << query.errorString();
    for (int run = 0; run < 2; ++run) {
        ASSERT_TRUE(query.exec()) << query.errorString();
        ASSERT_TRUE(query.next()) << query.errorString();
        EXPECT_EQ(query.value(0), "1");
        query.finish();
        EXPECT_TRUE(database->execute("SELECT 1")) << database->errorString();
    }

    EXPECT_TRUE(database->execute("DROP PROCEDURE snf_two_results")) << database->errorString();
}

using snf::test::PooledDatabaseHandle;

namespace {

// Creates a database owned by the worker and opens it inside its strand.
MySqlDatabase* openInStrand(PooledDatabaseHandle& worker, std::chrono::milliseconds pingInterval = 0ms,
                            MySqlDatabase::FeatureFlags features = MySqlDatabase::NoFeatures)
{
    MySqlDatabase* database = nullptr;
    worker.run([&]() {
        database = new MySqlDatabase(testOptions(), worker.get());
        database->setPingInterval(pingInterval);
        database->setFeatureFlags(features);
        EXPECT_TRUE(database->open());
    });
    return database;
}

}  // namespace

TEST_F(MySqlDatabaseTest, PooledNodesUseTheirOwnConnectionsConcurrently)
{
    constexpr int kNodes = 8;
    constexpr int kQueries = 20;
    std::vector<std::unique_ptr<PooledDatabaseHandle>> workers;
    std::vector<std::future<void>> jobs;
    std::vector<MySqlDatabase*> databases(kNodes, nullptr);
    std::atomic<int> correct{0};

    for (int n = 0; n < kNodes; ++n) {
        workers.push_back(std::make_unique<PooledDatabaseHandle>());
        ASSERT_TRUE(workers.back()->get()->moveToTaskPool());
        auto* worker = workers.back()->get();
        auto& database = databases[static_cast<std::size_t>(n)];

        jobs.push_back(workers.back()->post([worker, &database]() {
            database = new MySqlDatabase(testOptions(), worker);
            EXPECT_TRUE(database->open());
        }));
        for (int i = 0; i < kQueries; ++i) {
            jobs.push_back(workers.back()->post([&database, &correct, value = n * 1000 + i]() {
                SqlQuery query(*database);
                if (query.prepare("SELECT ?") && query.bindValue(0, value) && query.exec() && query.next()
                    && query.value(0) == std::to_string(value)) {
                    ++correct;
                }
            }));
        }
    }

    for (auto& job : jobs) {
        ASSERT_EQ(job.wait_for(10s), std::future_status::ready);
    }
    EXPECT_EQ(correct.load(), kNodes * kQueries);
}

TEST_F(MySqlDatabaseTest, PingTimerSurvivesMovingToATaskPool)
{
    std::atomic<bool> lost{false};
    PooledDatabaseHandle worker;
    auto* database = new MySqlDatabase(testOptions(), worker.get());
    database->setPingInterval(10ms);
    database->enableFeature(MySqlDatabase::PingTimeout);
    ASSERT_TRUE(database->open()) << database->errorString();
    const std::string connectionId = serverConnectionId(*database);
    database->connectionChanged.connect([&](bool connected) {
        if (! connected) {
            lost = true;
        }
    });

    ASSERT_TRUE(worker.get()->moveToTaskPool());
    ASSERT_TRUE(killConnection(connectionId));

    EXPECT_TRUE(loopUntil(*app, [&]() { return lost.load(); }));
}

TEST_F(MySqlDatabaseTest, PingTimerStartedInsideASlotDetectsALostConnection)
{
    PooledDatabaseHandle worker;
    ASSERT_TRUE(worker.get()->moveToTaskPool());
    MySqlDatabase* database = openInStrand(worker, 10ms, MySqlDatabase::PingTimeout);
    ASSERT_NE(database, nullptr);

    std::atomic<bool> lost{false};
    std::string connectionId;
    ASSERT_TRUE(worker.run([&]() {
        connectionId = serverConnectionId(*database);
        database->connectionChanged.connect([&](bool connected) {
            if (! connected) {
                lost = true;
            }
        });
    }));
    ASSERT_TRUE(killConnection(connectionId));

    EXPECT_TRUE(loopUntil(*app, [&]() { return lost.load(); }));
}

TEST_F(MySqlDatabaseTest, PooledNodeReconnectsALostConnection)
{
    PooledDatabaseHandle worker;
    ASSERT_TRUE(worker.get()->moveToTaskPool());
    MySqlDatabase* database = openInStrand(worker, 0ms, MySqlDatabase::AutoReconnect);
    ASSERT_NE(database, nullptr);

    std::string before;
    ASSERT_TRUE(worker.run([&]() { before = serverConnectionId(*database); }));
    ASSERT_FALSE(before.empty());
    ASSERT_TRUE(killConnection(before));

    bool failed = false;
    std::string after;
    ASSERT_TRUE(worker.run([&]() { failed = ! database->execute("SELECT 1"); }));
    ASSERT_TRUE(worker.run([&]() { after = serverConnectionId(*database); }));
    EXPECT_TRUE(failed);
    EXPECT_FALSE(after.empty());
    EXPECT_NE(after, before);
}

TEST_F(MySqlDatabaseTest, PingTimerSurvivesLeavingATaskPool)
{
    const std::vector<std::thread::id> workerIds = app->threadPool()->workerThreadIds();
    ASSERT_FALSE(workerIds.empty());

    std::atomic<bool> lost{false};
    auto* node = new snf::test::PooledDatabaseWorker(std::make_shared<std::promise<void>>());
    OwnerThreadNode<PooledNode> owner(nullptr);  // Set once the node is on a thread again.
    auto* database = new MySqlDatabase(testOptions(), node);
    database->setPingInterval(10ms);
    database->enableFeature(MySqlDatabase::PingTimeout);
    ASSERT_TRUE(database->open()) << database->errorString();
    const std::string connectionId = serverConnectionId(*database);
    database->connectionChanged.connect([&](bool connected) {
        if (! connected) {
            lost = true;
        }
    });

    ASSERT_TRUE(node->moveToTaskPool());
    ASSERT_TRUE(node->moveToThread(workerIds.front()));  // Applied by the strand.
    ASSERT_TRUE(loopUntil(*app, [&]() { return node->ownerThreadId() == workerIds.front(); }));
    owner.reset(node);
    ASSERT_TRUE(killConnection(connectionId));

    EXPECT_TRUE(loopUntil(*app, [&]() { return lost.load(); }));
}

// SNFCore facilities used together with MySqlDatabase.

namespace {

class ManagerRunnable final : public Runnable
{
public:
    explicit ManagerRunnable(MySqlDatabaseManager& manager)
        : m_manager(manager)
    {
    }

    std::string connectionId;

protected:
    void run() override
    {
        if (m_manager.open()) {
            connectionId = serverConnectionId(m_manager.database());
        }
    }

private:
    MySqlDatabaseManager& m_manager;
};

}  // namespace

TEST_F(MySqlDatabaseTest, ManagerCanBeUsedFromARunnable)
{
    MySqlDatabaseManager manager(testOptions());
    auto runnable = std::make_shared<ManagerRunnable>(manager);
    ASSERT_TRUE(app->threadPool()->start(runnable));
    app->threadPool()->waitForDone();

    EXPECT_FALSE(runnable->hasException());
    EXPECT_FALSE(runnable->connectionId.empty());
}

// Contract of Core: a TaskPool task cannot own Nodes, so the per-thread manager needs a PooledNode or a ThreadPool.
TEST_F(MySqlDatabaseTest, ManagerCannotCreateAConnectionInAPlainTaskPoolTask)
{
    MySqlDatabaseManager manager(testOptions());
    auto threw = std::make_shared<std::promise<bool>>();
    std::future<bool> result = threw->get_future();
    ASSERT_TRUE(app->taskPool()->start([&manager, threw]() {
        try {
            manager.database();
            threw->set_value(false);
        } catch (const std::logic_error&) {
            threw->set_value(true);
        }
    }));

    ASSERT_EQ(result.wait_for(5s), std::future_status::ready);
    EXPECT_TRUE(result.get());
}

TEST_F(MySqlDatabaseTest, DeleteLaterOfThePooledParentClosesTheServerConnection)
{
    MySqlDatabase observer(testOptions());
    ASSERT_TRUE(observer.open()) << observer.errorString();

    std::string connectionId;
    {
        PooledDatabaseHandle worker;
        ASSERT_TRUE(worker.get()->moveToTaskPool());
        MySqlDatabase* database = openInStrand(worker);
        ASSERT_NE(database, nullptr);
        ASSERT_TRUE(worker.run([&]() { connectionId = serverConnectionId(*database); }));
    }
    ASSERT_FALSE(connectionId.empty());

    EXPECT_TRUE(loopUntil(*app, [&]() {
        SqlQuery query(observer);
        return query.prepare("SELECT COUNT(*) FROM information_schema.processlist WHERE id = ?")
            && query.bindValue(0, Variant(connectionId).toInt64()) && query.exec() && query.next()
            && query.value(0) == "0";
    }));
}

namespace {

SqlConnectionPool::Factory mysqlFactory()
{
    return []() { return std::make_unique<MySqlDatabase>(testOptions()); };
}

// Submits a job and runs the main loop until its result arrives.
template <typename Work>
auto runInPool(Application& app, SqlConnectionPool& pool, Node* receiver, Work work)
{
    using T = std::decay_t<std::invoke_result_t<Work&, SqlDatabase&>>;
    auto received = std::make_shared<std::optional<SqlPoolResult<T>>>();
    pool.submit(receiver, std::move(work), [received](SqlPoolResult<T> result) { *received = std::move(result); });
    loopUntil(app, [&]() { return received->has_value(); });
    return received->has_value() ? std::move(**received) : SqlPoolResult<T>::err("no result");
}

std::string connectionIdOf(SqlDatabase& database)
{
    return serverConnectionId(static_cast<MySqlDatabase&>(database));
}

}  // namespace

TEST_F(MySqlDatabaseTest, PoolRunsConcurrentJobsOnItsOwnConnections)
{
    WorkerNode receiver;
    SqlConnectionPool pool(mysqlFactory(), {3, 0});
    std::set<std::string> connections;
    int received = 0;

    constexpr int kJobs = 30;
    for (int i = 0; i < kJobs; ++i) {
        ASSERT_TRUE(pool.submit(
            &receiver,
            [i](SqlDatabase& database) {
                SqlQuery query(database);
                if (! query.prepare("SELECT ?, CONNECTION_ID()") || ! query.bindValue(0, i) || ! query.exec()
                    || ! query.next() || query.value(0) != std::to_string(i)) {
                    throw std::runtime_error("query failed: " + query.errorString());
                }
                return query.value(1);
            },
            [&](SqlPoolResult<std::string> result) {
                EXPECT_TRUE(result.isOk()) << result.error();
                connections.insert(result.isOk() ? result.value() : std::string());
                ++received;
            }));
    }

    ASSERT_TRUE(loopUntil(*app, [&]() { return received == kJobs; }));
    EXPECT_GE(connections.size(), 1U);
    EXPECT_LE(connections.size(), 3U);
}

TEST_F(MySqlDatabaseTest, PoolRollsBackAnUnfinishedTransaction)
{
    MySqlDatabase setup(testOptions());
    ASSERT_TRUE(setup.open()) << setup.errorString();
    ASSERT_TRUE(setup.execute("DROP TABLE IF EXISTS pool_items"));
    ASSERT_TRUE(setup.execute("CREATE TABLE pool_items (value INT) ENGINE=InnoDB")) << setup.errorString();

    WorkerNode receiver;
    SqlConnectionPool pool(mysqlFactory(), {1, 0});
    const auto abandoned = runInPool(*app, pool, &receiver, [](SqlDatabase& database) {
        EXPECT_TRUE(database.execute("START TRANSACTION"));
        EXPECT_TRUE(database.execute("INSERT INTO pool_items VALUES (1)"));
        throw std::runtime_error("abandoned");
    });
    EXPECT_EQ(abandoned.error(), "abandoned");

    const auto count = runInPool(*app, pool, &receiver, [](SqlDatabase& database) {
        SqlQuery query(database);
        return query.exec("SELECT COUNT(*) FROM pool_items") && query.next() ? query.value(0) : query.errorString();
    });
    EXPECT_EQ(count.value(), "0");
    EXPECT_TRUE(setup.execute("DROP TABLE pool_items")) << setup.errorString();
}

TEST_F(MySqlDatabaseTest, PoolReconnectsALostConnectionBeforeTheNextJob)
{
    WorkerNode receiver;
    SqlConnectionPool pool(mysqlFactory(), {1, 0});

    const auto first = runInPool(*app, pool, &receiver, connectionIdOf);
    ASSERT_TRUE(first.isOk()) << first.error();
    ASSERT_TRUE(killConnection(first.value()));

    const auto second = runInPool(*app, pool, &receiver, connectionIdOf);
    ASSERT_TRUE(second.isOk()) << second.error();
    EXPECT_FALSE(second.value().empty());
    EXPECT_NE(second.value(), first.value());
}

TEST_F(MySqlDatabaseTest, PoolReportsAConnectionThatCannotBeOpened)
{
    auto options = testOptions();
    options.password = "wrong";
    WorkerNode receiver;
    SqlConnectionPool pool([options]() { return std::make_unique<MySqlDatabase>(options); });

    bool ran = false;
    const auto result = runInPool(*app, pool, &receiver, [&ran](SqlDatabase&) {
        ran = true;
        return 0;
    });
    EXPECT_FALSE(result.isOk());
    EXPECT_NE(result.error(), "no result");
    EXPECT_FALSE(ran);
}

TEST_F(MySqlDatabaseTest, ErrorsCarryTheServerCode)
{
    MySqlDatabase database(testOptions());
    if (! database.open()) {
        GTEST_SKIP() << "MySQL test database is not available: " << database.errorString();
    }
    ASSERT_TRUE(resetSchema(database)) << database.errorString();
    ASSERT_TRUE(database.execute("INSERT INTO users (email, name) VALUES ('a@b.c', 'Ann')").isOk());

    const auto duplicate = database.execute("INSERT INTO users (email, name) VALUES ('a@b.c', 'Bob')");
    ASSERT_TRUE(duplicate.isErr());
    EXPECT_EQ(duplicate.error().code, SqlDatabase::DatabaseError::QueryFailed);
    EXPECT_EQ(duplicate.error().nativeCode, 1062);  // ER_DUP_ENTRY

    const auto missing = database.execute("SELECT * FROM no_such_table");
    ASSERT_TRUE(missing.isErr());
    EXPECT_EQ(missing.error().nativeCode, 1146);  // ER_NO_SUCH_TABLE

    SqlQuery query(database);
    ASSERT_TRUE(query.prepare("INSERT INTO users (email, name) VALUES (?, ?)").isOk());
    ASSERT_TRUE(query.bindValue(0, Variant(std::string("a@b.c"))));
    ASSERT_TRUE(query.bindValue(1, Variant(std::string("Cy"))));
    const auto prepared = query.exec();
    ASSERT_TRUE(prepared.isErr());
    EXPECT_EQ(prepared.error().nativeCode, 1062);
    EXPECT_EQ(query.nativeError(), 1062);
}

TEST_F(MySqlDatabaseTest, OpenReturnsTheServerCodeOfAWrongPassword)
{
    auto options = testOptions();
    MySqlDatabase probe(options);
    if (! probe.open()) {
        GTEST_SKIP() << "MySQL test database is not available: " << probe.errorString();
    }

    options.password = "definitely-wrong";
    MySqlDatabase database(options);

    const auto result = database.open();

    ASSERT_TRUE(result.isErr());
    EXPECT_EQ(result.error().code, SqlDatabase::DatabaseError::OpenFailed);
    EXPECT_EQ(result.error().nativeCode, 1045);  // ER_ACCESS_DENIED_ERROR
}

TEST_F(MySqlDatabaseTest, PingReturnsAResult)
{
    MySqlDatabase database(testOptions());
    EXPECT_EQ(database.ping().error().code, SqlDatabase::DatabaseError::InvalidOperation);

    if (! database.open()) {
        GTEST_SKIP() << "MySQL test database is not available: " << database.errorString();
    }

    EXPECT_TRUE(database.ping().isOk());
}

namespace {

// Opens @p database and kills its server-side connection from another client. False if the server is not
// there or the user may not kill.
bool openAndKill(MySqlDatabase& database, std::string& skipReason)
{
    if (! database.open()) {
        skipReason = "MySQL test database is not available: " + database.errorString();
        return false;
    }

    SqlQuery idQuery(database);
    if (! idQuery.exec("SELECT CONNECTION_ID()") || ! idQuery.next()) {
        skipReason = idQuery.errorString();
        return false;
    }
    const std::string connectionId = idQuery.value(0);
    idQuery.finish();

    MySqlDatabase killer(testOptions());
    if (! killer.open() || ! killer.execute("KILL CONNECTION " + connectionId)) {
        skipReason = "Current MySQL user cannot kill its own test connection";
        return false;
    }
    return true;
}

}  // namespace

TEST_F(MySqlDatabaseTest, PingOnAKilledConnectionReturnsTheClientErrorCode)
{
    MySqlDatabase database(testOptions());
    std::string skipReason;
    if (! openAndKill(database, skipReason)) {
        GTEST_SKIP() << skipReason;
    }

    const auto result = database.ping();

    ASSERT_TRUE(result.isErr());
    EXPECT_EQ(result.error().code, SqlDatabase::DatabaseError::OpenFailed);
    // CR_SERVER_GONE_ERROR (2006) or CR_SERVER_LOST (2013), depending on when the client notices.
    EXPECT_TRUE(result.error().nativeCode == 2006 || result.error().nativeCode == 2013) << result.error().nativeCode;
    EXPECT_EQ(database.nativeError(), result.error().nativeCode);
    EXPECT_FALSE(result.error().message.empty());
}

TEST_F(MySqlDatabaseTest, OpenOnAKilledConnectionReconnects)
{
    MySqlDatabase database(testOptions());
    std::string skipReason;
    if (! openAndKill(database, skipReason)) {
        GTEST_SKIP() << skipReason;
    }

    const auto result = database.open();

    EXPECT_TRUE(result.isOk()) << (result.isErr() ? result.error().message : std::string());
    EXPECT_TRUE(database.isOpen());
    EXPECT_EQ(database.nativeError(), 0);
    EXPECT_TRUE(database.execute("SELECT 1").isOk());
}

TEST_F(MySqlDatabaseTest, SlotMayDeleteTheDatabaseWhileAQueryFailsOnALostConnection)
{
    auto* database = new MySqlDatabase(testOptions());
    NodePtr<MySqlDatabase> watch(database);
    std::string skipReason;
    if (! openAndKill(*database, skipReason)) {
        delete database;
        GTEST_SKIP() << skipReason;
    }
    database->errorOccurred.connect([database](const std::string&) { delete database; });

    {
        SqlQuery query(*database);
        const auto result = query.exec("SELECT 1");
        EXPECT_TRUE(result.isErr());
    }

    EXPECT_FALSE(watch);
}

namespace {

constexpr int AccessDenied = 1045;        // ER_ACCESS_DENIED_ERROR
constexpr int SslConnectionError = 2026;  // CR_SSL_CONNECTION_ERROR

// Greets as a MySQL server without the TLS capability. It refuses any login with ER_ACCESS_DENIED_ERROR, or accepts
// it and answers OK to every command.
class NoTlsServer
{
public:
    enum class Login {
        Refuse,
        Accept
    };

    explicit NoTlsServer(std::string version = "8.4.0-no-tls", Login login = Login::Refuse)
        : m_version(std::move(version)), m_login(login), m_thread([this]() { run(); })
    {
    }

    ~NoTlsServer()
    {
        m_stop = true;
        m_thread.join();
    }

    unsigned int port() const { return m_listener.port; }

    static std::string packet(char sequence, const std::string& payload)
    {
        return std::string{static_cast<char>(payload.size()), '\0', '\0', sequence} + payload;
    }

    static std::string greeting(const std::string& version = "8.4.0-no-tls")
    {
        // LONG_PASSWORD, CONNECT_WITH_DB, PROTOCOL_41, SECURE_CONNECTION and PLUGIN_AUTH; not SSL (0x0800).
        std::string payload = std::string("\x0a") + version + '\0';
        payload += std::string("\x01\x00\x00\x00", 4) + "abcdefgh" + '\0';
        payload += std::string("\x09\x82\x21\x02\x00\x08\x00\x15", 8) + std::string(10, '\0');
        payload += std::string("ijklmnopqrst") + '\0' + "mysql_native_password" + '\0';
        return packet(0, payload);
    }

private:
    bool waitReadable(int socket) const
    {
        while (! m_stop) {
            pollfd entry{socket, POLLIN, 0};
            if (::poll(&entry, 1, 20) > 0) {
                return true;
            }
        }
        return false;
    }

    void run()
    {
        while (waitReadable(m_listener.socket())) {
            const int client = ::accept(m_listener.socket(), nullptr, nullptr);
            if (client < 0) {
                continue;
            }
            const std::string hello = greeting(m_version);
            (void) ::send(client, hello.data(), hello.size(), MSG_NOSIGNAL);
            char buffer[1024];
            if (waitReadable(client) && ::recv(client, buffer, sizeof(buffer), 0) > 0) {
                const std::string accepted("\x00\x00\x00\x02\x00\x00\x00", 7);
                const std::string reply =
                    packet(2, m_login == Login::Accept ? accepted : "\xff\x15\x04#28000Access denied");
                (void) ::send(client, reply.data(), reply.size(), MSG_NOSIGNAL);
                while (m_login == Login::Accept && waitReadable(client) &&
                       ::recv(client, buffer, sizeof(buffer), 0) > 0) {
                    const std::string ok = packet(1, accepted);
                    (void) ::send(client, ok.data(), ok.size(), MSG_NOSIGNAL);
                }
            }
            ::close(client);
        }
    }

    SilentServer m_listener;
    std::string m_version;
    Login m_login;
    std::atomic<bool> m_stop{false};
    std::thread m_thread;
};

std::string tlsCipher(MySqlDatabase& database)
{
    SqlQuery query(database);
    return query.exec("SHOW SESSION STATUS LIKE 'Ssl_cipher'") && query.next() ? query.value(1) : "query failed";
}

// SNF_MYSQL_TLS_DIR holds the ca.pem, client-cert.pem and client-key.pem of the test server (from its data
// directory) and capath, a directory with ca.pem prepared with `openssl rehash`.
std::string tlsFile(const std::string& name)
{
    const std::string directory = envOr("SNF_MYSQL_TLS_DIR", "");
    return directory.empty() ? directory : directory + "/" + name;
}

bool hasSslMode()
{
    auto options = testOptions();
    options.hostName = "127.0.0.1";
    options.port = 1;
    options.sslMode = MySqlDatabase::SslMode::Required;
    MySqlDatabase database(options);
    return database.open().error().message.find("MYSQL_OPT_SSL_MODE") == std::string::npos;
}

class MySqlTlsTest : public MySqlDatabaseTest
{
public:
    using SslMode = MySqlDatabase::SslMode;

    void SetUp() override
    {
        MySqlDatabaseTest::SetUp();
        if (! hasSslMode()) {
            GTEST_SKIP() << "The client library has no MYSQL_OPT_SSL_MODE";
        }
    }
};

}  // namespace

TEST_F(MySqlDatabaseTest, TlsOptionsAreNotSetByDefault)
{
    const MySqlDatabase::ConnectionOptions options;
    EXPECT_EQ(options.sslMode, MySqlDatabase::SslMode::Default);
    EXPECT_TRUE(options.sslCa.empty());
    EXPECT_TRUE(options.sslCaPath.empty());
    EXPECT_TRUE(options.sslCert.empty());
    EXPECT_TRUE(options.sslKey.empty());
    EXPECT_TRUE(options.sslCipher.empty());
}

TEST_F(MySqlDatabaseTest, UnsupportedTlsOptionFailsOpen)
{
    auto options = testOptions();
    // No client library knows this mode. MariaDB Connector/C rejects every mode.
    options.sslMode = static_cast<MySqlDatabase::SslMode>(99);
    MySqlDatabase database(options);
    std::vector<std::string> errors;
    database.errorOccurred.connect([&](const std::string& message) { errors.push_back(message); });

    const auto result = database.open();

    ASSERT_TRUE(result.isErr());
    EXPECT_FALSE(database.isOpen());
    EXPECT_EQ(result.error().code, SqlDatabase::DatabaseError::OpenFailed);
    EXPECT_NE(result.error().message.find("MYSQL_OPT_SSL_MODE"), std::string::npos) << result.error().message;
    EXPECT_EQ(errors, std::vector<std::string>{result.error().message});
}

TEST_F(MySqlDatabaseTest, DefaultModeConnectsWithoutTlsToAServerWithoutTls)
{
    NoTlsServer server;
    auto options = testOptions();
    options.hostName = "127.0.0.1";
    options.port = server.port();
    MySqlDatabase database(options);

    const auto result = database.open();

    ASSERT_TRUE(result.isErr());
    EXPECT_EQ(result.error().nativeCode, AccessDenied) << result.error().message;  // the login was sent
}

TEST_F(MySqlTlsTest, OnlyTheMandatoryModesRejectAServerWithoutTls)
{
    NoTlsServer server;
    auto options = testOptions();
    options.hostName = "127.0.0.1";
    options.port = server.port();
    options.sslCa = tlsFile("ca.pem");

    for (const SslMode mode : {SslMode::Disabled, SslMode::Preferred}) {
        options.sslMode = mode;
        MySqlDatabase database(options);
        const auto result = database.open();
        ASSERT_TRUE(result.isErr());
        EXPECT_EQ(result.error().nativeCode, AccessDenied) << static_cast<int>(mode) << result.error().message;
    }
    for (const SslMode mode : {SslMode::Required, SslMode::VerifyCa, SslMode::VerifyIdentity}) {
        options.sslMode = mode;
        MySqlDatabase database(options);
        const auto result = database.open();
        ASSERT_TRUE(result.isErr());
        EXPECT_FALSE(database.isOpen());
        EXPECT_EQ(result.error().code, SqlDatabase::DatabaseError::OpenFailed);
        EXPECT_EQ(result.error().nativeCode, SslConnectionError) << static_cast<int>(mode) << result.error().message;
    }
}

TEST_F(MySqlTlsTest, RequiredEncryptsTheConnectionAndDisabledDoesNot)
{
    auto options = testOptions();
    options.sslMode = SslMode::Required;
    MySqlDatabase encrypted(options);
    ASSERT_TRUE(encrypted.open()) << encrypted.errorString();
    EXPECT_NE(tlsCipher(encrypted), "");

    // The login above left the password in the server cache, which caching_sha2_password needs without TLS.
    options.sslMode = SslMode::Disabled;
    MySqlDatabase plain(options);
    ASSERT_TRUE(plain.open()) << plain.errorString();
    EXPECT_EQ(tlsCipher(plain), "");
}

TEST_F(MySqlTlsTest, VerifyCaNeedsACa)
{
    auto options = testOptions();
    options.sslMode = SslMode::VerifyCa;
    MySqlDatabase database(options);

    const auto result = database.open();

    ASSERT_TRUE(result.isErr());
    EXPECT_EQ(result.error().nativeCode, SslConnectionError) << result.error().message;
}

TEST_F(MySqlTlsTest, EveryFileAndCipherOptionReachesTheLibrary)
{
    using Options = MySqlDatabase::ConnectionOptions;
    const std::string missing = "/nonexistent/snf-tls.pem";

    for (const auto option : {&Options::sslCa, &Options::sslCert, &Options::sslKey, &Options::sslCipher}) {
        auto options = testOptions();
        options.sslMode = SslMode::Required;
        options.*option = missing;
        MySqlDatabase database(options);
        const auto result = database.open();
        ASSERT_TRUE(result.isErr());
        EXPECT_EQ(result.error().nativeCode, SslConnectionError) << result.error().message;
    }
}

TEST_F(MySqlTlsTest, CipherIsUsed)
{
    auto options = testOptions();
    options.sslMode = SslMode::Required;
    // sslCipher does not apply to TLS 1.3, so a server with TLS 1.3 may choose another cipher.
    options.sslCipher = "ECDHE-RSA-AES256-GCM-SHA384";
    MySqlDatabase database(options);
    ASSERT_TRUE(database.open()) << database.errorString();
    const std::string cipher = tlsCipher(database);
    EXPECT_TRUE(cipher == options.sslCipher || cipher.rfind("TLS_", 0) == 0) << cipher;
}

TEST_F(MySqlTlsTest, ServerCertificateIsVerified)
{
    auto options = testOptions();
    options.sslCa = tlsFile("ca.pem");
    if (options.sslCa.empty()) {
        GTEST_SKIP() << "SNF_MYSQL_TLS_DIR is not set";
    }

    options.sslMode = SslMode::VerifyCa;
    MySqlDatabase trusted(options);
    ASSERT_TRUE(trusted.open()) << trusted.errorString();
    EXPECT_NE(tlsCipher(trusted), "");

    // The certificate that MySQL generates does not carry the host name.
    options.sslMode = SslMode::VerifyIdentity;
    MySqlDatabase identity(options);
    const auto mismatch = identity.open();
    ASSERT_TRUE(mismatch.isErr());
    EXPECT_EQ(mismatch.error().nativeCode, SslConnectionError) << mismatch.error().message;

    // A valid certificate, but not of the CA that signed the server one.
    options.sslMode = SslMode::VerifyCa;
    options.sslCa = tlsFile("client-cert.pem");
    MySqlDatabase untrusted(options);
    const auto refused = untrusted.open();
    ASSERT_TRUE(refused.isErr());
    EXPECT_EQ(refused.error().nativeCode, SslConnectionError) << refused.error().message;
}

TEST_F(MySqlTlsTest, CaPathIsUsedToVerifyTheServer)
{
    const std::string directory = tlsFile("capath");
    if (directory.empty()) {
        GTEST_SKIP() << "SNF_MYSQL_TLS_DIR is not set";
    }

    auto options = testOptions();
    options.sslMode = SslMode::VerifyCa;
    options.sslCaPath = directory;
    MySqlDatabase database(options);
    ASSERT_TRUE(database.open()) << database.errorString();

    options.sslCaPath = "/nonexistent";
    MySqlDatabase refused(options);
    EXPECT_FALSE(refused.open());
}

TEST_F(MySqlTlsTest, ClientCertificateIsAccepted)
{
    auto options = testOptions();
    options.sslMode = SslMode::VerifyCa;
    options.sslCa = tlsFile("ca.pem");
    options.sslCert = tlsFile("client-cert.pem");
    options.sslKey = tlsFile("client-key.pem");
    if (options.sslCa.empty()) {
        GTEST_SKIP() << "SNF_MYSQL_TLS_DIR is not set";
    }

    MySqlDatabase database(options);
    ASSERT_TRUE(database.open()) << database.errorString();
    EXPECT_NE(tlsCipher(database), "");
}

namespace {

// Forwards TCP connections to the test server, and can go down and come back on the same port.
class ServerProxy
{
public:
    ServerProxy() { start(); }
    ~ServerProxy() { stop(); }

    void start()
    {
        m_listener = ::socket(AF_INET, SOCK_STREAM, 0);
        const int reuse = 1;
        ::setsockopt(m_listener, SOL_SOCKET, SO_REUSEADDR, &reuse, sizeof(reuse));
        sockaddr_in address{};
        address.sin_family = AF_INET;
        address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
        address.sin_port = htons(static_cast<std::uint16_t>(port));
        socklen_t length = sizeof(address);
        if (::bind(m_listener, reinterpret_cast<sockaddr*>(&address), length) != 0 || ::listen(m_listener, 4) != 0 ||
            ::getsockname(m_listener, reinterpret_cast<sockaddr*>(&address), &length) != 0) {
            ADD_FAILURE() << "The proxy cannot listen";
        }
        port = ntohs(address.sin_port);
        m_stop = false;
        m_thread = std::thread([this]() { run(); });
    }

    void stop()
    {
        if (m_thread.joinable()) {
            m_stop = true;
            m_thread.join();
        }
    }

    unsigned int port = 0;

private:
    static int connectToServer()
    {
        const auto options = testOptions();
        addrinfo hints{};
        hints.ai_family = AF_INET;
        hints.ai_socktype = SOCK_STREAM;
        addrinfo* found = nullptr;
        if (::getaddrinfo(options.hostName.c_str(), std::to_string(options.port).c_str(), &hints, &found) != 0) {
            return -1;
        }
        const int server = ::socket(AF_INET, SOCK_STREAM, 0);
        const bool connected = ::connect(server, found->ai_addr, found->ai_addrlen) == 0;
        ::freeaddrinfo(found);
        if (! connected) {
            ::close(server);
            return -1;
        }
        return server;
    }

    static bool forward(int from, int to)
    {
        char buffer[4096];
        const ssize_t size = ::recv(from, buffer, sizeof(buffer), 0);
        return size > 0 && ::send(to, buffer, static_cast<std::size_t>(size), MSG_NOSIGNAL) == size;
    }

    void run()
    {
        std::vector<std::pair<int, int>> links;
        while (! m_stop) {
            std::vector<pollfd> entries{{m_listener, POLLIN, 0}};
            for (const auto& [client, server] : links) {
                entries.push_back({client, POLLIN, 0});
                entries.push_back({server, POLLIN, 0});
            }
            if (::poll(entries.data(), entries.size(), 10) <= 0) {
                continue;
            }
            for (std::size_t i = links.size(); i-- > 0;) {
                const auto [client, server] = links[i];
                if ((entries[1 + 2 * i].revents != 0 && ! forward(client, server)) ||
                    (entries[2 + 2 * i].revents != 0 && ! forward(server, client))) {
                    ::close(client);
                    ::close(server);
                    links.erase(links.begin() + static_cast<std::ptrdiff_t>(i));
                }
            }
            if (entries[0].revents != 0) {
                const int client = ::accept(m_listener, nullptr, nullptr);
                const int server = connectToServer();
                if (server < 0) {
                    ::close(client);
                } else {
                    links.emplace_back(client, server);
                }
            }
        }
        for (const auto& [client, server] : links) {
            ::close(client);
            ::close(server);
        }
        ::close(m_listener);
    }

    int m_listener = -1;
    std::atomic<bool> m_stop{false};
    std::thread m_thread;
};

}  // namespace

TEST_F(MySqlDatabaseTest, TextCallReturnsItsRowsAndLeavesTheConnectionUsable)
{
    MySqlDatabase database(testOptions());
    ASSERT_TRUE(database.open()) << database.errorString();
    ASSERT_TRUE(database.execute("DROP PROCEDURE IF EXISTS snf_text_call"));
    ASSERT_TRUE(database.execute("CREATE PROCEDURE snf_text_call() BEGIN SELECT 1; SELECT 2; END"))
        << database.errorString();

    SqlQuery query(database);
    ASSERT_TRUE(query.exec("CALL snf_text_call()")) << query.errorString();
    ASSERT_TRUE(query.next());
    EXPECT_EQ(query.value(0), "1");
    EXPECT_FALSE(query.next());

    EXPECT_TRUE(database.execute("SELECT 1")) << database.errorString();
    EXPECT_TRUE(database.execute("DROP PROCEDURE snf_text_call"));
}

TEST_F(MySqlDatabaseTest, TextCallReportsAnErrorAfterItsFirstResult)
{
    MySqlDatabase database(testOptions());
    ASSERT_TRUE(database.open()) << database.errorString();
    ASSERT_TRUE(database.execute("DROP PROCEDURE IF EXISTS snf_text_fail"));
    ASSERT_TRUE(
        database.execute("CREATE PROCEDURE snf_text_fail() BEGIN SELECT 1; "
                         "SIGNAL SQLSTATE '45000' SET MYSQL_ERRNO = 1644, MESSAGE_TEXT = 'late'; END"))
        << database.errorString();

    const auto result = database.execute("CALL snf_text_fail()");
    ASSERT_TRUE(result.isErr());
    EXPECT_EQ(result.error().nativeCode, 1644);
    EXPECT_EQ(result.error().message, "late");

    EXPECT_TRUE(database.execute("SELECT 1")) << database.errorString();
    EXPECT_TRUE(database.execute("DROP PROCEDURE snf_text_fail"));
}

TEST_F(MySqlDatabaseTest, IdleConnectionClosedByTheServerIsDetectedByTheFirstQuery)
{
    for (const bool prepared : {false, true}) {
        MySqlDatabase database(testOptions());
        ASSERT_TRUE(database.open()) << database.errorString();
        SqlQuery query(database);
        if (prepared) {
            ASSERT_TRUE(query.prepare("SELECT 1")) << query.errorString();
        }
        ASSERT_TRUE(database.execute("SET SESSION wait_timeout = 1")) << database.errorString();
        std::this_thread::sleep_for(2500ms);

        EXPECT_FALSE(prepared ? query.exec() : query.exec("SELECT 1"));
        EXPECT_FALSE(database.isOpen()) << query.nativeError() << " " << query.errorString();
    }
}

TEST_F(MySqlDatabaseTest, AutoReconnectKeepsTryingUntilTheServerComesBack)
{
    ServerProxy proxy;
    auto options = testOptions();
    options.hostName = "127.0.0.1";
    options.port = proxy.port;
    MySqlDatabase database(options);
    database.setPingInterval(20ms);
    database.enableFeature(MySqlDatabase::PingTimeout | MySqlDatabase::AutoReconnect);
    ASSERT_TRUE(database.open()) << database.errorString();
    int errors = 0;
    database.errorOccurred.connect([&](const std::string&) { ++errors; });

    proxy.stop();
    ASSERT_TRUE(loopUntil(*app, [&]() { return errors >= 2; }));
    // Attempts after 20, 40 and 80 ms fail with the same error, which is not emitted again.
    const auto deadline = std::chrono::steady_clock::now() + 200ms;
    loopUntil(*app, [&]() { return std::chrono::steady_clock::now() > deadline; });
    EXPECT_EQ(errors, 2);  // the lost connection and the first failed attempt
    EXPECT_FALSE(database.isOpen());
    EXPECT_TRUE(database.isReconnecting());

    proxy.start();
    EXPECT_TRUE(loopUntil(*app, [&]() { return database.isOpen(); }));
    EXPECT_FALSE(database.isReconnecting());
    EXPECT_TRUE(database.execute("SELECT 1")) << database.errorString();
}

TEST_F(MySqlDatabaseTest, CloseStopsTheReconnectAttempts)
{
    ServerProxy proxy;
    auto options = testOptions();
    options.hostName = "127.0.0.1";
    options.port = proxy.port;
    MySqlDatabase database(options);
    database.setPingInterval(20ms);
    database.enableFeature(MySqlDatabase::PingTimeout | MySqlDatabase::AutoReconnect);
    ASSERT_TRUE(database.open()) << database.errorString();
    int errors = 0;
    database.errorOccurred.connect([&](const std::string&) { ++errors; });
    proxy.stop();
    ASSERT_TRUE(loopUntil(*app, [&]() { return errors >= 2; }));

    database.close();
    proxy.start();

    const int before = errors;
    const auto deadline = std::chrono::steady_clock::now() + 200ms;
    EXPECT_FALSE(loopUntil(*app, [&]() { return database.isOpen() || std::chrono::steady_clock::now() > deadline; }) &&
                 database.isOpen());
    EXPECT_EQ(errors, before);
}

namespace {

const auto KeepConnected = MySqlDatabase::PingTimeout | MySqlDatabase::AutoReconnect;

// Accepts connections as a TLS server and drops them during the handshake, as a server that is going down.
class DroppingTlsServer
{
public:
    DroppingTlsServer() : m_thread([this]() { run(); }) {}
    ~DroppingTlsServer()
    {
        m_stop = true;
        m_thread.join();
    }

    unsigned int port() const { return m_listener.port; }

private:
    void run()
    {
        std::string hello = NoTlsServer::greeting();
        hello[4 + 1 + 13 + 4 + 9 + 1] = '\x8a';  // adds CLIENT_SSL to the high byte of the capabilities
        while (! m_stop) {
            pollfd entry{m_listener.socket(), POLLIN, 0};
            if (::poll(&entry, 1, 10) <= 0) {
                continue;
            }
            const int client = ::accept(m_listener.socket(), nullptr, nullptr);
            (void) ::send(client, hello.data(), hello.size(), MSG_NOSIGNAL);
            char request[36];
            (void) ::recv(client, request, sizeof(request), MSG_WAITALL);
            ::close(client);
        }
    }

    SilentServer m_listener;
    std::atomic<bool> m_stop{false};
    std::thread m_thread;
};

}  // namespace

TEST_F(MySqlDatabaseTest, FirstOpenIsTriedAgainUntilTheServerIsThere)
{
    ServerProxy proxy;
    proxy.stop();
    auto options = testOptions();
    options.hostName = "127.0.0.1";
    options.port = proxy.port;
    MySqlDatabase database(options);
    database.setPingInterval(20ms);
    database.enableFeature(KeepConnected);
    std::vector<bool> reconnecting;
    database.errorOccurred.connect([&](const std::string&) { reconnecting.push_back(database.isReconnecting()); });

    const auto result = database.open();

    ASSERT_TRUE(result.isErr());
    EXPECT_TRUE(result.error().willReconnect);
    EXPECT_TRUE(database.isReconnecting());
    EXPECT_EQ(reconnecting, std::vector<bool>{true});

    const auto query = database.execute("SELECT 1");
    ASSERT_TRUE(query.isErr());
    EXPECT_TRUE(query.error().willReconnect);

    proxy.start();
    EXPECT_TRUE(loopUntil(*app, [&]() { return database.isOpen(); }));
    EXPECT_FALSE(database.isReconnecting());
}

TEST_F(MySqlDatabaseTest, FailedOpenIsNotTriedAgainWithoutBothFeatures)
{
    auto options = testOptions();
    options.hostName = "127.0.0.1";
    options.port = 1;
    for (const auto features : {MySqlDatabase::NoFeatures, MySqlDatabase::PingTimeout, MySqlDatabase::AutoReconnect}) {
        MySqlDatabase database(options);
        database.enableFeature(features);
        const auto result = database.open();
        ASSERT_TRUE(result.isErr());
        EXPECT_FALSE(result.error().willReconnect) << features;
        EXPECT_FALSE(database.isReconnecting()) << features;
    }
}

TEST_F(MySqlDatabaseTest, DisablingAFeatureStopsTheAttempts)
{
    auto options = testOptions();
    options.hostName = "127.0.0.1";
    options.port = 1;
    for (const auto feature : {MySqlDatabase::PingTimeout, MySqlDatabase::AutoReconnect}) {
        MySqlDatabase database(options);
        database.enableFeature(KeepConnected);
        ASSERT_TRUE(database.open().error().willReconnect);
        database.disableFeature(feature);
        EXPECT_FALSE(database.isReconnecting()) << feature;
    }
}

TEST_F(MySqlDatabaseTest, WrongPasswordIsNotTriedAgain)
{
    auto options = testOptions();
    MySqlDatabase probe(options);
    if (! probe.open()) {
        GTEST_SKIP() << "MySQL test database is not available: " << probe.errorString();
    }
    options.password = "definitely-wrong";
    MySqlDatabase database(options);
    database.setPingInterval(10ms);
    database.enableFeature(KeepConnected);
    int errors = 0;
    database.errorOccurred.connect([&](const std::string&) { ++errors; });

    const auto result = database.open();

    ASSERT_TRUE(result.isErr());
    EXPECT_EQ(result.error().nativeCode, AccessDenied);
    EXPECT_FALSE(result.error().willReconnect);
    const auto deadline = std::chrono::steady_clock::now() + 100ms;
    loopUntil(*app, [&]() { return std::chrono::steady_clock::now() > deadline; });
    EXPECT_EQ(errors, 1);
}

TEST_F(MySqlDatabaseTest, AttemptsStopWhenTheServerRefusesTheLogin)
{
    unsigned int port = 0;
    std::vector<bool> reconnecting;
    MySqlDatabase database;
    database.setPingInterval(20ms);
    database.enableFeature(KeepConnected);
    database.errorOccurred.connect([&](const std::string&) { reconnecting.push_back(database.isReconnecting()); });
    {
        SilentServer reserved;
        port = reserved.port;
    }
    auto options = testOptions();
    options.hostName = "127.0.0.1";
    options.port = port;
    database.setConnectionOptions(options);
    ASSERT_TRUE(database.open().error().willReconnect);

    // The options may change between attempts: the next one reaches a server that refuses the login.
    NoTlsServer server;
    options.port = server.port();
    database.setConnectionOptions(options);

    EXPECT_TRUE(loopUntil(*app, [&]() { return ! database.isReconnecting(); }));
    EXPECT_EQ(reconnecting, (std::vector<bool>{true, false}));
    EXPECT_EQ(database.nativeError(), AccessDenied);
}

TEST_F(MySqlDatabaseTest, AutomaticAttemptsAreBoundedWithoutAConnectTimeout)
{
    SilentServer silent;
    for (const auto timeout : {0s, 1s}) {
        auto options = testOptions();
        options.hostName = "127.0.0.1";
        options.port = 1;
        options.connectTimeout = timeout;
        MySqlDatabase database(options);
        database.setPingInterval(10ms);
        database.enableFeature(KeepConnected);
        ASSERT_TRUE(database.open().error().willReconnect);
        int errors = 0;
        database.errorOccurred.connect([&](const std::string&) { ++errors; });
        options.port = silent.port;  // accepts the connection and never answers
        database.setConnectionOptions(options);

        const auto start = std::chrono::steady_clock::now();
        EXPECT_TRUE(loopUntil(*app, [&]() { return errors == 1; }));

        const auto elapsed = std::chrono::steady_clock::now() - start;
        const std::chrono::seconds expected = timeout == 0s ? 5s : timeout;
        EXPECT_GE(elapsed, expected - 500ms);
        EXPECT_LT(elapsed, expected + 2s);
        EXPECT_TRUE(database.isReconnecting());
    }
}

namespace {

// Runs @p work on the owner thread of @p node and waits for it.
void runOnOwner(Node& node, const std::function<void()>& work)
{
    std::promise<void> done;
    node.ownerEventLoop()->post([&]() {
        work();
        done.set_value();
    });
    done.get_future().wait();
}

}  // namespace

TEST_F(MySqlDatabaseTest, OpenConnectionIsUsableAfterMovingToAThreadPoolAndBack)
{
    OwnerThreadNode<MySqlDatabase> database(new MySqlDatabase(testOptions()));
    ASSERT_TRUE(database->open()) << database->errorString();
    const std::string connectionId = serverConnectionId(*database);
    ASSERT_TRUE(database->execute("SET @snf_moved = 7")) << database->errorString();
    const std::thread::id mainThread = std::this_thread::get_id();

    ASSERT_TRUE(database->moveToThreadPool());
    ASSERT_NE(database->ownerThreadId(), mainThread);
    std::string workerId;
    std::string variable;
    bool prepared = false;
    runOnOwner(*database, [&]() {
        workerId = serverConnectionId(*database);
        SqlQuery query(*database);
        if (query.exec("SELECT @snf_moved") && query.next()) {
            variable = query.value(0);
        }
        SqlQuery statement(*database);
        prepared = statement.prepare("SELECT ?") && statement.bindValue(0, Variant(std::string("x"))) &&
                   statement.exec() && statement.next();
    });
    EXPECT_EQ(workerId, connectionId);  // the same connection, with its session state
    EXPECT_EQ(variable, "7");
    EXPECT_TRUE(prepared);

    ASSERT_TRUE(database->moveToThread(mainThread));
    ASSERT_TRUE(loopUntil(*app, [&]() { return database->ownerThreadId() == mainThread; }));
    EXPECT_EQ(serverConnectionId(*database), connectionId);
}

TEST_F(MySqlDatabaseTest, AttemptsContinueOnTheWorkerAfterMoving)
{
    ServerProxy proxy;
    proxy.stop();
    auto options = testOptions();
    options.hostName = "127.0.0.1";
    options.port = proxy.port;
    std::promise<std::thread::id> connectedOn;
    std::atomic<int> connections{0};
    OwnerThreadNode<MySqlDatabase> database(new MySqlDatabase(options));
    database->setPingInterval(20ms);
    database->enableFeature(KeepConnected);
    database->connectionChanged.connect([&](bool connected) {
        if (connected && ++connections == 1) {
            connectedOn.set_value(std::this_thread::get_id());
        }
    });
    ASSERT_TRUE(database->open().error().willReconnect);

    ASSERT_TRUE(database->moveToThreadPool());
    const std::thread::id worker = database->ownerThreadId();
    proxy.start();

    auto connected = connectedOn.get_future();
    ASSERT_EQ(connected.wait_for(5s), std::future_status::ready);
    EXPECT_EQ(connected.get(), worker);
    bool queried = false;
    runOnOwner(*database, [&]() { queried = database->execute("SELECT 1").isOk(); });
    EXPECT_TRUE(queried);
}

TEST_F(MySqlDatabaseTest, AttemptsContinueInATaskPoolAfterMoving)
{
    ServerProxy proxy;
    proxy.stop();
    auto options = testOptions();
    options.hostName = "127.0.0.1";
    options.port = proxy.port;
    std::atomic<bool> isConnected{false};
    PooledDatabaseHandle worker;
    auto* database = new MySqlDatabase(options, worker.get());
    database->setPingInterval(20ms);
    database->enableFeature(KeepConnected);
    database->connectionChanged.connect([&](bool connected) { isConnected = connected; });
    ASSERT_TRUE(database->open().error().willReconnect);

    ASSERT_TRUE(worker.get()->moveToTaskPool());
    proxy.start();

    EXPECT_TRUE(loopUntil(*app, [&]() { return isConnected.load(); }));
}

TEST_F(MySqlDatabaseTest, MovingRepeatedlyKeepsTheConnectionWithTheTimerRunning)
{
    ThreadPool threads(3);
    const std::vector<std::thread::id> workers = threads.workerThreadIds();
    ASSERT_EQ(workers.size(), 3U);
    std::atomic<int> changes{0};
    OwnerThreadNode<MySqlDatabase> database(new MySqlDatabase(testOptions()));
    ASSERT_TRUE(database->open()) << database->errorString();
    database->connectionChanged.connect([&](bool) { ++changes; });
    const std::string connectionId = serverConnectionId(*database);
    database->setPingInterval(1ms);
    database->enableFeature(KeepConnected);

    for (std::size_t i = 0; i < 150; ++i) {
        const std::thread::id target = workers[i % workers.size()];
        ASSERT_TRUE(database->moveToThread(target));
        ASSERT_TRUE(loopUntil(*app, [&]() { return database->ownerThreadId() == target; }));
    }

    std::string lastId;
    runOnOwner(*database, [&]() { lastId = serverConnectionId(*database); });
    EXPECT_EQ(lastId, connectionId);
    EXPECT_EQ(changes, 0);
}

TEST_F(MySqlDatabaseTest, PingTellsWhetherMoreAttemptsFollow)
{
    ServerProxy proxy;
    auto options = testOptions();
    options.hostName = "127.0.0.1";
    options.port = proxy.port;
    MySqlDatabase database(options);
    ASSERT_TRUE(database.open()) << database.errorString();
    database.enableFeature(KeepConnected);

    proxy.stop();
    const auto down = database.ping();
    ASSERT_TRUE(down.isErr());
    EXPECT_TRUE(down.error().willReconnect);

    proxy.start();
    ASSERT_TRUE(database.open()) << database.errorString();
    ASSERT_TRUE(killConnection(serverConnectionId(database)));
    const auto restored = database.ping();
    ASSERT_TRUE(restored.isErr());
    EXPECT_FALSE(restored.error().willReconnect);
    EXPECT_TRUE(database.isOpen());
}

TEST_F(MySqlTlsTest, InvalidTlsSetupIsNotTriedAgain)
{
    auto options = testOptions();
    options.sslMode = SslMode::VerifyCa;
    std::vector<std::string> authorities{"", "/nonexistent/snf-tls.pem"};
    if (! tlsFile("client-cert.pem").empty()) {
        authorities.push_back(tlsFile("client-cert.pem"));  // not the CA of the server
    }
    for (const std::string& authority : authorities) {
        options.sslCa = authority;
        MySqlDatabase database(options);
        database.enableFeature(KeepConnected);
        const auto result = database.open();
        ASSERT_TRUE(result.isErr());
        EXPECT_EQ(result.error().nativeCode, SslConnectionError);
        EXPECT_FALSE(result.error().willReconnect) << result.error().message;
    }
}

TEST_F(MySqlTlsTest, ServerLostDuringTheTlsHandshakeIsTriedAgain)
{
    DroppingTlsServer server;
    auto options = testOptions();
    options.hostName = "127.0.0.1";
    options.port = server.port();
    options.sslMode = SslMode::Required;
    MySqlDatabase database(options);
    database.enableFeature(KeepConnected);

    const auto result = database.open();

    ASSERT_TRUE(result.isErr());
    EXPECT_EQ(result.error().nativeCode, SslConnectionError) << result.error().message;
    EXPECT_TRUE(result.error().willReconnect) << result.error().message;
}

TEST_F(MySqlDatabaseTest, EmptyDatabaseNameIsEmittedAsAnError)
{
    MySqlDatabase database;
    int errors = 0;
    database.errorOccurred.connect([&](const std::string&) { ++errors; });
    EXPECT_FALSE(database.open());
    EXPECT_EQ(errors, 1);
}

TEST_F(MySqlDatabaseTest, SlotMayDeleteTheDatabaseWhileOpenFails)
{
    auto options = testOptions();
    options.hostName = "127.0.0.1";
    options.port = 1;
    auto* database = new MySqlDatabase(options);
    NodePtr<MySqlDatabase> watch(database);
    database->errorOccurred.connect([database](const std::string&) { delete database; });

    const auto result = database->open();

    ASSERT_TRUE(result.isErr());
    EXPECT_EQ(result.error().code, SqlDatabase::DatabaseError::OpenFailed);
    EXPECT_FALSE(watch);
}

TEST_F(MySqlDatabaseTest, SlotMayDeleteTheDatabaseWhenItOpens)
{
    auto* database = new MySqlDatabase(testOptions());
    NodePtr<MySqlDatabase> watch(database);
    database->connectionChanged.connect([database](bool) { delete database; });

    const auto result = database->open();

    if (watch) {
        delete database;
        GTEST_SKIP() << "MySQL test database is not available";
    }
    EXPECT_TRUE(result.isErr());  // nothing is left open
}

TEST_F(MySqlDatabaseTest, SlotMayDeleteTheDatabaseWhenPingFindsALostConnection)
{
    for (const bool fromError : {false, true}) {
        auto* database = new MySqlDatabase(testOptions());
        NodePtr<MySqlDatabase> watch(database);
        std::string skipReason;
        if (! openAndKill(*database, skipReason)) {
            delete database;
            GTEST_SKIP() << skipReason;
        }
        if (fromError) {
            database->errorOccurred.connect([database](const std::string&) { delete database; });
        } else {
            database->connectionChanged.connect([database](bool) { delete database; });
        }

        EXPECT_TRUE(database->ping().isErr());
        EXPECT_FALSE(watch);
    }
}

TEST_F(MySqlDatabaseTest, SlotMayDeleteTheDatabaseWhenThePingTimerFails)
{
    auto* database = new MySqlDatabase(testOptions());
    NodePtr<MySqlDatabase> watch(database);
    std::string skipReason;
    if (! openAndKill(*database, skipReason)) {
        delete database;
        GTEST_SKIP() << skipReason;
    }
    database->errorOccurred.connect([database](const std::string&) { delete database; });
    database->setPingInterval(10ms);
    database->enableFeature(MySqlDatabase::PingTimeout | MySqlDatabase::AutoReconnect);

    EXPECT_TRUE(loopUntil(*app, [&]() { return ! watch; }));
}

TEST_F(MySqlDatabaseTest, SlotMayCloseTheDatabaseToCancelTheReconnection)
{
    MySqlDatabase database(testOptions());
    std::string skipReason;
    if (! openAndKill(database, skipReason)) {
        GTEST_SKIP() << skipReason;
    }
    database.enableFeature(MySqlDatabase::AutoReconnect);
    database.errorOccurred.connect([&](const std::string&) { database.close(); });

    EXPECT_FALSE(database.ping());
    EXPECT_FALSE(database.isOpen());
}

TEST_F(MySqlDatabaseTest, QueryMayOutliveItsDatabase)
{
    auto database = std::make_unique<MySqlDatabase>(testOptions());
    ASSERT_TRUE(database->open()) << database->errorString();
    SqlQuery text(*database);
    ASSERT_TRUE(text.exec("SELECT 1")) << text.errorString();
    SqlQuery prepared(*database);
    ASSERT_TRUE(prepared.prepare("SELECT 1")) << prepared.errorString();
    ASSERT_TRUE(prepared.exec()) << prepared.errorString();

    database.reset();

    EXPECT_FALSE(prepared.next());
    EXPECT_FALSE(prepared.exec());
    EXPECT_FALSE(text.exec("SELECT 1"));
    EXPECT_EQ(text.lastError(), SqlDatabase::DatabaseError::InvalidOperation);
}

TEST_F(MySqlTlsTest, MissingCaDoesNotFallBackToAConnectionWithoutTls)
{
    for (const SslMode mode : {SslMode::Default, SslMode::Preferred}) {
        auto options = testOptions();
        options.sslMode = mode;
        options.sslCa = "/nonexistent/snf-tls.pem";
        MySqlDatabase database(options);
        EXPECT_FALSE(database.open()) << static_cast<int>(mode) << " cipher: " << tlsCipher(database);
    }
}

TEST_F(MySqlDatabaseTest, OpenWritesNothingToStderr)
{
    auto options = testOptions();
    options.connectTimeout = 5s;
    options.readTimeout = 5s;
    options.writeTimeout = 5s;
    MySqlDatabase database(options);

    ::testing::internal::CaptureStderr();
    const bool opened = database.open().isOk();
    database.close();
    const bool reopened = database.open().isOk();
    const std::string output = ::testing::internal::GetCapturedStderr();

    EXPECT_TRUE(opened && reopened) << database.errorString();
    EXPECT_EQ(output, "");
}

TEST_F(MySqlDatabaseTest, ClientVersionsAreKnownWithoutAConnection)
{
    for (const auto& version : {MySqlDatabase::compiledClientVersion(), MySqlDatabase::clientVersion()}) {
        EXPECT_NE(version.product, MySqlDatabase::Product::Unknown);
        EXPECT_GE(version.number, 30000U) << version.text;
        EXPECT_FALSE(version.text.empty());
    }
}

TEST_F(MySqlDatabaseTest, ServerVersionMatchesTheServerWhileOpen)
{
    MySqlDatabase database(testOptions());
    EXPECT_EQ(database.serverVersion().product, MySqlDatabase::Product::Unknown);
    ASSERT_TRUE(database.open()) << database.errorString();

    SqlQuery query(database);
    ASSERT_TRUE(query.exec("SELECT VERSION()") && query.next()) << query.errorString();
    const auto version = database.serverVersion();
    EXPECT_EQ(version.text, query.value(0));
    EXPECT_NE(version.product, MySqlDatabase::Product::Unknown);
    EXPECT_GE(version.number, 50000U);

    database.close();
    EXPECT_EQ(database.serverVersion().product, MySqlDatabase::Product::Unknown);
    EXPECT_EQ(database.serverVersion().number, 0U);
}

TEST_F(MySqlDatabaseTest, ServerVersionTellsMySqlFromMariaDb)
{
    using Product = MySqlDatabase::Product;
    struct Case {
        std::string greeting;
        Product product;
        unsigned int number;
        std::string text;
    };
    for (const Case& expected : {
             Case{"8.0.35-26.16", Product::MySql, 80035, "8.0.35-26.16"},
             Case{"8.0.46-0ubuntu0.24.04.6", Product::MySql, 80046, "8.0.46-0ubuntu0.24.04.6"},
             Case{"5.5.5-10.11.6-MariaDB-log", Product::MariaDb, 101106, "10.11.6-MariaDB-log"},
             Case{"11.4.2-MariaDB", Product::MariaDb, 110402, "11.4.2-MariaDB"},
         }) {
        const NoTlsServer server(expected.greeting, NoTlsServer::Login::Accept);
        auto options = testOptions();
        options.hostName = "127.0.0.1";
        options.port = server.port();
        MySqlDatabase database(options);
        if (! database.open() && ! hasSslMode()) {
            GTEST_SKIP() << "This client library requires TLS: " << database.errorString();
        }
        ASSERT_TRUE(database.isOpen()) << database.errorString();

        const auto version = database.serverVersion();
        EXPECT_EQ(version.product, expected.product) << expected.greeting;
        EXPECT_EQ(version.number, expected.number) << expected.greeting;
        EXPECT_EQ(version.text, expected.text) << expected.greeting;
    }
}
