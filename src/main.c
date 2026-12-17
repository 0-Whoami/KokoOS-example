/**
 * @file apps/example/src/main.c
 * @brief Example KokoOS application using native public `include/` APIs.
 */

#if defined(EXAMPLE_BENCHMARK)

#include "../benchmark/benchmark.h"
#include <os/app.h>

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

#include <os/app.h>
#include <os/io.h>
#include <os/ipc.h>
#include <os/task.h>
#include <stdio.h>

MSG_CHANNEL_DEFINE(example_chan_t, uint32_t, 4);
static example_chan_t example_chan = MSG_CHANNEL_INIT;

static int example_on_init(void)
{
    printf("[example] on_init hook\n");
    return 0;
}

static void example_on_exit(void)
{
    printf("[example] on_exit hook\n");
}

static int example_on_event(uint32_t event, void *data)
{
    printf("[example] service event=%u data=%s\n",
           (unsigned)event, data ? (const char *)data : "(null)");
    return 0;
}

static void example_on_sleep(void)
{
    printf("[example] on_sleep hook\n");
}

static void example_on_wake(void)
{
    printf("[example] on_wake hook\n");
}

static int example_cmd(int argc, char **argv)
{
    printf("[example-cmd] invoked argc=%d arg0=%s\n",
           argc, (argc > 0 && argv[0]) ? argv[0] : "(none)");
    return 0;
}

static int example_worker(int argc, char **argv)
{
    (void)argc;
    (void)argv;
    printf("[example-worker] daemon tick\n");
    (void)task_sleep_ms(5u);

    uint32_t flags = event_flags_try_take_any(&example_chan.events, MSG_EVENT_DATA);
    uint32_t msg   = 0u;
    unsigned count = 0u;
    while (msg_try_recv(&example_chan, &msg) == 0) {
        count++;
        printf("[example-worker] recv[%u]=0x%08x flags=0x%x\n",
               count, (unsigned)msg, (unsigned)flags);
    }

    printf("[example-worker] done\n");
    return 0;
}

static int example_main(int argc, char **argv)
{
    (void)argc;
    (void)argv;

    const char banner[] = "[example] main() via io_write(IO_STDOUT)\n";
    (void)io_write(IO_STDOUT, banner, sizeof(banner) - 1u);

    int fd = io_open("/dev/tty0", IO_RDWR);
    if (fd >= 0) {
        (void)io_close(fd);
    }

    const app_entry_t *entries[8];
    size_t count      = app_list(entries, 8u);
    size_t launchable = app_list_launchable(entries, 8u);
    printf("[example] discovered %u app entry point(s)\n", (unsigned)count);
    printf("[example] launchable=%u (APP_ROLE_APP)\n", (unsigned)launchable);

    (void)msg_try_send(&example_chan, 0x4B4F0001u);
    (void)msg_try_send(&example_chan, 0x4B4F0002u);

    task_id_t cmd_tid    = 0u;
    char     *cmd_argv[] = { "example-cmd", "status", NULL };
    if (app_spawn("example-cmd", 2, cmd_argv, &cmd_tid) == EOK) {
        (void)task_join(cmd_tid, NULL);
    }

    (void)app_broadcast_event(1u, "hello-service");
    return 0;
}

APP_DEFINE("example", example_main, APP_ROLE_ONESHOT | APP_ROLE_SERVICE | APP_ROLE_APP, 8, DEFAULT_STACK_SIZE);
ENTRY_DEFINE(worker, "example-worker", example_worker, APP_ROLE_DAEMON, 10, DEFAULT_STACK_SIZE);
ENTRY_DEFINE(cmd, "example-cmd", example_cmd, APP_ROLE_COMMAND, 12, DEFAULT_STACK_SIZE);

APP_ON_INIT(example_on_init);
APP_ON_EXIT(example_on_exit);
APP_ON_EVENT(example_on_event);
APP_ON_SLEEP(example_on_sleep);
APP_ON_WAKE(example_on_wake);

#endif
