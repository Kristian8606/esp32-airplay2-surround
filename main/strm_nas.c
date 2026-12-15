/* DLNA MediaServer discovery and ContentDirectory Browse for web/player.js.
 * The browser parses the two XML documents. The Streamer reads the selected
 * audio URL through its existing HTTP player. */
#include "strm_nas.h"

#include <errno.h>
#include <inttypes.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <unistd.h>

#include "cJSON.h"
#include "esp_heap_caps.h"
#include "esp_http_client.h"
#include "esp_http_server.h"
#include "esp_netif.h"
#include "esp_random.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/idf_additions.h"
#include "freertos/task.h"
#include "lwip/sockets.h"
#include "web_server_internal.h"

#define NAS_SERVERS 8
#define NAS_URL_SIZE 512
#define NAS_OBJECT_SIZE 512
#define NAS_PAGE_SIZE 24
/* Longer pages when the page reads a whole folder to play it. */
#define NAS_PAGE_MAX 50
#define NAS_XML_LIMIT (256 * 1024)
/* A NAS whose disks sleep takes 5-15 s to answer its first request. */
#define NAS_TIMEOUT_MS 12000
#define NAS_SCAN_US INT64_C(1800000)
/* Wi-Fi does not resend multicast: the search goes out this often. */
#define NAS_SEARCHES 3
#define NAS_SEARCH_GAP_US INT64_C(400000)

static const char directory_type[] = "urn:schemas-upnp-org:service:ContentDirectory:";
static const char search[] =
    "M-SEARCH * HTTP/1.1\r\nHOST: 239.255.255.250:1900\r\n"
    "MAN: \"ssdp:discover\"\r\nMX: 1\r\n"
    "ST: urn:schemas-upnp-org:service:ContentDirectory:1\r\n\r\n";

typedef struct {
  char key[9];
  char location[NAS_URL_SIZE];
} nas_server_t;

/* The NAS worker is the sole reader and writer of the discovery cache. */
static nas_server_t s_servers[NAS_SERVERS];
static atomic_bool s_busy;
/* The IPv4 address (network order) of every DLNA server that answered since
 * boot, for strm_nas_serves(). Only the NAS worker writes it. */
static _Atomic uint32_t s_hosts[NAS_SERVERS];
static size_t s_hosts_next;

static esp_err_t nas_error(httpd_req_t *req, const char *status, const char *message) {
  httpd_resp_set_status(req, status);
  httpd_resp_set_type(req, "text/plain");
  return httpd_resp_sendstr(req, message);
}

/* The page shows this text in the NAS tab; nothing has failed for good. */
static esp_err_t nas_no_memory(httpd_req_t *req) {
  return nas_error(req, "503 Service Unavailable",
                   "The Streamer is short of memory right now. Try again in a moment.");
}

static void remember_host(uint32_t addr) {
  for (size_t i = 0; i < NAS_SERVERS; ++i) {
    const uint32_t known = atomic_load(&s_hosts[i]);
    if (known == addr) return;
    if (!known) {
      atomic_store(&s_hosts[i], addr);
      return;
    }
  }
  atomic_store(&s_hosts[s_hosts_next], addr);
  s_hosts_next = (s_hosts_next + 1) % NAS_SERVERS;
}

bool strm_nas_serves(const char *url) {
  if (!url || strncasecmp(url, "http://", 7) != 0) return false;
  const char *host = url + 7;
  const size_t len = strcspn(host, ":/?#");
  char ip[INET_ADDRSTRLEN];
  struct in_addr addr;
  if (!len || len >= sizeof(ip)) return false;
  memcpy(ip, host, len);
  ip[len] = '\0';
  if (!inet_aton(ip, &addr) || !addr.s_addr) return false;
  for (size_t i = 0; i < NAS_SERVERS; ++i) {
    if (atomic_load(&s_hosts[i]) == addr.s_addr) return true;
  }
  return false;
}

static bool safe_path(const char *path) {
  if (path[0] != '/' || path[1] == '/') return false;
  for (const unsigned char *p = (const unsigned char *)path; *p; ++p) {
    if (*p <= ' ' || *p >= 127 || *p == '\\' || *p == '#') return false;
  }
  return true;
}

/* Pin the HTTP origin to the address that actually answered SSDP. A LOCATION
 * packet can supply a port and path but cannot make us contact a third host. */
static bool location_for_peer(const char *location, const struct in_addr *peer,
                              char url[NAS_URL_SIZE]) {
  if (strncasecmp(location, "http://", 7) != 0) return false;
  const char *authority = location + 7;
  const char *path = strchr(authority, '/');
  if (!path || path == authority || !safe_path(path)) return false;
  unsigned long port = 80;
  const char *colon = memchr(authority, ':', (size_t)(path - authority));
  const char *host_end = colon ? colon : path;
  if (host_end == authority) return false;
  for (const char *p = authority; p < host_end; ++p) {
    if (!((*p >= 'a' && *p <= 'z') || (*p >= 'A' && *p <= 'Z') ||
          (*p >= '0' && *p <= '9') || *p == '-' || *p == '_' || *p == '.')) return false;
  }
  if (colon) {
    for (const char *p = colon + 1; p < path; ++p) {
      if (*p < '0' || *p > '9') return false;
    }
    char *end;
    port = strtoul(colon + 1, &end, 10);
    if (end != path || !port || port > 65535) return false;
  }
  char address[INET_ADDRSTRLEN];
  if (!inet_ntop(AF_INET, peer, address, sizeof(address))) return false;
  return snprintf(url, NAS_URL_SIZE, "http://%s:%lu%s", address, port, path) < NAS_URL_SIZE;
}

static void save_reply(nas_server_t found[NAS_SERVERS], char *reply, const struct in_addr *peer) {
  if (strncmp(reply, "HTTP/1.1 200 ", 13) != 0 &&
      strncmp(reply, "HTTP/1.0 200 ", 13) != 0) return;
  char *header = strchr(reply, '\n');
  if (!header) return;
  ++header;
  while (*header && *header != '\r' && *header != '\n') {
    char *end = strchr(header, '\n');
    if (!end) break;
    if (strncasecmp(header, "location:", 9) == 0) {
      char *value = header + 9;
      while (*value == ' ' || *value == '\t') ++value;
      while (end > value && (end[-1] == '\r' || end[-1] == ' ' || end[-1] == '\t')) --end;
      *end = '\0';
      char location[NAS_URL_SIZE];
      if (!location_for_peer(value, peer, location)) return;
      remember_host(peer->s_addr);
      for (size_t i = 0; i < NAS_SERVERS; ++i) {
        nas_server_t *server = &found[i];
        if (strcmp(server->location, location) == 0) return;
        if (server->key[0]) continue;
        strlcpy(server->location, location, sizeof(server->location));
        for (size_t j = 0; j < NAS_SERVERS && s_servers[j].key[0]; ++j) {
          if (strcmp(s_servers[j].location, location) == 0) {
            strlcpy(server->key, s_servers[j].key, sizeof(server->key));
            return;
          }
        }
        snprintf(server->key, sizeof(server->key), "%08" PRIx32, esp_random());
        return;
      }
      return;
    }
    header = end + 1;
  }
}

static esp_err_t send_servers(httpd_req_t *req);

static esp_err_t scan(httpd_req_t *req) {
  esp_netif_t *netif = esp_netif_get_default_netif();
  esp_netif_ip_info_t ip;
  if (!netif || esp_netif_get_ip_info(netif, &ip) != ESP_OK || !ip.ip.addr)
    return nas_error(req, "503 Service Unavailable", "Connect the Streamer to your network first.");
  int fd = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
  if (fd < 0) return nas_error(req, "503 Service Unavailable", "Could not search the local network.");
  const struct sockaddr_in local = {
      .sin_family = AF_INET, .sin_addr.s_addr = ip.ip.addr,
  };
  const struct sockaddr_in multicast = {
      .sin_family = AF_INET, .sin_port = htons(1900), .sin_addr.s_addr = inet_addr("239.255.255.250"),
  };
  const uint8_t ttl = 1;
  const struct timeval timeout = {.tv_usec = 200000};
  const bool sent = bind(fd, (const struct sockaddr *)&local, sizeof(local)) == 0 &&
      setsockopt(fd, IPPROTO_IP, IP_MULTICAST_IF, &local.sin_addr, sizeof(local.sin_addr)) == 0 &&
      setsockopt(fd, IPPROTO_IP, IP_MULTICAST_TTL, &ttl, sizeof(ttl)) == 0 &&
      setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &timeout, sizeof(timeout)) == 0 &&
      sendto(fd, search, sizeof(search) - 1, 0, (const struct sockaddr *)&multicast,
             sizeof(multicast)) == sizeof(search) - 1;
  int searches = 1;
  int64_t next_search = esp_timer_get_time() + NAS_SEARCH_GAP_US;
  if (!sent) {
    close(fd);
    return nas_error(req, "503 Service Unavailable", "Could not search the local network.");
  }
  nas_server_t *found = heap_caps_calloc(NAS_SERVERS, sizeof(*found), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
  if (!found) {
    close(fd);
    return nas_no_memory(req);
  }
  const int64_t deadline = esp_timer_get_time() + NAS_SCAN_US;
  bool failed = false;
  while (esp_timer_get_time() < deadline) {
    if (searches < NAS_SEARCHES && esp_timer_get_time() >= next_search) {
      /* a lost repeat is no failure: the first one went out */
      (void)sendto(fd, search, sizeof(search) - 1, 0, (const struct sockaddr *)&multicast,
                   sizeof(multicast));
      ++searches;
      next_search += NAS_SEARCH_GAP_US;
    }
    char reply[1600];
    struct sockaddr_in peer;
    socklen_t len = sizeof(peer);
    const int n = recvfrom(fd, reply, sizeof(reply) - 1, 0, (struct sockaddr *)&peer, &len);
    if (n < 0) {
      if (errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR) continue;
      failed = true;
      break;
    }
    if (!n || !peer.sin_addr.s_addr || peer.sin_addr.s_addr == ip.ip.addr ||
        ((peer.sin_addr.s_addr ^ ip.ip.addr) & ip.netmask.addr)) continue;
    reply[n] = '\0';
    save_reply(found, reply, &peer.sin_addr);
  }
  close(fd);
  if (!failed) memcpy(s_servers, found, sizeof(s_servers));
  free(found);
  if (failed) return nas_error(req, "503 Service Unavailable", "Could not finish searching the local network.");

  return send_servers(req);
}

/* The servers the last search found (kept until the Streamer restarts). */
static esp_err_t send_servers(httpd_req_t *req) {
  cJSON *result = cJSON_CreateArray();
  if (!result) return nas_no_memory(req);
  for (size_t i = 0; i < NAS_SERVERS && s_servers[i].key[0]; ++i) {
    cJSON *entry = cJSON_CreateObject();
    if (!entry || !cJSON_AddItemToArray(result, entry)) {
      cJSON_Delete(entry);
      cJSON_Delete(result);
      return nas_no_memory(req);
    }
    if (!cJSON_AddStringToObject(entry, "key", s_servers[i].key) ||
        !cJSON_AddStringToObject(entry, "location", s_servers[i].location)) {
      cJSON_Delete(result);
      return nas_no_memory(req);
    }
  }
  web_send_json(req, result);
  return ESP_OK;
}

/* A SOAP fault's UPnP errorCode (7.3 of the ContentDirectory spec): the
 * page reads it from X-UPnP-Error (709: the server cannot sort), and the
 * text says what to do. */
static void upnp_error(esp_http_client_handle_t client, httpd_req_t *req, char code[8],
                       char *text, size_t text_len, const char **error) {
  enum { FAULT_MAX = 2048 }; /* a fault is short; the worker's stack is not large */
  char *body = heap_caps_malloc(FAULT_MAX, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
  if (!body) return;
  int used = 0;
  for (int n; used < FAULT_MAX - 1 &&
              (n = esp_http_client_read(client, body + used, FAULT_MAX - 1 - used)) > 0;)
    used += n;
  body[used] = '\0';
  const char *at = strstr(body, "errorCode>");
  const long value = at ? strtol(at + 10, NULL, 10) : 0;
  free(body);
  if (value < 400 || value > 999) return;
  snprintf(code, 8, "%ld", value);
  httpd_resp_set_hdr(req, "X-UPnP-Error", code);
  if (value == 701) {
    *error = "This folder is no longer on the NAS (it indexed its music again). Open the server again.";
  } else if (value == 709) {
    *error = "The NAS cannot sort this folder.";
  } else {
    snprintf(text, text_len, "The NAS rejected the DLNA request (UPnP error %ld).", value);
    *error = text;
  }
}

/* Device and Browse replies are XML, served as plain text to the authenticated
 * application. Keep the document out of internal RAM and cap each transfer. */
static esp_err_t fetch_xml(httpd_req_t *req, const char *url, const char *soap,
                           const char *action) {
  const esp_http_client_config_t config = {
      .url = url, .method = soap ? HTTP_METHOD_POST : HTTP_METHOD_GET,
      .timeout_ms = NAS_TIMEOUT_MS, .disable_auto_redirect = true,
  };
  esp_http_client_handle_t client = esp_http_client_init(&config);
  if (!client) return nas_no_memory(req);
  if (soap) {
    esp_http_client_set_header(client, "Content-Type", "text/xml; charset=\"utf-8\"");
    esp_http_client_set_header(client, "SOAPACTION", action);
  }
  const int body_len = soap ? (int)strlen(soap) : 0;
  char *xml = NULL;
  int used = 0;
  char upnp_code[8], upnp_text[160];
  const char *status = "502 Bad Gateway";
  const char *error = "The NAS did not answer the DLNA request.";
  if (esp_http_client_open(client, body_len) != ESP_OK) goto done;
  for (int sent = 0; sent < body_len;) {
    const int n = esp_http_client_write(client, soap + sent, body_len - sent);
    if (n <= 0) goto done;
    sent += n;
  }
  const int64_t length = esp_http_client_fetch_headers(client);
  if (esp_http_client_get_status_code(client) != 200) {
    error = "The NAS rejected the DLNA request.";
    if (soap) upnp_error(client, req, upnp_code, upnp_text, sizeof(upnp_text), &error);
    goto done;
  }
  if (length > NAS_XML_LIMIT) {
    error = "The NAS sent a DLNA reply that is too large.";
    goto done;
  }
  const int limit = length > 0 ? (int)length : NAS_XML_LIMIT + 1;
  xml = heap_caps_malloc((size_t)limit, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
  if (!xml) {
    status = "503 Service Unavailable";
    error = "The Streamer is short of memory right now. Try again in a moment.";
    goto done;
  }
  const int64_t deadline = esp_timer_get_time() + NAS_TIMEOUT_MS * INT64_C(1000);
  /* fetch_headers can have received the entire body. Read its buffered
   * bytes even if the HTTP parser already considers the message complete. */
  while (used < limit && esp_timer_get_time() < deadline) {
    const int remaining = limit - used;
    const int n = esp_http_client_read(client, xml + used, remaining > 4096 ? 4096 : remaining);
    if (n <= 0) break;
    used += n;
  }
  if (used > NAS_XML_LIMIT) {
    error = "The NAS sent a DLNA reply that is too large.";
    goto done;
  }
  if (!used || (length > 0 && used != length) || !esp_http_client_is_complete_data_received(client)) {
    error = "The NAS sent an incomplete DLNA reply.";
    goto done;
  }
  error = NULL;
done:
  esp_http_client_cleanup(client);
  esp_err_t err;
  if (error) {
    err = nas_error(req, status, error);
  } else {
    httpd_resp_set_type(req, "text/plain; charset=utf-8");
    httpd_resp_set_hdr(req, "X-Content-Type-Options", "nosniff");
    err = httpd_resp_send(req, xml, used);
  }
  free(xml);
  return err;
}

static bool escape_object(const char *in, char out[NAS_OBJECT_SIZE * 6]) {
  if (!in || !*in || strlen(in) >= NAS_OBJECT_SIZE) return false;
  while (*in) {
    switch (*in) {
      case '&': memcpy(out, "&amp;", 5); out += 5; break;
      case '<': memcpy(out, "&lt;", 4); out += 4; break;
      case '>': memcpy(out, "&gt;", 4); out += 4; break;
      default:
        if ((unsigned char)*in < ' ') return false;
        *out++ = *in;
    }
    ++in;
  }
  *out = '\0';
  return true;
}

static esp_err_t browse(httpd_req_t *req, const nas_server_t *server, const cJSON *body) {
  const char *path = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(body, "path"));
  const char *id = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(body, "object"));
  const cJSON *version = cJSON_GetObjectItemCaseSensitive(body, "version");
  const cJSON *start = cJSON_GetObjectItemCaseSensitive(body, "start");
  /* optional: how many (to NAS_PAGE_MAX), and "track" for an album's order */
  const cJSON *count = cJSON_GetObjectItemCaseSensitive(body, "count");
  const char *sort = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(body, "sort"));
  const int wanted = cJSON_IsNumber(count) && count->valueint >= 1 && count->valueint <= NAS_PAGE_MAX
      ? count->valueint : NAS_PAGE_SIZE;
  const char *criteria = sort && strcmp(sort, "track") == 0 ? "+upnp:originalTrackNumber" : "";
  char escaped[NAS_OBJECT_SIZE * 6];
  if (!path || !safe_path(path) || !escape_object(id, escaped) ||
      !cJSON_IsNumber(version) || version->valueint < 1 || version->valueint > 99 ||
      version->valuedouble != version->valueint || !cJSON_IsNumber(start) ||
      start->valueint < 0 || start->valuedouble != start->valueint)
    return httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "Invalid DLNA Browse request.");
  char url[NAS_URL_SIZE];
  const int origin_len = (int)(strchr(server->location + 7, '/') - server->location);
  if (snprintf(url, sizeof(url), "%.*s%s", origin_len, server->location, path) >= (int)sizeof(url))
    return httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "DLNA control path is too long.");
  char action[80];
  const size_t soap_size = sizeof(escaped) + 1024; /* the envelope, filter and sort */
  char *soap = heap_caps_malloc(soap_size, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
  if (!soap) return nas_no_memory(req);
  snprintf(action, sizeof(action), "\"%s%d#Browse\"", directory_type, version->valueint);
  snprintf(soap, soap_size,
           "<?xml version=\"1.0\" encoding=\"utf-8\"?>"
           "<s:Envelope xmlns:s=\"http://schemas.xmlsoap.org/soap/envelope/\" "
           "s:encodingStyle=\"http://schemas.xmlsoap.org/soap/encoding/\"><s:Body>"
           "<u:Browse xmlns:u=\"%s%d\"><ObjectID>%s</ObjectID>"
           "<BrowseFlag>BrowseDirectChildren</BrowseFlag>"
           "<Filter>dc:title,dc:creator,upnp:class,upnp:artist,upnp:album,upnp:albumArtURI,"
           "upnp:originalTrackNumber,res,res@protocolInfo,res@duration</Filter>"
           "<StartingIndex>%d</StartingIndex><RequestedCount>%d</RequestedCount>"
           "<SortCriteria>%s</SortCriteria></u:Browse></s:Body></s:Envelope>",
           directory_type, version->valueint, escaped, start->valueint, wanted, criteria);
  const esp_err_t err = fetch_xml(req, url, soap, action);
  free(soap);
  return err;
}

typedef struct {
  httpd_req_t *req;
  cJSON *body;
} nas_job_t;

static void worker(void *arg) {
  nas_job_t *job = arg;
  httpd_req_t *req = job->req;
  cJSON *body = job->body;
  free(job);
  const char *cmd = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(body, "cmd"));
  httpd_resp_set_hdr(req, "Cache-Control", "no-store");
  if (cmd && strcmp(cmd, "scan") == 0) {
    scan(req);
  } else if (cmd && strcmp(cmd, "list") == 0) {
    send_servers(req);
  } else if (cmd && (strcmp(cmd, "describe") == 0 || strcmp(cmd, "browse") == 0)) {
    const char *key = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(body, "key"));
    const nas_server_t *server = NULL;
    for (size_t i = 0; key && i < NAS_SERVERS && s_servers[i].key[0]; ++i) {
      if (strcmp(key, s_servers[i].key) == 0) { server = &s_servers[i]; break; }
    }
    if (!server) {
      httpd_resp_send_err(req, HTTPD_404_NOT_FOUND, "Find NAS servers again to refresh the list.");
    } else if (strcmp(cmd, "describe") == 0) {
      fetch_xml(req, server->location, NULL, NULL);
    } else {
      browse(req, server, body);
    }
  } else {
    httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "Unknown NAS command.");
  }
  cJSON_Delete(body);
  httpd_req_async_handler_complete(req);
  atomic_store(&s_busy, false);
  vTaskDeleteWithCaps(NULL);
}

esp_err_t strm_nas_handler(httpd_req_t *req) {
  if (!web_admin_ok(req)) return ESP_OK;
  char body[2048];
  if (web_recv_json(req, body, sizeof(body)) != ESP_OK)
    return httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "Invalid NAS request.");
  cJSON *parsed = cJSON_Parse(body);
  if (!parsed) return httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "Invalid NAS request.");
  if (atomic_exchange(&s_busy, true)) {
    cJSON_Delete(parsed);
    return nas_error(req, "503 Service Unavailable", "The Streamer is already reading a NAS. Try again.");
  }
  nas_job_t *job = malloc(sizeof(*job));
  if (!job || httpd_req_async_handler_begin(req, &job->req) != ESP_OK) {
    free(job);
    cJSON_Delete(parsed);
    atomic_store(&s_busy, false);
    return nas_no_memory(req);
  }
  job->body = parsed;
  /* PSRAM stack, as the player's tasks: internal RAM is the Streamer's scarce
   * resource (12 KiB of it in one piece is often missing while music plays),
   * and the worker never writes flash. */
  if (xTaskCreateWithCaps(worker, "strm_nas", 12288, job, 2, NULL,
                          MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT) != pdPASS) {
    nas_no_memory(job->req);
    httpd_req_async_handler_complete(job->req);
    free(job);
    cJSON_Delete(parsed);
    atomic_store(&s_busy, false);
  }
  return ESP_OK;
}
