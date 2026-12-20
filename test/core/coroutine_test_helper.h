#ifndef __YUAN_TEST_COROUTINE_TEST_HELPER_H__
#define __YUAN_TEST_COROUTINE_TEST_HELPER_H__

#include <exception>
#include <utility>

#include "coroutine/runtime_view.h"
#include "coroutine/task.h"
#include "event/event_loop.h"

namespace yuan::test
{
    template <typename T>
    yuan::coroutine::TaskResult<T> run_task(yuan::coroutine::RuntimeView runtime, yuan::coroutine::Task<T> task)
    {
        if (!runtime.event_loop()) {
            task.resume();
            return task.take_result();
        }

        yuan::coroutine::TaskResult<T> result;
        auto driver = [&]() -> yuan::coroutine::Task<void> {
            co_await runtime.schedule();
            try {
                result.value = co_await task;
            } catch (...) {
                result.error = std::current_exception();
            }
            result.completed = true;
            runtime.event_loop()->quit();
        };

        auto driver_task = driver();
        driver_task.resume();
        runtime.event_loop()->loop();
        return result;
    }

    inline yuan::coroutine::TaskVoidResult run_task(yuan::coroutine::RuntimeView runtime, yuan::coroutine::Task<void> task)
    {
        if (!runtime.event_loop()) {
            task.resume();
            return task.take_result();
        }

        yuan::coroutine::TaskVoidResult result;
        auto driver = [&]() -> yuan::coroutine::Task<void> {
            co_await runtime.schedule();
            try {
                co_await task;
            } catch (...) {
                result.error = std::current_exception();
            }
            result.completed = true;
            runtime.event_loop()->quit();
        };

        auto driver_task = driver();
        driver_task.resume();
        runtime.event_loop()->loop();
        return result;
    }
} // namespace yuan::test

#endif
