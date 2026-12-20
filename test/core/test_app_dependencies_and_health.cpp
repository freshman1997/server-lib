#include "app/application.h"

#include <iostream>
#include <chrono>
#include <memory>
#include <string>
#include <vector>

namespace
{
    bool check(bool cond, const char *msg)
    {
        if (!cond) {
            std::cerr << "[FAIL] " << msg << "\n";
            return false;
        }
        return true;
    }

    class OrderService : public yuan::app::Service
    {
    public:
        OrderService(std::string name,
                     std::vector<std::string> &start_log,
                     std::vector<std::string> &stop_log,
                     yuan::app::HealthStatus h = yuan::app::HealthStatus::healthy,
                     bool fail_init = false,
                     bool fail_start = false)
            : name_(std::move(name)),
              start_log_(start_log),
              stop_log_(stop_log),
              health_(h),
              fail_init_(fail_init),
              fail_start_(fail_start)
        {
        }

        bool init() override { return !fail_init_; }
        bool start() override
        {
            if (fail_start_) {
                return false;
            }
            start_log_.push_back(name_);
            return true;
        }
        bool stop() override
        {
            stop_log_.push_back(name_);
            return true;
        }
        yuan::app::HealthStatus health() const override { return health_; }

    private:
        std::string name_;
        std::vector<std::string> &start_log_;
        std::vector<std::string> &stop_log_;
        yuan::app::HealthStatus health_;
        bool fail_init_ = false;
        bool fail_start_ = false;
    };

    class ShutdownPhaseService : public yuan::app::Service
    {
    public:
        explicit ShutdownPhaseService(std::vector<std::string> &events,
                                      bool drain_result = true)
            : events_(events), drain_result_(drain_result)
        {
        }

        bool init() override { return true; }
        bool start() override
        {
            events_.push_back("start");
            return true;
        }
        bool stop_listeners() override
        {
            events_.push_back("listeners");
            return true;
        }
        bool drain_io(const std::chrono::steady_clock::time_point &) override
        {
            events_.push_back("drain");
            return drain_result_;
        }
        bool stop() override
        {
            events_.push_back("cleanup");
            return true;
        }

    private:
        std::vector<std::string> &events_;
        bool drain_result_;
    };
}

int main()
{
    // 1. Topological start order & reverse stop order + aggregate health
    {
        std::vector<std::string> starts;
        std::vector<std::string> stops;
        yuan::app::Application app;

        yuan::app::ServiceDescriptor api_desc;
        api_desc.name = "api";
        api_desc.depends_on = { "db", "cache" };
        app.add_service(api_desc, std::make_shared<OrderService>("api", starts, stops, yuan::app::HealthStatus::degraded));

        yuan::app::ServiceDescriptor cache_desc;
        cache_desc.name = "cache";
        cache_desc.depends_on = { "db" };
        app.add_service(cache_desc, std::make_shared<OrderService>("cache", starts, stops));

        yuan::app::ServiceDescriptor db_desc;
        db_desc.name = "db";
        app.add_service(db_desc, std::make_shared<OrderService>("db", starts, stops));

        if (!check(app.start(), "app.start with valid DAG should succeed")) {
            return 1;
        }
        if (!check(starts.size() == 3 && starts[0] == "db" && starts[1] == "cache" && starts[2] == "api",
                   "services should start in topological order (db -> cache -> api)")) {
            return 1;
        }
        if (!check(app.health() == yuan::app::HealthStatus::degraded,
                   "application health should aggregate degraded status")) {
            return 1;
        }
        if (!check(app.stop(), "app.stop should succeed")) {
            return 1;
        }
        if (!check(stops.size() == 3 && stops[0] == "api" && stops[1] == "cache" && stops[2] == "db",
                   "services should stop in reverse topological order (api -> cache -> db)")) {
            return 1;
        }
    }

    // 2. Cycle detection
    {
        std::vector<std::string> starts;
        std::vector<std::string> stops;
        yuan::app::Application app;

        yuan::app::ServiceDescriptor a;
        a.name = "a";
        a.depends_on = { "b" };
        app.add_service(a, std::make_shared<OrderService>("a", starts, stops));

        yuan::app::ServiceDescriptor b;
        b.name = "b";
        b.depends_on = { "a" };
        app.add_service(b, std::make_shared<OrderService>("b", starts, stops));

        if (!check(!app.init(), "cyclic dependency should fail init")) {
            return 1;
        }
    }

    // 3. Missing dependency detection
    {
        std::vector<std::string> starts;
        std::vector<std::string> stops;
        yuan::app::Application app;

        yuan::app::ServiceDescriptor a;
        a.name = "a";
        a.depends_on = { "nonexistent" };
        app.add_service(a, std::make_shared<OrderService>("a", starts, stops));

        if (!check(!app.init(), "missing dependency should fail init")) {
            return 1;
        }
    }

    // 4. Init failure rollback
    {
        std::vector<std::string> starts;
        std::vector<std::string> stops;
        yuan::app::Application app;

        app.add_service("s1", std::make_shared<OrderService>("s1", starts, stops));
        yuan::app::ServiceDescriptor s2;
        s2.name = "s2";
        s2.depends_on = { "s1" };
        app.add_service(s2, std::make_shared<OrderService>("s2", starts, stops, yuan::app::HealthStatus::healthy, true, false));

        if (!check(!app.init(), "init failure should return false")) {
            return 1;
        }
        if (!check(stops.size() == 1 && stops[0] == "s1", "init failure should roll back s1")) {
            return 1;
        }
        if (!check(!app.context().services.service_registry->find_service("s1"),
                   "init rollback should unregister s1 from ServiceRegistry")) {
            return 1;
        }
    }

    // 5. Start failure rollback
    {
        std::vector<std::string> starts;
        std::vector<std::string> stops;
        yuan::app::Application app;

        app.add_service("s1", std::make_shared<OrderService>("s1", starts, stops));
        yuan::app::ServiceDescriptor s2;
        s2.name = "s2";
        s2.depends_on = { "s1" };
        app.add_service(s2, std::make_shared<OrderService>("s2", starts, stops, yuan::app::HealthStatus::healthy, false, true));

        if (!check(!app.start(), "start failure should return false")) {
            return 1;
        }
        if (!check(stops.size() == 1 && stops[0] == "s1", "start failure should roll back s1")) {
            return 1;
        }
        if (!check(!app.is_initialized() && !app.is_running(), "start rollback should reset lifecycle flags")) {
            return 1;
        }
        if (!check(!app.context().services.service_registry->find_service("s1"),
                   "start rollback should unregister s1 from ServiceRegistry")) {
            return 1;
        }
    }

    // 6. Worker shutdown is ordered as stop listeners -> drain I/O -> cleanup.
    {
        std::vector<std::string> events;
        yuan::app::Application app;
        app.add_service("network", std::make_shared<ShutdownPhaseService>(events));
        if (!check(app.start(), "shutdown phase service should start")) {
            return 1;
        }
        if (!check(app.stop(), "shutdown phase service should stop")) {
            return 1;
        }
        if (!check(events.size() == 4 && events[0] == "start" &&
                       events[1] == "listeners" && events[2] == "drain" &&
                       events[3] == "cleanup",
                   "shutdown phases should run in order")) {
            return 1;
        }
    }

    // 7. A service drain failure still reaches cleanup and is reported.
    {
        std::vector<std::string> events;
        yuan::app::Application app;
        app.add_service("network", std::make_shared<ShutdownPhaseService>(events, false));
        if (!check(app.start(), "drain failure service should start")) {
            return 1;
        }
        if (!check(!app.stop(), "drain failure should be reported")) {
            return 1;
        }
        if (!check(events.size() == 4 && events.back() == "cleanup",
                   "cleanup should run after drain failure")) {
            return 1;
        }
    }

    std::cout << "app_dependencies_and_health test passed\n";
    return 0;
}
