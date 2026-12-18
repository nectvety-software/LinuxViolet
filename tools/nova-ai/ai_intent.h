/* ai_intent.h - local intent router for Nova AI's agent mode.
 *
 * The 4B Q2 model shipped on the device is too fragile to follow tool
 * instructions reliably, so the agent routes common OS/device requests
 * (pin, Wi-Fi, files, settings, shell...) with a deterministic
 * Vietnamese/English keyword matcher, then runs the matching tools and
 * composes the answer from their results.  When the model does emit a
 * tool-call marker in its own reply, ai_parse.c handles that too.
 */
#ifndef AI_INTENT_H
#define AI_INTENT_H

#include <stddef.h>

struct ai_intent_call {
	char name[40];      /* tool name from ai_tools.c                     */
	char args[600];     /* JSON object text for the tool arguments       */
	char label[64];     /* short Vietnamese label (for logs / UI)        */
};

/* Route a question to 0..max tool calls. Returns the number of calls. */
int ai_intent_route(const char *question, struct ai_intent_call *out, int max);

/* Lowercase ASCII fold (Vietnamese diacritics removed, words separated by
 * single spaces).  For echo / repetition checks on model replies. */
void ai_text_fold(const char *in, char *out, size_t cap);

#endif
