/* ai_mcp.c - see ai_mcp.h */
#include "ai_mcp.h"

#include <ctype.h>
#include <errno.h>
#include <poll.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <time.h>
#include <unistd.h>

#include "ai_http.h"
#include "ai_tools.h"

/* ---------- server core ---------- */

static void put_id(struct aj_buf *out, const struct aj_val *id)
{
	if (!id) {
		aj_b_puts(out, "null");
		return;
	}
	if (id->type == AJ_STR)
		aj_b_jstrn(out, id->str, id->slen);
	else
		aj_ser(out, id);
}

static void put_error(struct aj_buf *out, const struct aj_val *id, int code,
		      const char *msg)
{
	aj_b_puts(out, "{\"jsonrpc\":\"2.0\",\"id\":");
	put_id(out, id);
	aj_b_printf(out, ",\"error\":{\"code\":%d,\"message\":", code);
	aj_b_jstr(out, msg);
	aj_b_puts(out, "}}");
}

static void put_result_head(struct aj_buf *out, const struct aj_val *id)
{
	aj_b_puts(out, "{\"jsonrpc\":\"2.0\",\"id\":");
	put_id(out, id);
	aj_b_puts(out, ",\"result\":");
}

static void put_text_result(struct aj_buf *out, const struct aj_val *id,
			    const char *text, int is_error)
{
	put_result_head(out, id);
	aj_b_puts(out, "{\"content\":[{\"type\":\"text\",\"text\":");
	aj_b_jstr(out, text ? text : "");
	aj_b_printf(out, "}],\"isError\":%s}}", is_error ? "true" : "false");
}

struct res_def {
	const char *uri, *name, *desc, *mime;
};
static const struct res_def RESOURCES[] = {
	{ "novalinux://device/summary", "Tóm tắt thiết bị",
	  "Model, hệ điều hành, CPU, bộ nhớ, lưu trữ và pin", "text/plain" },
	{ "novalinux://state", "Trạng thái hệ thống",
	  "Danh sách tệp trong /opt/state", "text/plain" },
	{ "novalinux://tools", "Danh sách công cụ",
	  "Mô tả công cụ dưới dạng JSON (MCP tools/list)", "application/json" },
};
#define NRES ((int)(sizeof(RESOURCES) / sizeof(RESOURCES[0])))

int mcp_handle(const char *line, struct aj_buf *out)
{
	aj_b_clear(out);
	struct aj_arena a;
	aj_arena_init(&a);
	char err[64] = "";
	struct aj_val *root = aj_parse(&a, line, strlen(line), err, sizeof(err));
	if (!root || root->type != AJ_OBJ) {
		put_error(out, NULL, -32700, "Parse error");
		aj_arena_free(&a);
		return 1;
	}
	struct aj_val *idv = aj_obj_get(root, "id");
	const char *method = aj_str(aj_obj_get(root, "method"));
	if (!method) {
		if (idv)
			put_error(out, idv, -32600, "Invalid Request");
		aj_arena_free(&a);
		return idv != NULL;
	}
	if (!idv) {
		/* notification: notifications/initialized, cancelled, ... */
		aj_arena_free(&a);
		return 0;
	}
	struct aj_val *params = aj_obj_get(root, "params");

	if (!strcmp(method, "initialize")) {
		const char *pv = NULL;
		if (params)
			pv = aj_str(aj_obj_get(params, "protocolVersion"));
		put_result_head(out, idv);
		aj_b_puts(out, "{\"protocolVersion\":");
		aj_b_jstr(out, pv && pv[0] ? pv : MCP_PROTOCOL_VERSION);
		aj_b_puts(out, ",\"capabilities\":{\"tools\":{\"listChanged\":false},"
			       "\"resources\":{\"subscribe\":false,\"listChanged\":false}},"
			       "\"serverInfo\":{\"name\":\"" MCP_SERVER_NAME
			       "\",\"title\":\"Nova AI OS bridge\",\"version\":\""
			       MCP_SERVER_VERSION "\"},"
			       "\"instructions\":\"Cầu nối MCP của Nova AI: công cụ đọc "
			       "và điều khiển hệ điều hành NovaLinux, thiết bị (pin, Wi-Fi, "
			       "Bluetooth, USB, tệp, cài đặt, IoT) và chạy lệnh shell.\"}}");
	} else if (!strcmp(method, "ping")) {
		put_result_head(out, idv);
		aj_b_puts(out, "{}");
	} else if (!strcmp(method, "tools/list")) {
		put_result_head(out, idv);
		aj_b_puts(out, "{\"tools\":");
		ai_tools_mcp_list(out);
		aj_b_putc(out, '}');
	} else if (!strcmp(method, "tools/call")) {
		const char *name = params ? aj_str(aj_obj_get(params, "name")) : NULL;
		struct aj_val *args = params ? aj_obj_get(params, "arguments") : NULL;
		if (!name || !name[0]) {
			put_error(out, idv, -32602, "Missing params.name");
		} else {
			struct aj_buf aj;
			aj_b_init(&aj);
			if (args && args->type == AJ_OBJ)
				aj_ser(&aj, args);
			else if (args && args->type == AJ_STR)
				aj_b_puts(&aj, args->str);
			else
				aj_b_puts(&aj, "{}");
			int known = ai_tool_find(name) != NULL;
			struct aj_buf txt;
			aj_b_init(&txt);
			int rc = ai_tool_call(name, aj.s ? aj.s : "{}", &txt);
			put_text_result(out, idv, txt.s ? txt.s : "",
					(!known || rc != 0));
			aj_b_free(&txt);
			aj_b_free(&aj);
		}
	} else if (!strcmp(method, "resources/list")) {
		put_result_head(out, idv);
		aj_b_puts(out, "{\"resources\":[");
		for (int i = 0; i < NRES; i++) {
			if (i)
				aj_b_putc(out, ',');
			aj_b_puts(out, "{\"uri\":");
			aj_b_jstr(out, RESOURCES[i].uri);
			aj_b_puts(out, ",\"name\":");
			aj_b_jstr(out, RESOURCES[i].name);
			aj_b_puts(out, ",\"description\":");
			aj_b_jstr(out, RESOURCES[i].desc);
			aj_b_puts(out, ",\"mimeType\":");
			aj_b_jstr(out, RESOURCES[i].mime);
			aj_b_putc(out, '}');
		}
		aj_b_puts(out, "]}");
	} else if (!strcmp(method, "resources/templates/list")) {
		put_result_head(out, idv);
		aj_b_puts(out, "{\"resourceTemplates\":[]}");
	} else if (!strcmp(method, "resources/read")) {
		const char *uri = params ? aj_str(aj_obj_get(params, "uri")) : NULL;
		int idx = -1;
		for (int i = 0; uri && i < NRES; i++)
			if (!strcmp(RESOURCES[i].uri, uri))
				idx = i;
		if (idx < 0) {
			put_error(out, idv, -32602, "Unknown resource");
		} else {
			struct aj_buf txt;
			aj_b_init(&txt);
			if (idx == 0)
				ai_tool_call("device_info", "{}", &txt);
			else if (idx == 1)
				ai_tool_call("list_dir", "{\"path\":\"/opt/state\"}", &txt);
			else
				ai_tools_mcp_list(&txt);
			put_result_head(out, idv);
			aj_b_puts(out, "{\"contents\":[{\"uri\":");
			aj_b_jstr(out, uri);
			aj_b_puts(out, ",\"mimeType\":");
			aj_b_jstr(out, RESOURCES[idx].mime);
			aj_b_puts(out, ",\"text\":");
			aj_b_jstr(out, txt.s ? txt.s : "");
			aj_b_puts(out, "}]}");
			aj_b_free(&txt);
		}
	} else if (!strcmp(method, "prompts/list")) {
		put_result_head(out, idv);
		aj_b_puts(out, "{\"prompts\":[]}");
	} else if (!strcmp(method, "logging/setLevel") ||
		   !strcmp(method, "resources/subscribe") ||
		   !strcmp(method, "resources/unsubscribe")) {
		put_result_head(out, idv);
		aj_b_puts(out, "{}");
	} else {
		char msg[160];
		snprintf(msg, sizeof(msg), "Method not found: %s", method);
		put_error(out, idv, -32601, msg);
	}
	aj_arena_free(&a);
	return 1;
}

/* ---------- client ---------- */

static long long now_ms(void)
{
	struct timespec ts;
	clock_gettime(CLOCK_MONOTONIC, &ts);
	return (long long)ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
}

int mcp_client_connect(const char *endpoint, int timeout_ms)
{
	struct ah_url u;
	if (ah_parse_url(endpoint && endpoint[0] ? endpoint : "127.0.0.1:7331",
			 &u) != 0)
		return -1;
	return ah_connect(u.host, u.port, timeout_ms);
}

void mcp_client_close(int fd)
{
	if (fd >= 0)
		close(fd);
}

static int send_line(int fd, const char *json)
{
	struct aj_buf b;
	aj_b_init(&b);
	aj_b_puts(&b, json);
	aj_b_putc(&b, '\n');
	size_t off = 0;
	int rc = 0;
	while (off < b.len) {
		ssize_t n = send(fd, b.s + off, b.len - off, MSG_NOSIGNAL);
		if (n <= 0) {
			if (n < 0 && errno == EINTR)
				continue;
			rc = -1;
			break;
		}
		off += (size_t)n;
	}
	aj_b_free(&b);
	return rc;
}

int mcp_client_request(int fd, const char *json, struct aj_buf *resp,
		       int timeout_ms)
{
	if (send_line(fd, json) != 0)
		return -1;
	aj_b_clear(resp);
	long long deadline = now_ms() + (timeout_ms > 0 ? timeout_ms : 5000);
	char buf[2048];
	for (;;) {
		aj_b_clear(resp);
		/* read one line (messages are newline delimited) */
		for (;;) {
			struct pollfd pf = { fd, POLLIN, 0 };
			int left = (int)(deadline - now_ms());
			if (left <= 0)
				return -1;
			int pr = poll(&pf, 1, left > 200 ? 200 : left);
			if (pr < 0) {
				if (errno == EINTR)
					continue;
				return -1;
			}
			if (pr == 0)
				continue;
			ssize_t n = recv(fd, buf, sizeof(buf), 0);
			if (n <= 0) {
				if (n < 0 && errno == EINTR)
					continue;
				return -1;
			}
			aj_b_putn(resp, buf, (size_t)n);
			if (memchr(buf, '\n', (size_t)n))
				break;
		}
		/* trim to first newline */
		if (resp->s) {
			char *nl = strchr(resp->s, '\n');
			if (nl) {
				*nl = 0;
				resp->len = (size_t)(nl - resp->s);
				if (resp->len && resp->s[resp->len - 1] == '\r')
					resp->s[--resp->len] = 0;
			}
		}
		if (resp->len > 0)
			return 0;
	}
}

int mcp_client_initialize(int fd, const char *client_name,
			  struct aj_buf *server_name)
{
	struct aj_buf b, resp;
	aj_b_init(&b);
	aj_b_init(&resp);
	aj_b_puts(&b, "{\"jsonrpc\":\"2.0\",\"id\":1,\"method\":\"initialize\","
		      "\"params\":{\"protocolVersion\":\"" MCP_PROTOCOL_VERSION
		      "\",\"capabilities\":{},\"clientInfo\":{\"name\":");
	aj_b_jstr(&b, client_name ? client_name : "nova-ai");
	aj_b_puts(&b, ",\"version\":\"1.0.0\"}}}");
	int rc = mcp_client_request(fd, b.s, &resp, 4000);
	int out = -1;
	if (rc == 0) {
		struct aj_arena a;
		aj_arena_init(&a);
		struct aj_val *v = aj_parse(&a, resp.s, resp.len, NULL, 0);
		struct aj_val *si = v ? aj_obj_get(aj_obj_get(v, "result"),
						   "serverInfo") : NULL;
		if (si && server_name) {
			const char *nm = aj_str(aj_obj_get(si, "name"));
			aj_b_clear(server_name);
			aj_b_puts(server_name, nm ? nm : MCP_SERVER_NAME);
		}
		if (si)
			out = 0;
		aj_arena_free(&a);
	}
	/* notification: no response */
	send_line(fd, "{\"jsonrpc\":\"2.0\",\"method\":\"notifications/initialized\"}");
	aj_b_free(&b);
	aj_b_free(&resp);
	return out;
}

int mcp_client_list_tools(int fd, struct aj_buf *out)
{
	struct aj_buf resp;
	aj_b_init(&resp);
	int rc = mcp_client_request(
		fd,
		"{\"jsonrpc\":\"2.0\",\"id\":2,\"method\":\"tools/list\",\"params\":{}}",
		&resp, 4000);
	if (rc != 0) {
		aj_b_free(&resp);
		return -1;
	}
	struct aj_arena a;
	aj_arena_init(&a);
	struct aj_val *v = aj_parse(&a, resp.s, resp.len, NULL, 0);
	struct aj_val *tools = v ? aj_obj_get(aj_obj_get(v, "result"), "tools")
				 : NULL;
	if (!tools || tools->type != AJ_ARR) {
		aj_arena_free(&a);
		aj_b_free(&resp);
		return -1;
	}
	aj_ser(out, tools);
	aj_arena_free(&a);
	aj_b_free(&resp);
	return 0;
}

int mcp_client_call_tool(int fd, const char *name, const char *args_json,
			 struct aj_buf *out, int *is_error)
{
	struct aj_buf b, resp;
	aj_b_init(&b);
	aj_b_init(&resp);
	aj_b_printf(&b, "{\"jsonrpc\":\"2.0\",\"id\":3,\"method\":\"tools/call\","
			"\"params\":{\"name\":");
	aj_b_jstr(&b, name);
	aj_b_puts(&b, ",\"arguments\":");
	const char *p = args_json;
	while (p && *p && isspace((unsigned char)*p))
		p++;
	if (!p || !*p)
		aj_b_puts(&b, "{}");
	else
		aj_b_puts(&b, p);
	aj_b_puts(&b, "}}");
	int rc = mcp_client_request(fd, b.s, &resp, 20000);
	aj_b_free(&b);
	if (rc != 0) {
		aj_b_free(&resp);
		return -1;
	}
	struct aj_arena a;
	aj_arena_init(&a);
	struct aj_val *v = aj_parse(&a, resp.s, resp.len, NULL, 0);
	struct aj_val *res = v ? aj_obj_get(v, "result") : NULL;
	struct aj_val *errv = v ? aj_obj_get(v, "error") : NULL;
	if (res && res->type == AJ_OBJ) {
		struct aj_val *content = aj_obj_get(res, "content");
		struct aj_val *c0 = aj_at(content, 0);
		const char *txt = c0 ? aj_str(aj_obj_get(c0, "text")) : NULL;
		if (is_error)
			*is_error = aj_bool(aj_obj_get(res, "isError"), 0);
		if (txt)
			aj_b_puts(out, txt);
		rc = 0;
	} else if (errv) {
		const char *msg = aj_str(aj_obj_get(errv, "message"));
		if (is_error)
			*is_error = 1;
		aj_b_printf(out, "Lỗi MCP: %s", msg ? msg : "không rõ");
		rc = -1;
	} else {
		if (is_error)
			*is_error = 1;
		aj_b_puts(out, "Phản hồi MCP không hợp lệ.");
		rc = -1;
	}
	aj_arena_free(&a);
	aj_b_free(&resp);
	return rc;
}
