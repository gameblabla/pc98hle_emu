#ifndef PC98_HOST_MCP_H
#define PC98_HOST_MCP_H

/* Model Context Protocol server over stdio: newline-delimited JSON-RPC,
   exposing the session's run/step/inspect/patch operations as MCP tools. */

#include "host/session.h"

int mcp_serve(Session *s);

#endif
