/* ai_parse.h - pull tool calls out of an assistant reply.
 *
 * A capable OpenAI-compatible model returns structured tool_calls.  The
 * small on-device model is less reliable: depending on sampling it emits
 * Qwen's <tool_call> JSON, the XML-ish <function=name><parameter=k>v
 * form, or (with the textual protocol in the prompt) a bare [CALL name
 * {json}].  The legacy [EXEC]/[READ]/[WRITE] protocol from
 * docs/assistant.md is accepted too.  All of them are normalised to
 * struct ap_call so the agent loop needs one code path.
 */
#ifndef AI_PARSE_H
#define AI_PARSE_H

#include <stddef.h>

#define AP_MAX_CALLS 4
#define AP_NAME_MAX 40
#define AP_ARGS_MAX 3072

struct ap_call {
	char name[AP_NAME_MAX];
	char args[AP_ARGS_MAX];
};

/* Returns the number of complete calls found in text (0..max). */
int ap_parse_calls(const char *text, struct ap_call *out, int max);

/* Copy text with every recognised call span removed (content the user
 * should see); out is always NUL terminated and trimmed. */
void ap_strip_calls(const char *text, char *out, size_t cap);

/* True when text contains the start of a call marker (used to keep a
 * streaming buffer from flickering the markup on screen). */
int ap_has_call_marker(const char *text);

#endif
