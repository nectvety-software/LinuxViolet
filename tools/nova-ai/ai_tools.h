/* ai_tools.h - NovaLinux OS/device tool registry ("MCP tools").
 *
 * One table is used twice: nova-mcp exposes it over JSON-RPC (MCP) and
 * the in-app agent calls the same handlers in-process when the MCP server
 * cannot be reached.  Read-only tools run silently; tools flagged confirm
 * (exec, write_file) pause for the user's approval in the UI / CLI.
 */
#ifndef AI_TOOLS_H
#define AI_TOOLS_H

#include "ai_json.h"

struct ai_tool {
	const char *name;
	const char *desc;
	const char *schema;     /* JSON text: {"type":"object","properties":{...}} */
	int confirm;            /* 1 = ask the user before running          */
	const char *summary;    /* short Vietnamese label for UI cards      */
	int (*fn)(const struct aj_val *args, struct aj_buf *out);
};

int ai_tool_count(void);
const struct ai_tool *ai_tool_at(int i);
const struct ai_tool *ai_tool_find(const char *name);
int ai_tool_needs_confirm(const char *name);

/* Run a tool by name with args JSON text (object, may be "" / NULL).
 * Appends the textual result to out.  Returns 0 on success, -1 when the
 * tool is unknown or reported an error (out still holds a message). */
int ai_tool_call(const char *name, const char *args_json, struct aj_buf *out);

/* JSON fragments used by MCP tools/list and by the OpenAI tools field. */
void ai_tools_mcp_list(struct aj_buf *out);
void ai_tools_openai_list(struct aj_buf *out);

/* Run "sh -c cmd" capturing combined output (capped), with timeout.
 * Returns exit status 0..255, -1 on timeout, -2 on spawn error. */
int ai_tool_run_cmd(const char *cmd, struct aj_buf *out, int timeout_ms);

/* fork + setsid + execvp; never blocks. Returns child pid or -1. */
int ai_tool_spawn_detached(char *const argv[], const char *logfile);

#endif
