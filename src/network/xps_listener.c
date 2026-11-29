
#include "xps_listener.h"

void listener_connection_handler(void *ptr);

xps_listener_t *xps_listener_create(const char *host, u_int port) {
    assert(host != NULL);
    assert(is_valid_port(port));

    /* Create socket */
    int sock_fd = socket(AF_INET, SOCK_STREAM | SOCK_NONBLOCK, 0);

    if (sock_fd < 0) {
        logger(LOG_ERROR, "xps_listener_create()", "socket() failed");
        perror("Error message");
        return NULL;
    }

    /* Make address reusable */
    const int enable = 1;

    if (setsockopt(sock_fd, SOL_SOCKET, SO_REUSEADDR, &enable, sizeof(int)) < 0) {
        logger(LOG_ERROR, "xps_listener_create()", "setsockopt() failed");
        perror("Error message");
        close(sock_fd);
        return NULL;
    }

    /* Resolve listener address */
    struct addrinfo *addr_info = xps_getaddrinfo(host, port);

    if (addr_info == NULL) {
        logger(LOG_ERROR, "xps_listener_create()", "xps_getaddrinfo() failed");
        close(sock_fd);
        return NULL;
    }

    /* Bind socket */
    if (bind(sock_fd, addr_info->ai_addr, addr_info->ai_addrlen) < 0) {
        logger(LOG_ERROR, "xps_listener_create()", "failed to bind() to %s:%u", host, port);
        perror("Error message");

        freeaddrinfo(addr_info);
        close(sock_fd);
        return NULL;
    }

    freeaddrinfo(addr_info);

    /* Start listening */
    if (listen(sock_fd, DEFAULT_BACKLOG) < 0) {
        logger(LOG_ERROR, "xps_listener_create()", "listen() failed");
        perror("Error message");
        close(sock_fd);
        return NULL;
    }

    /* Allocate listener */
    xps_listener_t *listener = malloc(sizeof(xps_listener_t));

    if (listener == NULL) {
        logger(LOG_ERROR, "xps_listener_create()", "malloc() failed for 'listener'");
        close(sock_fd);
        return NULL;
    }

    /* Initialize listener */
    listener->core = NULL;
    listener->host = host;
    listener->port = port;
    listener->sock_fd = sock_fd;

    logger(LOG_DEBUG, "xps_listener_create()", "created listener on port %u", port);

    return listener;
}

void xps_listener_destroy(xps_listener_t *listener) {
    assert(listener != NULL);

    /* Detach listener from event loop and remove it from core */
    if (listener->core != NULL) {
        xps_loop_detach(listener->core->loop, listener->sock_fd);

        for (int i = 0; i < listener->core->listeners.length; i++) {
            if (listener->core->listeners.data[i] == listener) {
                listener->core->listeners.data[i] = NULL;
                listener->core->n_null_listeners++;
                break;
            }
        }
    }

    /* Close socket */
    close(listener->sock_fd);

    logger(LOG_DEBUG, "xps_listener_destroy()", "destroyed listener on port %u", listener->port);

    free(listener);
}

void listener_connection_handler(void *ptr) {
    assert(ptr != NULL);

    xps_listener_t *listener = ptr;
    struct sockaddr conn_addr;

    /* Accept incoming connections */
    while (1) {
        socklen_t conn_addr_len = sizeof(conn_addr);

        int conn_sock_fd = accept(listener->sock_fd,
                                  (struct sockaddr *)&conn_addr,
                                  &conn_addr_len);

        if (conn_sock_fd < 0) {
            if (errno == EAGAIN || errno == EWOULDBLOCK)
                break;

            logger(LOG_ERROR, "listener_connection_handler()", "accept() failed");
            perror("Error message");
            break;
        }

        /* Make accepted socket non-blocking */
        if (make_socket_non_blocking(conn_sock_fd) == E_FAIL) {
            logger(LOG_ERROR, "listener_connection_handler()", "failed to make socket nonblocking");
            close(conn_sock_fd);
            continue;
        }

        /* Create client connection */
        xps_connection_t *client = xps_connection_create(listener->core, conn_sock_fd);

        if (client == NULL) {
            logger(LOG_ERROR, "listener_connection_handler()", "xps_connection_create() failed");
            close(conn_sock_fd);
            continue;
        }

        client->listener = listener;

        /* Create session */
        xps_session_t *session = xps_session_create(listener->core, client);

        if (session == NULL) {
            logger(LOG_ERROR, "listener_connection_handler()", "xps_session_create() failed");
            xps_connection_destroy(client);
            continue;
        }

        logger(LOG_INFO, "listener_connection_handler()", "new connection");
    }
}
