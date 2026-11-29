
#include "../xps.h"

static int parse_server(JSON_Object *server_object, xps_config_server_t *server);
static int parse_listener(JSON_Object *listener_object, xps_config_listener_t *listener);
static int parse_route(JSON_Object *route_object, xps_config_route_t *route);
static int parse_all_listener(xps_config_t *config);

xps_config_t *xps_config_create(const char *config_path) {
    assert(config_path != NULL);

    /*
     * Allocate memory for the configuration.
     */
    xps_config_t *config = malloc(sizeof(xps_config_t));

    if (config == NULL) {
        logger(LOG_ERROR, "xps_config_create()", "malloc() failed for 'config'");
        return NULL;
    }

    /*
     * Initialize the configuration structure.
     */
    config->config_path = NULL;
    config->server_name = NULL;
    config->_config_json = NULL;

    vec_init(&config->servers);
    vec_init(&config->_all_listeners);

    /*
     * Store the configuration file path.
     */
    config->config_path = str_create(config_path);

    if (config->config_path == NULL) {
        logger(LOG_ERROR, "xps_config_create()", "str_create() failed for 'config_path'");
        goto failed;
    }

    /*
     * Parse the JSON configuration file.
     */
    config->_config_json = json_parse_file(config_path);

    if (config->_config_json == NULL) {
        logger(LOG_ERROR, "xps_config_create()", "json_parse_file() failed");
        goto failed;
    }

    /*
     * Get the root JSON object.
     */
    JSON_Object *root_object = json_value_get_object(config->_config_json);

    if (root_object == NULL) {
        logger(LOG_ERROR, "xps_config_create()", "invalid JSON root object");
        goto failed;
    }

    /*
     * Extract the server name.
     */
    config->server_name = json_object_get_string(root_object, "server_name");

    if (config->server_name == NULL) {
        logger(LOG_ERROR, "xps_config_create()", "missing or invalid 'server_name'");
        goto failed;
    }

    /*
     * Extract the servers array.
     */
    JSON_Array *servers = json_object_get_array(root_object, "servers");

    if (servers == NULL) {
        logger(LOG_ERROR, "xps_config_create()", "missing or invalid 'servers' array");
        goto failed;
    }

    /*
     * Iterate through the servers array.
     */
    size_t server_count = json_array_get_count(servers);

    for (size_t i = 0; i < server_count; i++) {
        JSON_Object *server_object = json_array_get_object(servers, i);

        if (server_object == NULL) {
            logger(LOG_ERROR, "xps_config_create()", "invalid server object in JSON array");
            goto failed;
        }

        xps_config_server_t *server = malloc(sizeof(xps_config_server_t));

        if (server == NULL) {
            logger(LOG_ERROR, "xps_config_create()", "malloc() failed for 'server'");
            goto failed;
        }

        /*
         * Initialize the server's vectors.
         */
        vec_init(&server->listeners);
        vec_init(&server->hostnames);
        vec_init(&server->routes);

        /*
         * Push the server before parsing it.
         * This ensures config_destroy() can clean it up if parsing fails.
         */
        vec_push(&config->servers, server);

        /*
         * Parse the server configuration.
         */
        if (parse_server(server_object, server) != OK) {
            logger(LOG_ERROR, "xps_config_create()", "parse_server() failed");
            goto failed;
        }
    }

    /*
     * Initialize and populate the consolidated listener list.
     */
    if (parse_all_listener(config) != OK) {
        logger(LOG_ERROR, "xps_config_create()", "parse_all_listener() failed");
        goto failed;
    }

    return config;

failed:
    xps_config_destroy(config);
    return NULL;
}


static int parse_server(JSON_Object *server_object, xps_config_server_t *server) {
    assert(server_object != NULL);
    assert(server != NULL);

    /*
     * Extract the listeners array.
     */
    JSON_Array *listeners = json_object_get_array(server_object, "listeners");

    if (listeners == NULL) {
        logger(LOG_ERROR, "parse_server()", "missing or invalid 'listeners' array");
        return E_FAIL;
    }

    /*
     * Parse each listener.
     */
    for (size_t i = 0; i < json_array_get_count(listeners); i++) {
        JSON_Object *listener_object = json_array_get_object(listeners, i);

        if (listener_object == NULL) {
            logger(LOG_ERROR, "parse_server()", "invalid listener object");
            return E_FAIL;
        }

        xps_config_listener_t *listener = malloc(sizeof(xps_config_listener_t));

        if (listener == NULL) {
            logger(LOG_ERROR, "parse_server()", "malloc() failed for 'listener'");
            return E_FAIL;
        }

        listener->host = NULL;
        listener->port = 0;
        vec_init(&listener->hostnames);

        vec_push(&server->listeners, listener);

        if (parse_listener(listener_object, listener) != OK) {
            logger(LOG_ERROR, "parse_server()", "parse_listener() failed");
            return E_FAIL;
        }
    }

    /*
     * Extract the hostnames array (optional).
     */
    JSON_Array *hostnames = json_object_get_array(server_object, "hostnames");

    if (hostnames != NULL) {
        for (size_t i = 0; i < json_array_get_count(hostnames); i++) {
            const char *hostname = json_array_get_string(hostnames, i);

            if (hostname == NULL) {
                logger(LOG_ERROR, "parse_server()", "invalid hostname");
                return E_FAIL;
            }

            vec_push(&server->hostnames, (void *)hostname);
        }
    }

    /*
     * Extract the routes array.
     */
    JSON_Array *routes = json_object_get_array(server_object, "routes");

    if (routes == NULL) {
        logger(LOG_ERROR, "parse_server()", "missing or invalid 'routes' array");
        return E_FAIL;
    }

    /*
     * Parse each route.
     */
    for (size_t i = 0; i < json_array_get_count(routes); i++) {
        JSON_Object *route_object = json_array_get_object(routes, i);

        if (route_object == NULL) {
            logger(LOG_ERROR, "parse_server()", "invalid route object");
            return E_FAIL;
        }

        xps_config_route_t *route = malloc(sizeof(xps_config_route_t));

        if (route == NULL) {
            logger(LOG_ERROR, "parse_server()", "malloc() failed for 'route'");
            return E_FAIL;
        }

        route->req_path = NULL;
        route->type = NULL;
        route->dir_path = NULL;
        route->http_status_code = 0;
        route->redirect_url = NULL;

        vec_init(&route->index);
        vec_init(&route->upstreams);

        vec_push(&server->routes, route);

        if (parse_route(route_object, route) != OK) {
            logger(LOG_ERROR, "parse_server()", "parse_route() failed");
            return E_FAIL;
        }
    }

    return OK;
}


static int parse_listener(JSON_Object *listener_object, xps_config_listener_t *listener) {
    assert(listener_object != NULL);
    assert(listener != NULL);

    /*
     * Extract the host.
     */
    const char *host = json_object_get_string(listener_object, "host");

    if (host == NULL || host[0] == '\0') {
        logger(LOG_ERROR, "parse_listener()", "missing or invalid 'host'");
        return E_FAIL;
    }

    /*
     * Extract the port.
     */
    double port = json_object_get_number(listener_object, "port");

    if (port < 1 || port > 65535 || port != (u_int)port) {
        logger(LOG_ERROR, "parse_listener()", "missing or invalid 'port'");
        return E_FAIL;
    }

    /*
     * Extract the hostnames array (optional).
     */
    JSON_Array *hostnames = json_object_get_array(listener_object, "hostnames");

    if (hostnames != NULL) {
        for (size_t i = 0; i < json_array_get_count(hostnames); i++) {
            const char *hostname = json_array_get_string(hostnames, i);

            if (hostname == NULL) {
                logger(LOG_ERROR, "parse_listener()", "invalid hostname");
                return E_FAIL;
            }

            vec_push(&listener->hostnames, (void *)hostname);
        }
    }

    /*
     * Populate the listener structure.
     */
    listener->host = host;
    listener->port = (u_int)port;

    return OK;
}


static int parse_route(JSON_Object *route_object, xps_config_route_t *route) {
    assert(route_object != NULL);
    assert(route != NULL);

    /*
     * Extract the request path.
     */
    const char *req_path = json_object_get_string(route_object, "req_path");

    if (req_path == NULL || req_path[0] != '/') {
        logger(LOG_ERROR, "parse_route()", "missing or invalid 'req_path'");
        return E_FAIL;
    }

    route->req_path = req_path;

    /*
     * Extract the route type.
     */
    const char *type = json_object_get_string(route_object, "type");

    if (type == NULL) {
        logger(LOG_ERROR, "parse_route()", "missing or invalid 'type'");
        return E_FAIL;
    }

    route->type = type;

    /*
     * Parse file_serve routes.
     */
    if (strcmp(type, "file_serve") == 0) {
        const char *dir_path = json_object_get_string(route_object, "dir_path");

        if (dir_path == NULL || dir_path[0] == '\0') {
            logger(LOG_ERROR, "parse_route()", "missing or invalid 'dir_path'");
            return E_FAIL;
        }

        route->dir_path = dir_path;

        JSON_Array *index = json_object_get_array(route_object, "index");

        if (index != NULL) {
            for (size_t i = 0; i < json_array_get_count(index); i++) {
                const char *index_file = json_array_get_string(index, i);

                if (index_file == NULL || index_file[0] == '\0') {
                    logger(LOG_ERROR, "parse_route()", "invalid index file");
                    return E_FAIL;
                }

                vec_push(&route->index, (void *)index_file);
            }
        }
    }

    /*
     * Parse reverse_proxy routes.
     */
    else if (strcmp(type, "reverse_proxy") == 0) {
        JSON_Array *upstreams = json_object_get_array(route_object, "upstreams");

        if (upstreams == NULL || json_array_get_count(upstreams) == 0) {
            logger(LOG_ERROR, "parse_route()", "missing or invalid 'upstreams' array");
            return E_FAIL;
        }

        for (size_t i = 0; i < json_array_get_count(upstreams); i++) {
            const char *upstream = json_array_get_string(upstreams, i);

            if (upstream == NULL || upstream[0] == '\0') {
                logger(LOG_ERROR, "parse_route()", "invalid upstream");
                return E_FAIL;
            }

            vec_push(&route->upstreams, (void *)upstream);
        }
    }

    /*
     * Parse redirect routes.
     */
    else if (strcmp(type, "redirect") == 0) {
        double status_code = json_object_get_number(route_object, "http_status_code");

        if (status_code < 100 || status_code > 599 || status_code != (u_int)status_code) {
            logger(LOG_ERROR, "parse_route()", "missing or invalid 'http_status_code'");
            return E_FAIL;
        }

        const char *redirect_url = json_object_get_string(route_object, "redirect_url");

        if (redirect_url == NULL || redirect_url[0] == '\0') {
            logger(LOG_ERROR, "parse_route()", "missing or invalid 'redirect_url'");
            return E_FAIL;
        }

        route->http_status_code = (u_int)status_code;
        route->redirect_url = redirect_url;
    }

    else {
        logger(LOG_ERROR, "parse_route()", "unsupported route type");
        return E_FAIL;
    }

    return OK;
}


static int parse_all_listener(xps_config_t *config) {
    assert(config != NULL);

    for (size_t i = 0; i < config->servers.length; i++) {
        xps_config_server_t *server = config->servers.data[i];

        if (server == NULL) {
            logger(LOG_ERROR, "parse_all_listener()", "invalid server");
            return E_FAIL;
        }

        for (size_t j = 0; j < server->listeners.length; j++) {
            xps_config_listener_t *listener = server->listeners.data[j];

            if (listener == NULL || listener->host == NULL) {
                logger(LOG_ERROR, "parse_all_listener()", "invalid listener");
                return E_FAIL;
            }

            bool duplicate = false;

            for (size_t k = 0; k < config->_all_listeners.length; k++) {
                xps_config_listener_t *existing_listener = config->_all_listeners.data[k];

                if (existing_listener == NULL || existing_listener->host == NULL) {
                    logger(LOG_ERROR, "parse_all_listener()", "invalid existing listener");
                    return E_FAIL;
                }

                if (strcmp(listener->host, existing_listener->host) == 0 &&
                    listener->port == existing_listener->port) {
                    duplicate = true;
                    break;
                }
            }

            if (!duplicate) {
                vec_push(&config->_all_listeners, listener);
            }
        }
    }

    return OK;
}


void xps_config_destroy(xps_config_t *config) {
    assert(config != NULL);

    /*
     * Free all server configurations.
     */
    for (size_t i = 0; i < config->servers.length; i++) {
        xps_config_server_t *server = config->servers.data[i];

        if (server == NULL)
            continue;

        /*
         * Free listeners.
         */
        for (size_t j = 0; j < server->listeners.length; j++) {
            xps_config_listener_t *listener = server->listeners.data[j];

            vec_deinit(&listener->hostnames);
            free(listener);
        }

        vec_deinit(&server->listeners);

        /*
         * Free the hostnames vector.
         * The strings are owned by Parson.
         */
        vec_deinit(&server->hostnames);

        /*
         * Free routes.
         */
        for (size_t j = 0; j < server->routes.length; j++) {
            xps_config_route_t *route = server->routes.data[j];

            if (route == NULL)
                continue;

            vec_deinit(&route->index);
            vec_deinit(&route->upstreams);

            free(route);
        }

        vec_deinit(&server->routes);

        free(server);
    }

    vec_deinit(&config->servers);

    /*
     * Free the consolidated listener vector.
     * Its listener pointers are owned by individual servers.
     */
    vec_deinit(&config->_all_listeners);

    /*
     * Free the configuration file path.
     */
    free((void *)config->config_path);

    /*
     * Free the parsed JSON document.
     * This also releases server_name and other JSON strings.
     */
    if (config->_config_json != NULL) {
        json_value_free(config->_config_json);
    }

    free(config);
}


xps_config_lookup_t *xps_config_lookup(xps_config_t *config, xps_http_req_t *http_req,
                                       xps_connection_t *client, int *error) {
    assert(config != NULL);
    assert(http_req != NULL);
    assert(client != NULL);
    assert(client->listener != NULL);
    assert(error != NULL);

    *error = E_FAIL;

    const char *host = http_req->host;
    const char *pathname = http_req->pathname;

    if (pathname == NULL || pathname[0] == '\0') {
        logger(LOG_ERROR, "xps_config_lookup()", "invalid request pathname");
        return NULL;
    }

    /* Find matching server block */
    int target_server_index = -1;

    for (size_t i = 0; i < config->servers.length; i++) {
        xps_config_server_t *current_server = config->servers.data[i];
        bool has_matching_listener = false;

        for (size_t j = 0; j < current_server->listeners.length; j++) {
            xps_config_listener_t *config_listener = current_server->listeners.data[j];

            if (strcmp(client->listener->host, config_listener->host) == 0 &&
                client->listener->port == config_listener->port) {
                has_matching_listener = true;
                break;
            }
        }

        if (!has_matching_listener)
            continue;

        bool has_matching_hostname = false;

        if (current_server->hostnames.length == 0) {
            has_matching_hostname = true;
        } else if (host != NULL) {
            for (size_t j = 0; j < current_server->hostnames.length; j++) {
                const char *hostname = current_server->hostnames.data[j];

                if (strcmp(host, hostname) == 0) {
                    has_matching_hostname = true;
                    break;
                }
            }
        }

        if (has_matching_hostname) {
            target_server_index = i;
            break;
        }
    }

    if (target_server_index == -1) {
        logger(LOG_ERROR, "xps_config_lookup()", "no matching server found");
        return NULL;
    }

    xps_config_server_t *server = config->servers.data[target_server_index];

    /* Find matching route using longest-prefix matching */
    xps_config_route_t *route = NULL;
    size_t best_match_len = 0;

    for (size_t i = 0; i < server->routes.length; i++) {
        xps_config_route_t *current_route = server->routes.data[i];

        size_t route_path_len = strlen(current_route->req_path);

        if (str_starts_with(pathname, current_route->req_path)) {
            if (route == NULL || route_path_len > best_match_len) {
                best_match_len = route_path_len;
                route = current_route;
            }
        }
    }

    if (route == NULL) {
        *error = E_NOTFOUND;
        logger(LOG_ERROR, "xps_config_lookup()", "no matching route found");
        return NULL;
    }

    /* Allocate and initialize lookup result */
    xps_config_lookup_t *lookup = calloc(1, sizeof(xps_config_lookup_t));

    if (lookup == NULL) {
        logger(LOG_ERROR, "xps_config_lookup()", "failed to allocate lookup");
        return NULL;
    }

    /* Resolve request type */
    if (strcmp(route->type, "file_serve") == 0) {
        lookup->type = REQ_FILE_SERVE;

    } else if (strcmp(route->type, "reverse_proxy") == 0) {
        lookup->type = REQ_REVERSE_PROXY;

    } else if (strcmp(route->type, "redirect") == 0) {
        lookup->type = REQ_REDIRECT;

    } else {
        lookup->type = REQ_INVALID;
        logger(LOG_ERROR, "xps_config_lookup()", "invalid route type");
        free(lookup);
        return NULL;
    }

    /* Handle file serving */
    if (lookup->type == REQ_FILE_SERVE) {
        char *resource_path = path_join(route->dir_path, pathname);

        if (resource_path == NULL) {
            logger(LOG_ERROR, "xps_config_lookup()", "failed to create resource path");
            free(lookup);
            return NULL;
        }

        if (!is_abs_path(resource_path)) {
            char *absolute_path = realpath(resource_path, NULL);

            free(resource_path);
            resource_path = absolute_path;

            if (resource_path == NULL) {
                *error = E_NOTFOUND;
                free(lookup);
                return NULL;
            }
        }

        if (is_file(resource_path)) {
            lookup->file_path = resource_path;

        } else if (is_dir(resource_path)) {
            bool index_file_found = false;

            for (size_t i = 0; i < route->index.length; i++) {
                const char *index_name = route->index.data[i];

                char *index_file = path_join(resource_path, index_name);

                if (index_file == NULL)
                    continue;

                if (is_file(index_file)) {
                    lookup->file_path = index_file;
                    index_file_found = true;
                    break;
                }

                free(index_file);
            }

            if (!index_file_found) {
                free(resource_path);
                *error = E_NOTFOUND;
                free(lookup);
                return NULL;
            }

            free(resource_path);

        } else {
            free(resource_path);
            *error = E_NOTFOUND;
            free(lookup);
            return NULL;
        }

        *error = OK;
        return lookup;
    }

    /* Handle reverse proxy */
    if (lookup->type == REQ_REVERSE_PROXY) {
        if (route->upstreams.length == 0) {
            logger(LOG_ERROR, "xps_config_lookup()", "no upstream configured");
            free(lookup);
            return NULL;
        }

        lookup->upstream = route->upstreams.data[0];

        *error = OK;
        return lookup;
    }

    /* Handle redirect */
    if (lookup->type == REQ_REDIRECT) {
        lookup->http_status_code = route->http_status_code;
        lookup->redirect_url = route->redirect_url;

        *error = OK;
        return lookup;
    }

    logger(LOG_ERROR, "xps_config_lookup()", "unsupported request type");
    free(lookup);
    return NULL;
}


void xps_config_lookup_destroy(xps_config_lookup_t *config_lookup, xps_core_t *core) {
    if (config_lookup == NULL)
        return;

    free(config_lookup->file_path);
    free(config_lookup->dir_path);

    vec_deinit(&config_lookup->ip_whitelist);
    vec_deinit(&config_lookup->ip_blacklist);

    free(config_lookup);
}