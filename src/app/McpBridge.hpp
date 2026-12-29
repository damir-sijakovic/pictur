// SPDX-FileCopyrightText: 2026 Damir Sijakovic
// SPDX-License-Identifier: GPL-3.0-only
#pragma once
// `pictur --mcp`: a Model Context Protocol server on stdin/stdout (JSON-RPC, one message a line) that lets Claude
// (or any MCP client) draw in Pictur. It hands each tool call to the running Pictur's remote control
// (app/Remote.hpp), starting `pictur --remote` first when none answers.
//   claude mcp add pictur -- /path/to/pictur --mcp

namespace pictur::mcp {

int Run(); // until stdin closes; the exit code

} // namespace pictur::mcp
