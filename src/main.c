
#include "xps.h"

static xps_core_t *core = NULL;
static xps_config_t *config = NULL;

static void sigint_handler(int signum);
static xps_core_t *core_create_from_config(xps_config_t *config);

int main(int argc, char *argv[]) {
    if (argc != 2) {
        fprintf(stderr, "Usage: %s <config_file>\n", argv[0]);
        return EXIT_FAILURE;
    }

    signal(SIGINT, sigint_handler);

    config = xps_config_create(argv[1]);
    if (config == NULL) {
        logger(LOG_ERROR, "main()", "failed to create configuration");
        return EXIT_FAILURE;
    }

    core = core_create_from_config(config);
    if (core == NULL) {
        logger(LOG_ERROR, "main()", "failed to create core");

        xps_config_destroy(config);
        config = NULL;

        return EXIT_FAILURE;
    }

    xps_core_start(core);

    xps_core_destroy(core);
    core = NULL;

    xps_config_destroy(config);
    config = NULL;

    return EXIT_SUCCESS;
}

static xps_core_t *core_create_from_config(xps_config_t *config) {
    assert(config != NULL);

    xps_core_t *core = xps_core_create(config);
    if (core == NULL) {
        return NULL;
    }

    for (int i = 0; i < config->_all_listeners.length; i++) {
        xps_config_listener_t *config_listener = config->_all_listeners.data[i];

        xps_listener_t *listener = xps_listener_create(config_listener->host, config_listener->port);
        if (listener == NULL) {
            logger(LOG_ERROR, "core_create_from_config()", "failed to create listener");
            xps_core_destroy(core);
            return NULL;
        }

        int dup_fd = dup(listener->sock_fd);
        if (dup_fd < 0) {
            logger(LOG_ERROR, "core_create_from_config()", "failed to duplicate listener socket");
            xps_listener_destroy(listener);
            xps_core_destroy(core);
            return NULL;
        }

        xps_listener_t *core_listener = malloc(sizeof(xps_listener_t));
        if (core_listener == NULL) {
            logger(LOG_ERROR, "core_create_from_config()", "failed to allocate core listener");

            close(dup_fd);
            xps_listener_destroy(listener);
            xps_core_destroy(core);
            return NULL;
        }

        *core_listener = *listener;
        core_listener->sock_fd = dup_fd;
        core_listener->core = core;

        if (xps_loop_attach(core->loop, core_listener->sock_fd, EPOLLIN | EPOLLET,
                            core_listener, listener_connection_handler, NULL, NULL) == E_FAIL) {
            logger(LOG_ERROR, "core_create_from_config()", "failed to attach listener to event loop");

            core_listener->core = NULL;
            xps_listener_destroy(core_listener);
            xps_listener_destroy(listener);
            xps_core_destroy(core);
            return NULL;
        }

        vec_push(&core->listeners, core_listener);

        logger(LOG_DEBUG, "core_create_from_config()", "attached listener on port %u",
               core_listener->port);

        xps_listener_destroy(listener);
    }

    return core;
}

static void sigint_handler(int signum) {
    (void)signum;

    logger(LOG_WARNING, "sigint_handler()", "SIGINT received");

    if (core != NULL) {
        xps_core_destroy(core);
        core = NULL;
    }

    if (config != NULL) {
        xps_config_destroy(config);
        config = NULL;
    }

    exit(EXIT_SUCCESS);
}