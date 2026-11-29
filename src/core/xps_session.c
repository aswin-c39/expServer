
#include "xps_session.h"

xps_session_t *xps_session_create(xps_core_t *core, xps_connection_t *client) {
    assert(core != NULL);
    assert(client != NULL);

    xps_session_t *session = calloc(1, sizeof(xps_session_t));

    if (session == NULL) {
        logger(LOG_ERROR, "xps_session_create()", "malloc() failed for 'session'");
        return NULL;
    }

    /* Initialize session fields */
    session->core = core;
    session->client = client;
    session->upstream = NULL;
    session->http_req = NULL;
    session->lookup = NULL;

    session->upstream_connected = false;
    session->upstream_error_res_set = false;
    session->upstream_write_bytes = 0;

    session->file = NULL;
    session->to_client_buff = NULL;
    session->from_client_buff = NULL;

    /* Create pipe endpoints */
    session->client_source = xps_pipe_source_create(session, client_source_handler, client_source_close_handler);
    session->client_sink = xps_pipe_sink_create(session, client_sink_handler, client_sink_close_handler);
    session->upstream_source = xps_pipe_source_create(session, upstream_source_handler, upstream_source_close_handler);
    session->upstream_sink = xps_pipe_sink_create(session, upstream_sink_handler, upstream_sink_close_handler);
    session->file_sink = xps_pipe_sink_create(session, file_sink_handler, file_sink_close_handler);

    if (!(session->client_source && session->client_sink &&
          session->upstream_source && session->upstream_sink &&
          session->file_sink)) {
        logger(LOG_ERROR, "xps_session_create()", "failed to create some sources/sinks");

        if (session->client_source)
            xps_pipe_source_destroy(session->client_source);
        if (session->client_sink)
            xps_pipe_sink_destroy(session->client_sink);
        if (session->upstream_source)
            xps_pipe_source_destroy(session->upstream_source);
        if (session->upstream_sink)
            xps_pipe_sink_destroy(session->upstream_sink);
        if (session->file_sink)
            xps_pipe_sink_destroy(session->file_sink);

        free(session);
        return NULL;
    }

    session->client_sink->ready = true;
    session->upstream_sink->ready = true;
    session->file_sink->ready = true;

    /* Add session to core */
    vec_push(&core->sessions, session);

    /* Attach client */
    if (xps_pipe_create(core, DEFAULT_PIPE_BUFF_THRESH, client->source, session->client_sink) == NULL ||
        xps_pipe_create(core, DEFAULT_PIPE_BUFF_THRESH, session->client_source, client->sink) == NULL) {

        logger(LOG_ERROR, "xps_session_create()", "failed to create client pipes");

        xps_session_destroy(session);
        return NULL;
    }

    logger(LOG_DEBUG, "xps_session_create()", "created session");

    return session;
}

void client_source_handler(void *ptr) {
    assert(ptr != NULL);

    xps_pipe_source_t *source = ptr;
    xps_session_t *session = source->ptr;

    if (xps_pipe_source_write(source, session->to_client_buff) != OK) {
        logger(LOG_ERROR, "client_source_handler()", "xps_pipe_source_write() failed");
        return;
    }

    set_to_client_buff(session, NULL);
    session_check_destroy(session);
}

void client_source_close_handler(void *ptr) {
    assert(ptr != NULL);

    xps_pipe_source_t *source = ptr;
    xps_session_t *session = source->ptr;

    session_check_destroy(session);
}

void client_sink_handler(void *ptr) {
    assert(ptr != NULL);

    xps_pipe_sink_t *sink = ptr;
    xps_session_t *session = sink->ptr;

    xps_buffer_t *buff = xps_pipe_sink_read(sink, sink->pipe->buff_list->len);

    if (buff == NULL) {
        logger(LOG_ERROR, "client_sink_handler()", "xps_pipe_sink_read() failed");
        return;
    }

    size_t len = buff->len;

    if (session->http_req == NULL) {
        int error;

        xps_http_req_t *http_req = xps_http_req_create(session->core, buff, &error);
        xps_buffer_destroy(buff);

        if (error == E_AGAIN) {
            return;
        }

        xps_pipe_sink_clear(sink, len);

        if (error != OK) {
            session_process_request(session);
            return;
        }

        session->http_req = http_req;

        xps_buffer_t *http_req_buff = xps_http_req_serialize(http_req);

        if (http_req_buff == NULL) {
            logger(LOG_ERROR, "client_sink_handler()", "xps_http_req_serialize() failed");
            return;
        }

        set_from_client_buff(session, http_req_buff);

        session_process_request(session);
    } else {
        set_from_client_buff(session, buff);
        xps_pipe_sink_clear(sink, len);
    }
}

void client_sink_close_handler(void *ptr) {
    assert(ptr != NULL);

    xps_pipe_sink_t *sink = ptr;
    xps_session_t *session = sink->ptr;

    assert(session != NULL);

    session_check_destroy(session);
}

void upstream_source_handler(void *ptr) {
    assert(ptr != NULL);

    xps_pipe_source_t *source = ptr;
    xps_session_t *session = source->ptr;

    assert(session != NULL);

    if (xps_pipe_source_write(source, session->from_client_buff) != OK) {
        logger(LOG_ERROR, "upstream_source_handler()", "xps_pipe_source_write() failed");
        return;
    }

    if (session->upstream_connected == false) {
        session->upstream_write_bytes += session->from_client_buff->len;

        if (session->upstream_write_bytes > session->upstream_source->pipe->buff_list->len)
            session->upstream_connected = true;
    }

    xps_buffer_destroy(session->from_client_buff);

    set_from_client_buff(session, NULL);
    session_check_destroy(session);
}

void upstream_source_close_handler(void *ptr) {
    assert(ptr != NULL);

    xps_pipe_source_t *source = ptr;
    xps_session_t *session = source->ptr;

    assert(session != NULL);

    if (!session->upstream_connected && !session->upstream_error_res_set) {
        upstream_error_res(session);
    }

    session_check_destroy(session);
}

void upstream_sink_handler(void *ptr) {
    assert(ptr != NULL);

    xps_pipe_sink_t *sink = ptr;
    xps_session_t *session = sink->ptr;

    assert(session != NULL);

    session->upstream_connected = true;

    xps_buffer_t *buff = xps_pipe_sink_read(sink, sink->pipe->buff_list->len);

    if (buff == NULL) {
        logger(LOG_ERROR, "upstream_sink_handler()", "xps_pipe_sink_read() failed");
        return;
    }

    set_to_client_buff(session, buff);
    xps_pipe_sink_clear(sink, buff->len);
}

void upstream_sink_close_handler(void *ptr) {
    assert(ptr != NULL);

    xps_pipe_sink_t *sink = ptr;
    xps_session_t *session = sink->ptr;

    assert(session != NULL);

    if (!session->upstream_connected && !session->upstream_error_res_set) {
        upstream_error_res(session);
    }

    session_check_destroy(session);
}

void upstream_error_res(xps_session_t *session) {
    assert(session != NULL);

    session->upstream_error_res_set = true;
}

void file_sink_handler(void *ptr) {
    assert(ptr != NULL);

    xps_pipe_sink_t *sink = ptr;
    xps_session_t *session = sink->ptr;

    assert(session != NULL);

    xps_buffer_t *buff = xps_pipe_sink_read(sink, session->file_sink->pipe->buff_list->len);

    if (buff == NULL) {
        logger(LOG_ERROR, "file_sink_handler()", "xps_pipe_sink_read() failed");
        return;
    }

    set_to_client_buff(session, buff);
    xps_pipe_sink_clear(sink, buff->len);
}

void file_sink_close_handler(void *ptr) {
    assert(ptr != NULL);

    xps_pipe_sink_t *sink = ptr;
    xps_session_t *session = sink->ptr;

    assert(session != NULL);

    session_check_destroy(session);
}

void set_to_client_buff(xps_session_t *session, xps_buffer_t *buff) {
    assert(session != NULL);

    session->to_client_buff = buff;

    if (buff == NULL) {
        session->client_source->ready = false;
        session->upstream_sink->ready = true;
        session->file_sink->ready = true;
    } else {
        session->client_source->ready = true;
        session->upstream_sink->ready = false;
        session->file_sink->ready = false;
    }
}

void set_from_client_buff(xps_session_t *session, xps_buffer_t *buff) {
    assert(session != NULL);

    session->from_client_buff = buff;

    if (buff == NULL) {
        session->client_sink->ready = true;
        session->upstream_source->ready = false;
    } else {
        session->client_sink->ready = false;
        session->upstream_source->ready = true;
    }
}

void session_check_destroy(xps_session_t *session) {
    assert(session != NULL);

    bool c2u_flow = session->upstream_source->active &&
                    (session->client_sink->active || session->from_client_buff);

    bool u2c_flow = session->client_source->active &&
                    (session->upstream_sink->active || session->to_client_buff);

    bool f2c_flow = session->file_sink->active &&
                    (session->client_source->active || session->to_client_buff);

    bool flowing = c2u_flow || u2c_flow || f2c_flow;

    if (!flowing)
        xps_session_destroy(session);
}

void xps_session_destroy(xps_session_t *session) {
    assert(session != NULL);

    /* Destroy pipe endpoints */
    if (session->client_source != NULL)
        xps_pipe_source_destroy(session->client_source);
    if (session->client_sink != NULL)
        xps_pipe_sink_destroy(session->client_sink);
    if (session->upstream_source != NULL)
        xps_pipe_source_destroy(session->upstream_source);
    if (session->upstream_sink != NULL)
        xps_pipe_sink_destroy(session->upstream_sink);
    if (session->file_sink != NULL)
        xps_pipe_sink_destroy(session->file_sink);

    /* Destroy HTTP request */
    if (session->http_req != NULL)
        xps_http_req_destroy(session->core, session->http_req);

    /* Destroy configuration lookup */
    if (session->lookup != NULL)
        xps_config_lookup_destroy(session->lookup, session->core);

    /* Destroy pending buffers */
    if (session->to_client_buff != NULL)
        xps_buffer_destroy(session->to_client_buff);
    if (session->from_client_buff != NULL)
        xps_buffer_destroy(session->from_client_buff);

    /* Remove session from core */
    for (int i = 0; i < session->core->sessions.length; i++) {
        if (session->core->sessions.data[i] == session) {
            session->core->sessions.data[i] = NULL;
            session->core->n_null_sessions++;
            break;
        }
    }

    free(session);

    logger(LOG_DEBUG, "xps_session_destroy()", "destroyed session");
}

/*
 * Creates and sends an HTTP response.
 * location can be NULL when the response does not require a Location header.
 */
static bool session_set_http_response(xps_session_t *session, u_int status_code,
                                      size_t content_length, const char *content_type,
                                      const char *location) {
    assert(session != NULL);

    xps_http_res_t *http_res = xps_http_res_create(session->core, status_code);

    if (http_res == NULL) {
        logger(LOG_ERROR, "session_set_http_response()", "xps_http_res_create() failed");
        return false;
    }

    char content_length_str[32];
    snprintf(content_length_str, sizeof(content_length_str), "%zu", content_length);

    if (xps_http_set_header(&http_res->headers, "Content-Length", content_length_str) != OK ||
        xps_http_set_header(&http_res->headers, "Content-Type",
                            content_type != NULL ? content_type : "application/octet-stream") != OK) {
        logger(LOG_ERROR, "session_set_http_response()", "failed to set HTTP response headers");
        xps_http_res_destroy(http_res);
        return false;
    }

    if (location != NULL) {
        if (xps_http_set_header(&http_res->headers, "Location", location) != OK) {
            logger(LOG_ERROR, "session_set_http_response()", "failed to set Location header");
            xps_http_res_destroy(http_res);
            return false;
        }
    }

    xps_buffer_t *response_buff = xps_http_res_serialize(http_res);

    if (response_buff == NULL) {
        logger(LOG_ERROR, "session_set_http_response()", "xps_http_res_serialize() failed");
        xps_http_res_destroy(http_res);
        return false;
    }

    set_to_client_buff(session, response_buff);
    xps_http_res_destroy(http_res);

    return true;
}

void session_process_request(xps_session_t *session) {
    assert(session != NULL);

    xps_http_req_t *http_req = session->http_req;

    /* Validate the HTTP request */
    if (http_req == NULL || http_req->pathname == NULL) {
        logger(LOG_ERROR, "session_process_request()", "invalid HTTP request");

        session_set_http_response(session, HTTP_BAD_REQUEST, 0, NULL, NULL);
        return;
    }

    /* Look up the matching server and route */
    int error = E_FAIL;

    xps_config_lookup_t *lookup = xps_config_lookup(session->core->config,
                                                    http_req, session->client, &error);

    if (lookup == NULL) {
        u_int status_code = (error == E_NOTFOUND) ? HTTP_NOT_FOUND : HTTP_INTERNAL_SERVER_ERROR;

        logger(LOG_ERROR, "session_process_request()", "configuration lookup failed");

        session_set_http_response(session, status_code, 0, NULL, NULL);
        return;
    }

    session->lookup = lookup;

    /* Handle file-serving routes */
    if (lookup->type == REQ_FILE_SERVE) {
        if (lookup->file_path == NULL) {
            logger(LOG_ERROR, "session_process_request()", "file path missing from lookup");

            session_set_http_response(session, HTTP_NOT_FOUND, 0, NULL, NULL);
            return;
        }

        logger(LOG_DEBUG, "session_process_request()", "file_path: %s", lookup->file_path);

        int file_error;

        xps_file_t *file = xps_file_create(session->core, lookup->file_path, &file_error);

        if (file == NULL) {
            u_int status_code;

            if (file_error == E_PERMISSION) {
                status_code = HTTP_FORBIDDEN;
            } else if (file_error == E_NOTFOUND) {
                status_code = HTTP_NOT_FOUND;
            } else {
                status_code = HTTP_INTERNAL_SERVER_ERROR;
            }

            session_set_http_response(session, status_code, 0, NULL, NULL);
            return;
        }

        session->file = file;

        /* Attach the file source to the session */
        if (xps_pipe_create(session->core, DEFAULT_PIPE_BUFF_THRESH,
                            file->source, session->file_sink) == NULL) {
            logger(LOG_ERROR, "session_process_request()", "xps_pipe_create() failed");

            xps_pipe_source_destroy(file->source);
            file->source = NULL;

            xps_file_destroy(file);
            session->file = NULL;

            session_set_http_response(session, HTTP_INTERNAL_SERVER_ERROR, 0, NULL, NULL);
            return;
        }

        const char *content_type = file->mime_type != NULL
                                       ? file->mime_type
                                       : "application/octet-stream";

        if (!session_set_http_response(session, HTTP_OK, file->size,
                                       content_type, NULL)) {
            logger(LOG_ERROR, "session_process_request()", "failed to create file response");
        }

        return;
    }

    /* Handle reverse-proxy routes */
    if (lookup->type == REQ_REVERSE_PROXY) {
        if (lookup->upstream == NULL) {
            logger(LOG_ERROR, "session_process_request()", "upstream address is missing");

            session_set_http_response(session, 502, 0, NULL, NULL);
            return;
        }

        char upstream_host[256] = {0};
        unsigned int upstream_port = 0;
        char extra;

        int parsed = sscanf(lookup->upstream, "%255[^:]:%u%c",
                            upstream_host, &upstream_port, &extra);

        if (parsed != 2 || upstream_host[0] == '\0' ||
            upstream_port == 0 || upstream_port > 65535) {
            logger(LOG_ERROR, "session_process_request()", "invalid upstream address");

            session_set_http_response(session, 502, 0, NULL, NULL);
            return;
        }

        /* Create the upstream connection */
        xps_connection_t *upstream = xps_upstream_create(session->core,
                                                        upstream_host,
                                                        upstream_port);

        if (upstream == NULL) {
            logger(LOG_ERROR, "session_process_request()", "xps_upstream_create() failed");

            session_set_http_response(session, 502, 0, NULL, NULL);
            return;
        }

        session->upstream = upstream;

        /* Attach the upstream connection to the session */
        if (xps_pipe_create(session->core, DEFAULT_PIPE_BUFF_THRESH,
                            upstream->source, session->upstream_sink) == NULL ||
            xps_pipe_create(session->core, DEFAULT_PIPE_BUFF_THRESH,
                            session->upstream_source, upstream->sink) == NULL) {
            logger(LOG_ERROR, "session_process_request()", "failed to create upstream pipes");

            session_set_http_response(session, 502, 0, NULL, NULL);
            return;
        }

        return;
    }

    /* Handle redirect routes */
    if (lookup->type == REQ_REDIRECT) {
        if (lookup->redirect_url == NULL) {
            logger(LOG_ERROR, "session_process_request()", "redirect URL is missing");

            session_set_http_response(session, HTTP_INTERNAL_SERVER_ERROR, 0, NULL, NULL);
            return;
        }

        xps_http_res_t *http_res = xps_http_res_create(session->core,
                                                      lookup->http_status_code);

        if (http_res == NULL) {
            logger(LOG_ERROR, "session_process_request()", "xps_http_res_create() failed");
            return;
        }

        if (xps_http_set_header(&http_res->headers, "Location",
                                lookup->redirect_url) != OK ||
            xps_http_set_header(&http_res->headers, "Content-Length", "0") != OK) {
            logger(LOG_ERROR, "session_process_request()", "failed to set redirect headers");
            xps_http_res_destroy(http_res);
            return;
        }

        xps_buffer_t *response_buff = xps_http_res_serialize(http_res);

        if (response_buff == NULL) {
            logger(LOG_ERROR, "session_process_request()", "xps_http_res_serialize() failed");
            xps_http_res_destroy(http_res);
            return;
        }

        set_to_client_buff(session, response_buff);
        xps_http_res_destroy(http_res);

        return;
    }

    logger(LOG_ERROR, "session_process_request()", "invalid lookup type");

    session_set_http_response(session, HTTP_INTERNAL_SERVER_ERROR, 0, NULL, NULL);
}
