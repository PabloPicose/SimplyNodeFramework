#pragma once

/**
 * @file PoolError.h
 * @brief Why a task pool refused a task.
 */

namespace snf {

/**
 * @enum PoolError
 * @ingroup SNFCore
 * @brief Why `TaskPool::start()` or `ThreadPool::start()` did not accept a task.
 */
enum class PoolError {
    NullTask,   ///< The runnable is null or the task is empty.
    Stopped,    ///< The pool is shutting down, or already shut down.
    NoWorkers,  ///< The pool has no worker threads (single-threaded WebAssembly builds).
};

}  // namespace snf
