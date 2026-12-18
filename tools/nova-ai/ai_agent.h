/* ai_agent.h - Nova AI agent loop: local llama-server chat + tool calling.
 *
 * Owns the conversation (history used both for display and as prompt),
 * streams tokens from the OpenAI-compatible /v1/chat/completions endpoint
 * of llama-server, extracts [CALL tool {json}] markers from the reply
 * (ai_parse.c), asks the user to approve dangerous tools, runs tools via
 * the MCP server (ai_mcp.c client) or in-process (ai_tools.c) and feeds
 * the results back to the model until it answers or the iteration cap.
 *
 * A turn runs on a worker thread (ai_agent_start_turn) so the UI stays
 * responsive; all shared state is guarded by `mu`.  ai_agent_run_sync()
 * runs the same loop on the caller's thread for the headless CLI.
 */
#ifndef AI_AGENT_H
#define AI_AGENT_H

#include <pthread.h>

#include "ai_json.h"
#include "ai_tools.h"

#define AI_AGENT_MAX_MSGS   48
#define AI_AGENT_TEXT_CAP   8192
#define AI_AGENT_TOOL_NAME  40

/* message roles (in history order) */
enum {
	AI_ROLE_USER = 0,
	AI_ROLE_ASSISTANT,
	AI_ROLE_TOOL,
	AI_ROLE_HIDDEN      /* prompt-only user note, not rendered */
};

/* tool card state */
enum {
	AI_TS_NONE = 0,
	AI_TS_PENDING,      /* waiting for the user's permission */
	AI_TS_RUNNING,
	AI_TS_OK,
	AI_TS_ERR,
	AI_TS_DENIED
};

/* turn phase shown in the UI */
enum {
	AI_PHASE_IDLE = 0,
	AI_PHASE_CONNECT,   /* checking / starting the model server */
	AI_PHASE_LOADING,   /* model files loading (~45 s) */
	AI_PHASE_THINK,     /* request sent: prompt evaluation */
	AI_PHASE_STREAM,    /* tokens arriving */
	AI_PHASE_TOOL,      /* running a tool */
	AI_PHASE_CONFIRM,   /* waiting for the user to allow a tool */
	AI_PHASE_DONE,
	AI_PHASE_ERROR,
	AI_PHASE_ABORTED
};

/* tool transport mode */
enum {
	AI_TOOL_MODE_AUTO = 0,  /* MCP first, in-process fallback */
	AI_TOOL_MODE_MCP,       /* MCP only */
	AI_TOOL_MODE_LOCAL      /* in-process only */
};

struct ai_msg {
	int role;
	char *text;                 /* malloc'd, never NULL for text roles  */
	char tool[AI_AGENT_TOOL_NAME];  /* TOOL: tool name                  */
	char *args;                 /* TOOL: JSON args text (malloc'd, may NULL) */
	int tstate;                 /* AI_TS_*                            */
	int tool_ms;                /* TOOL: run duration                 */
	int via_mcp;                /* TOOL: 1 when executed over MCP     */
};

struct ai_agent {
	pthread_mutex_t mu;
	pthread_cond_t cv;

	/* configuration (reloaded from /opt/state before each turn) */
	char endpoint[96];          /* llama-server host:port             */
	char mcp_endpoint[96];      /* nova-mcp host:port                 */
	int tool_mode;              /* AI_TOOL_MODE_*                     */
	int max_tokens;             /* generation cap per request         */
	int max_iters;              /* tool rounds per turn (default 4)   */
	int auto_start;             /* spawn llama-server when down       */
	int agent_mode;             /* 1 = route device requests to tools */
	int prompt_tools;           /* 1 = prepend [CALL] tool block      */
	int temp_x100;              /* temperature * 100 (default 30)     */

	/* conversation */
	struct ai_msg msgs[AI_AGENT_MAX_MSGS];
	int nmsgs;

	/* turn state / progress */
	int busy;
	int abort_req;
	int turn_done;
	int turn_rc;                /* 0 ok, -1 error, -2 aborted         */
	int phase;
	char status[160];
	char error[200];
	char stream_text[AI_AGENT_TEXT_CAP];
	int stream_len;
	int reasoning_len;
	int stream_msg;             /* history index of the streaming reply */
	int pending_confirm;        /* history index of tool needing answer */
	int confirm_choice;         /* 1 allow, 2 deny                    */
	int tokens_out;             /* deltas received this request       */
	int prompt_tokens;
	int gen_tokens;
	double tok_s;
	int last_via_mcp;           /* last tool ran through MCP          */
	int last_tool_ms;
	int attempts;               /* chat attempts used for the reply   */
	int mcp_online;             /* MCP connected during this turn     */
	char mcp_server[64];
	long long turn_start_ms;
	long long phase_start_ms;
	long long confirm_start_ms;

	/* optional blocking confirm hook (CLI); when NULL the turn waits on
	 * cv for ai_agent_confirm(). Takes mu, returns 1 allow / 0 deny. */
	int (*confirm_cb)(struct ai_agent *a, const char *tool,
			  const char *args);
	/* optional progress hook, called without mu held */
	void (*log_cb)(struct ai_agent *a, const char *line);

	struct ai_agent *self;      /* sanity */
};

struct ai_agent *ai_agent_new(void);
void ai_agent_free(struct ai_agent *a);

void ai_agent_load_settings(struct ai_agent *a);

/* Append the user message and start the turn on a worker thread.
 * In agent mode (default) requests about the device are routed to tools
 * locally (pin, Wi-Fi, files, settings...) and answered without the model;
 * everything else goes to llama-server with retries on degenerate replies.
 * Returns 0 when started, -1 when a turn is already running. */
int ai_agent_start_turn(struct ai_agent *a, const char *user_text);
/* Same loop on the calling thread (blocks). Returns turn_rc. */
int ai_agent_run_sync(struct ai_agent *a, const char *user_text);

int ai_agent_is_busy(struct ai_agent *a);
void ai_agent_abort(struct ai_agent *a);
void ai_agent_confirm(struct ai_agent *a, int allow);
void ai_agent_clear_history(struct ai_agent *a);

/* Headless helper: not part of the UI. */
const char *ai_agent_phase_name(int phase);

#endif
