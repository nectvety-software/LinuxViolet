/* ai_mcp.h - MCP (Model Context Protocol) JSON-RPC 2.0 bridge for Nova AI.
 *
 * mcp_handle() is the transport-free server core used by nova-mcp
 * (--stdio / --listen); the mcp_client_* helpers are what the Nova AI
 * app uses to list and call tools through the server.  The tool table
 * itself lives in ai_tools.c so the app can fall back to in-process
 * calls when the server is not reachable.
 */
#ifndef AI_MCP_H
#define AI_MCP_H

#include "ai_json.h"

#define MCP_PROTOCOL_VERSION "2025-06-18"
#define MCP_DEFAULT_PORT     7331
#define MCP_SERVER_NAME      "nova-mcp"
#define MCP_SERVER_VERSION   "1.0.0"

/* Handle one JSON-RPC message (single line, no framing).
 * Returns 1 and appends the response JSON (no trailing newline) to out,
 * or 0 for notifications that need no reply. */
int mcp_handle(const char *line, struct aj_buf *out);

/* ---------- client (used by ai_agent.c) ---------- */
int mcp_client_connect(const char *endpoint, int timeout_ms); /* fd or -1 */
void mcp_client_close(int fd);
int mcp_client_request(int fd, const char *json, struct aj_buf *resp,
		       int timeout_ms);
int mcp_client_initialize(int fd, const char *client_name,
			  struct aj_buf *server_name);
/* Appends the MCP "tools" array (JSON text) of the server to out. */
int mcp_client_list_tools(int fd, struct aj_buf *out);
/* Calls tools/call; appends the first text content to out; *is_error set. */
int mcp_client_call_tool(int fd, const char *name, const char *args_json,
			 struct aj_buf *out, int *is_error);

#endif
