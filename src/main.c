/**
 * @file apps/example/src/main.c
 * @brief Example KokoOS application demonstrating IPC, hooks, multi-entry threads, and device I/O.
 *
 * Demonstrates zero-overhead compile-time registration of:
 *   - Typed lock-free IPC channel (MSG_CHANNEL_DEFINE)
 *   - Opt-in lifecycle, event, and idle-sleep hooks (APP_ON_*)
 *   - Static multi-entry threads with exact per-entry stacks (APP_DEFINE / ENTRY_DEFINE)
 *   - POSIX-style device I/O (open / read / write / close) and app_spawn()
 *
 * Runs identically both linked into the KokoOS image (`make run WITH_EXAMPLE=1`)
 * and standalone on the host (`make -C apps/example run`).
 */

#if defined(EXAMPLE_BENCHMARK)

#include "../benchmark/benchmark.h"

#include "config_defaults.h"
#include <sys/app.h>

static int example_main(int argc, char **argv)
{
    (void)argc;
    (void)argv;
    rtos_bench_run();
    return 0;
}

static int example_worker(int argc, char **argv)
{
    (void)argc;
    (void)argv;
    rtos_bench_worker(NULL);
    return 0;
}

APP_DEFINE("example", example_main, APP_ROLE_ONESHOT | APP_ROLE_APP,
           8u, 2048u);
ENTRY_DEFINE(worker, "example-worker", example_worker, APP_ROLE_DAEMON,
             10u, 2048u);

#else

#include <fcntl.h>
#include <pthread.h>
#include <stdio.h>
#include <sys/app.h>
#include <sys/ipc.h>
#include <unistd.h>

/** @brief Typed lock-free SPSC message channel with 4 uint32_t slots. */
MSG_CHANNEL_DEFINE(example_chan_t, uint32_t, 4);

/** @brief Static IPC channel instance shared between example_main() and example_worker(). */
static example_chan_t example_chan = MSG_CHANNEL_INIT;

/* --- Opt-in Lifecycle, Event & Sleep Hooks ---
 * Each APP_ON_* macro emits one entry into a dedicated linker section
 * (.app_init, .app_exit, .app_event, .app_sleep, .app_wake). When the
 * corresponding ENABLE_* flag is 0, the macro compiles away cleanly and
 * these static functions are stripped by the compiler with 0 bytes overhead.
 */

/**
 * @brief Application initialization hook invoked before entry threads start.
 * @return 0 on success.
 */
static int example_on_init(void)
{
    printf("[example] on_init hook\n");
    return 0;
}

/**
 * @brief Application exit hook invoked when the primary example_main() entry returns.
 */
static void example_on_exit(void)
{
    printf("[example] on_exit hook\n");
}

/**
 * @brief Service event handler invoked by app_broadcast_event().
 * @param event Application-defined event identifier.
 * @param data Optional NUL-terminated string payload, or NULL.
 * @return 0 on success.
 */
static int example_on_event(uint32_t event, void *data)
{
    printf("[example] service event=%u data=%s\n",
           (unsigned)event, data ? (const char *)data : "(null)");
    return 0;
}

/**
 * @brief Power-management hook invoked before the runtime enters idle sleep.
 */
static void example_on_sleep(void)
{
    printf("[example] on_sleep hook\n");
}

/**
 * @brief Power-management hook invoked after the runtime wakes from idle sleep.
 */
static void example_on_wake(void)
{
    printf("[example] on_wake hook\n");
}

/* --- Application Entry Functions ---
 * Every entry (primary, daemon, and on-demand command) shares the same
 * `static int fn(int argc, char **argv)` signature so multi-app builds never
 * collide on global `main` symbols.
 */

/**
 * @brief On-demand command entry spawned via app_spawn("example-cmd", ...).
 * @param argc Argument count passed to the command.
 * @param argv Argument vector passed to the command.
 * @return 0 on success.
 */
static int example_cmd(int argc, char **argv)
{
    printf("[example-cmd] invoked argc=%d arg0=%s\n",
           argc, (argc > 0 && argv[0]) ? argv[0] : "(none)");
    return 0;
}

/**
 * @brief Background daemon entry that drains messages from example_chan.
 * @param argc Unused argument count.
 * @param argv Unused argument vector.
 * @return 0 on completion.
 * @note Sleeps 5 ms cooperatively via usleep() before polling example_chan.
 */
static int example_worker(int argc, char **argv)
{
    (void)argc;
    (void)argv;
    printf("[example-worker] daemon tick\n");
    usleep(5000u);

    uint32_t flags = event_flags_try_take_any(&example_chan.events, MSG_EVENT_DATA);
    uint32_t msg = 0u;
    unsigned count = 0u;
    while (msg_try_recv(&example_chan, &msg) == 0)
    {
        count++;
        printf("[example-worker] recv[%u]=0x%08x flags=0x%x\n",
               count, (unsigned)msg, (unsigned)flags);
    }

    printf("[example-worker] done\n");
    return 0;
}

/**
 * @brief Primary example application entry point.
 * @param argc Unused argument count.
 * @param argv Unused argument vector.
 * @return 0 on completion.
 * @note Exercises write(), open()/close() on /dev/tty0, app_list(),
 *       msg_try_send(), app_spawn(), and app_broadcast_event().
 */
static int example_main(int argc, char **argv)
{
    (void)argc;
    (void)argv;

    const char banner[] = "[example] main() via write(STDOUT_FILENO)\n";
    write(STDOUT_FILENO, banner, sizeof(banner) - 1u);

    /* Open and close the UART/console device registered via DEVICE_DEFINE. */
    int fd = open("/dev/tty0", O_RDWR);
    if (fd >= 0)
    {
        close(fd);
    }

    /* Inspect all entries discovered in the .apps ELF linker section. */
    const app_entry_t *entries[8];
    size_t count = app_list(entries, 8u);
    size_t launchable = app_list_launchable(entries, 8u);
    printf("[example] discovered %u app entry point(s)\n", (unsigned)count);
    printf("[example] launchable=%u (APP_ROLE_APP)\n", (unsigned)launchable);

    /* Send two messages to the daemon worker over the zero-heap IPC channel. */
    (void)msg_try_send(&example_chan, 0x4B4F0001u);
    (void)msg_try_send(&example_chan, 0x4B4F0002u);

    /* Spawn the command entry on demand and wait for its completion. */
    pthread_t cmd_tid = 0;
    char *cmd_argv[] = {"example-cmd", "status", NULL};
    if (app_spawn("example-cmd", 2, cmd_argv, &cmd_tid) == 0)
    {
        pthread_join(cmd_tid, NULL);
    }

    /* Broadcast an event to all handlers registered via APP_ON_EVENT(). */
    app_broadcast_event(1u, "hello-service");
    return 0;
}

/* --- Declarative Entry & Hook Registration ---
 * APP_DEFINE / ENTRY_DEFINE allocate each entry's static TCB (.bss.app_tcbs),
 * exact stack (.bss.app_stacks), and Flash descriptor (.apps) at compile time.
 *
 * APP_ROLE_APP marks user-launchable applications (shown in a launcher / icon
 * list via app_list_launchable()), while helper daemons (example-worker) and
 * on-demand CLI commands (example-cmd) omit APP_ROLE_APP so they stay hidden
 * from the launcher.
 */

APP_DEFINE("example", example_main, APP_ROLE_ONESHOT | APP_ROLE_SERVICE | APP_ROLE_APP, 8, DEFAULT_STACK_SIZE);
ENTRY_DEFINE(worker, "example-worker", example_worker, APP_ROLE_DAEMON, 10, DEFAULT_STACK_SIZE);
ENTRY_DEFINE(cmd, "example-cmd", example_cmd, APP_ROLE_COMMAND, 12, DEFAULT_STACK_SIZE);

/* Register only the hooks this app actually uses. */
APP_ON_INIT(example_on_init);
APP_ON_EXIT(example_on_exit);
APP_ON_EVENT(example_on_event);
APP_ON_SLEEP(example_on_sleep);
APP_ON_WAKE(example_on_wake);

#endif
