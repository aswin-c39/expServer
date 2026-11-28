
#include "../xps.h"
#include <time.h>

xps_http_res_t *xps_http_res_create(xps_core_t *core, u_int code) {
    (void)core;

    // Allocate memory for HTTP response
    xps_http_res_t *http_res = malloc(sizeof(xps_http_res_t));

    if (http_res == NULL) {
        logger(LOG_ERROR, "xps_http_res_create()", "malloc() failed for 'http_res'");
        return NULL;
    }

    logger(LOG_INFO, "xps_http_res_create()", "allocated memory for HTTP response");

    // Initialize response line based on status code
    const char *status_text = NULL;

    switch (code) {
        case HTTP_OK: status_text = "OK"; break;
        case HTTP_CREATED: status_text = "Created"; break;

        case HTTP_MOVED_PERMANENTLY: status_text = "Moved Permanently"; break;
        case HTTP_MOVED_TEMPORARILY: status_text = "Found"; break;
        case HTTP_NOT_MODIFIED: status_text = "Not Modified"; break;
        case HTTP_TEMPORARY_REDIRECT: status_text = "Temporary Redirect"; break;
        case HTTP_PERMANENT_REDIRECT: status_text = "Permanent Redirect"; break;

        case HTTP_BAD_REQUEST: status_text = "Bad Request"; break;
        case HTTP_UNAUTHORIZED: status_text = "Unauthorized"; break;
        case HTTP_FORBIDDEN: status_text = "Forbidden"; break;
        case HTTP_NOT_FOUND: status_text = "Not Found"; break;
        case HTTP_REQUEST_TIME_OUT: status_text = "Request Timeout"; break;
        case HTTP_TOO_MANY_REQUESTS: status_text = "Too Many Requests"; break;

        case HTTP_INTERNAL_SERVER_ERROR: status_text = "Internal Server Error"; break;
        case HTTP_NOT_IMPLEMENTED: status_text = "Not Implemented"; break;
        case HTTP_BAD_GATEWAY: status_text = "Bad Gateway"; break;
        case HTTP_SERVICE_UNAVAILABLE: status_text = "Service Unavailable"; break;
        case HTTP_GATEWAY_TIMEOUT: status_text = "Gateway Timeout"; break;
        case HTTP_HTTP_VERSION_NOT_SUPPORTED: status_text = "HTTP Version Not Supported"; break;

        default:
            logger(LOG_ERROR, "xps_http_res_create()", "invalid HTTP status code");
            free(http_res);
            return NULL;
    }

    snprintf(http_res->response_line, sizeof(http_res->response_line), "HTTP/1.1 %u %s", code, status_text);

    logger(LOG_INFO, "xps_http_res_create()", "initialized HTTP response line");

    // Initialize headers and body
    vec_init(&(http_res->headers));
    http_res->body = NULL;

    logger(LOG_INFO, "xps_http_res_create()", "initialized headers and body");

    // Generate current date and time
    time_t current_time = time(NULL);
    struct tm time_info;
    char time_buf[40];

    if (current_time == (time_t)-1) {
        logger(LOG_ERROR, "xps_http_res_create()", "time() failed");
        xps_http_res_destroy(http_res);
        return NULL;
    }

    if (gmtime_r(&current_time, &time_info) == NULL) {
        logger(LOG_ERROR, "xps_http_res_create()", "gmtime_r() failed");
        xps_http_res_destroy(http_res);
        return NULL;
    }

    if (strftime(time_buf, sizeof(time_buf),
                 "%a, %d %b %Y %H:%M:%S GMT", &time_info) == 0) {
        logger(LOG_ERROR, "xps_http_res_create()", "strftime() failed");
        xps_http_res_destroy(http_res);
        return NULL;
    }

    logger(LOG_INFO, "xps_http_res_create()", "generated HTTP Date header");

    // Set default headers
    if (xps_http_set_header(&(http_res->headers), "Date", time_buf) != OK) {
        logger(LOG_ERROR, "xps_http_res_create()", "failed to set Date header");
        xps_http_res_destroy(http_res);
        return NULL;
    }

    if (xps_http_set_header(&(http_res->headers), "Server", SERVER_NAME) != OK) {
        logger(LOG_ERROR, "xps_http_res_create()", "failed to set Server header");
        xps_http_res_destroy(http_res);
        return NULL;
    }

    if (xps_http_set_header(&(http_res->headers), "Access-Control-Allow-Origin", "*") != OK) {
        logger(LOG_ERROR, "xps_http_res_create()", "failed to set Access-Control-Allow-Origin header");
        xps_http_res_destroy(http_res);
        return NULL;
    }

    logger(LOG_INFO, "xps_http_res_create()", "successfully initialized default HTTP headers");
    logger(LOG_INFO, "xps_http_res_create()", "HTTP response created successfully");

    return http_res;
}

void xps_http_res_destroy(xps_http_res_t *res) {
    assert(res != NULL);

    // Destroy response body
    if (res->body != NULL) {
        xps_buffer_destroy(res->body);
        res->body = NULL;
    }

    // Free individual headers
    for (size_t i = 0; i < res->headers.length; i++) {
        xps_keyval_t *header = res->headers.data[i];

        if (header != NULL) {
            free(header->key);
            free(header->val);
            free(header);
        }
    }

    // TODO: Free the headers vector itself.
    vec_deinit(&res->headers);

    // Free response structure
    free(res);

    logger(LOG_ERROR, "xps_http_res_destroy()", "HTTP response destroyed");

}

xps_buffer_t *xps_http_res_serialize(xps_http_res_t *http_res) {
    assert(http_res != NULL);

    // Serialize headers
    xps_buffer_t *headers_str = xps_http_serialize_headers(&http_res->headers);
    if (headers_str == NULL) {
        logger(LOG_ERROR, "xps_http_res_serialize()", "failed to serialize headers");
        return NULL;
    }

    // Calculate length for final buffer
    size_t response_line_len = strlen(http_res->response_line);
    size_t body_len = (http_res->body != NULL) ? http_res->body->len : 0;

    size_t final_len = response_line_len + 1 + headers_str->len + 1 + body_len;

    // Create instance for final buffer
    xps_buffer_t *buff = xps_buffer_create(final_len, final_len, NULL);
    if (buff == NULL) {
        logger(LOG_ERROR, "xps_http_res_serialize()", "failed to create buffer instance");
        xps_buffer_destroy(headers_str);
        return NULL;
    }

    // Copy response line
    u_char *ptr = buff->data;

    memcpy(ptr, http_res->response_line, response_line_len);
    ptr += response_line_len;

    *ptr++ = '\n';

    // Copy headers
    memcpy(ptr, headers_str->data, headers_str->len);
    ptr += headers_str->len;

    *ptr++ = '\n';

    // Copy response body
    if (http_res->body != NULL && body_len > 0) {
        memcpy(ptr, http_res->body->data, body_len);
    }

    // Destroy temporary headers buffer
    xps_buffer_destroy(headers_str);

    return buff;
}