/*
	MCP API: the tools of the assistant for MCP clients in the network

	POST /mcp takes JSON-RPC messages of the Model Context Protocol over
	the Streamable HTTP transport and answers each with plain JSON, without
	an event stream and without sessions. A client sends the token of the
	assistant settings as bearer token. The tools are those of the OSD
	assistant; they run in the main loop of neutrino.

	Two forms of the protocol are served side by side. Up to 2025-11-25 a
	client begins with initialize. Since 2026-07-28 there is no such
	beginning: every request names its version and what the client can do
	in _meta, repeats version, method and tool name in headers, and
	server/discover tells what the server offers.

	License: GPL

	This program is free software; you can redistribute it and/or
	modify it under the terms of the GNU General Public
	License as published by the Free Software Foundation; either
	version 2 of the License, or (at your option) any later version.

	This program is distributed in the hope that it will be useful,
	but WITHOUT ANY WARRANTY; without even the implied warranty of
	MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the GNU
	General Public License for more details.

	You should have received a copy of the GNU General Public License
	along with this program.  If not, see <http://www.gnu.org/licenses/>.
*/

#ifdef HAVE_CONFIG_H
#include <config.h>
#endif

#include "mcpapi.h"
#include "mcpoauth.h"

#include <helper.h>
#include <mod_auth.h>

#include <global.h>
#include <gui/assistant_tools.h>
#include <system/llm_client.h>

#include <set>
#include <string.h>

#define MCP_LATEST_VERSION	"2025-06-18"
#define MCP_TOOL_TIMEOUT	20000
/* what a client may keep: the tools change with the software only */
#define MCP_CACHE_MS		3600000

#define META_VERSION		"io.modelcontextprotocol/protocolVersion"
#define META_CLIENT		"io.modelcontextprotocol/clientCapabilities"
#define META_SERVER		"io.modelcontextprotocol/serverInfo"

/* the versions whose requests stand for themselves, and those that begin
 * with initialize */
static const char *mcp_stateless[] = { "2026-07-28", NULL };
static const char *mcp_versions[] = { "2025-11-25", "2025-06-18", "2025-03-26", NULL };

enum
{
	RPC_PARSE_ERROR = -32700,
	RPC_INVALID_REQUEST = -32600,
	RPC_METHOD_NOT_FOUND = -32601,
	RPC_INVALID_PARAMS = -32602,
	RPC_INTERNAL_ERROR = -32603,
	RPC_HEADER_MISMATCH = -32020,
	RPC_UNSUPPORTED_VERSION = -32022
};

static bool one_of(const std::string &version, const char **versions)
{
	for (; *versions; versions++)
		if (version == *versions)
			return true;
	return false;
}

THandleStatus CMcpAPI::Hook_PrepareResponse(CyhookHandler *hh)
{
	const std::string &url = hh->UrlData["url"];
	bool ours = url == "/mcp" || mcp_oauth::handles(url);
	/* a tunnel or proxy in front of the box reaches MCP and its sign-in only,
	 * never the web interface or the control API */
	if (!ours && mcp_oauth::viaPublicAddress(hh))
	{
		hh->SetError(HTTP_FORBIDDEN);
		return HANDLED_ERROR;
	}
	return ours ? HANDLED_READY : HANDLED_NONE;
}

bool CMcpAPI::enabled(std::string &token)
{
	token = settingsText(g_settings.assistant_box_server_token);
	return g_settings.assistant_box_server;
}

bool CMcpAPI::authorized(CyhookHandler *hh, const std::string &token)
{
	const std::string &given = hh->HeaderList["Authorization"];
	if (given.size() <= 7 || strncasecmp(given.c_str(), "bearer ", 7) != 0)
		return false;
	std::string bearer = given.substr(7);
	/* the token of the settings, or one a client got by signing in */
	return (!token.empty() && equal_secret(bearer, token)) || mcp_oauth::validAccessToken(bearer);
}

/* a page in a browser must not reach the box through a name that points to
 * it (DNS rebinding): an Origin has to name the host that was asked */
bool CMcpAPI::sameOrigin(CyhookHandler *hh)
{
	std::string origin = hh->HeaderList["Origin"];
	if (origin.empty())
		return true;
	size_t scheme = origin.find("://");
	if (scheme != std::string::npos)
		origin = origin.substr(scheme + 3);
	return origin == hh->HeaderList["Host"];
}

void CMcpAPI::reply(CyhookHandler *hh, const Json::Value &id, const Json::Value &result)
{
	Json::Value out(Json::objectValue);
	out["jsonrpc"] = "2.0";
	out["id"] = id;
	out["result"] = result;
	hh->SetHeader(HTTP_OK, "application/json");
	hh->addResult(json_compact(out));
}

void CMcpAPI::error(CyhookHandler *hh, const Json::Value &id, int code, const std::string &message,
		    HttpResponseType status, const Json::Value &data)
{
	Json::Value out(Json::objectValue);
	out["jsonrpc"] = "2.0";
	out["id"] = id;
	out["error"]["code"] = code;
	out["error"]["message"] = message;
	if (!data.isNull())
		out["error"]["data"] = data;
	hh->SetHeader(status, "application/json");
	hh->addResult(json_compact(out));
}

static Json::Value server_info()
{
	Json::Value info(Json::objectValue);
	info["name"] = "neutrino";
	info["version"] = PACKAGE_VERSION;
	return info;
}

static const char *instructions()
{
	return "The tools operate a Neutrino set-top box: what is on, the channel list, "
				 "switching channels, the programme guide, timers for recordings, volume and standby, "
				 "its menus and the HbbTV applications of the channels. "
				 "Times are the local time of the box.\n"
				 "A tool that operates the box answers once the action is through, with the screen it "
				 "left; do not call tv_screen after it and do not wait. "
				 "Somebody may be watching: a key does what the screen makes of it, so give tv_key the "
				 "screen it is meant for with on, a part of the first line tv_screen shows (live, a "
				 "menu's title, HbbTV). Prefer tv_menu, tv_select and tv_zap to keys. "
				 "HbbTV: tv_hbbtv opens the application and answers with its page, tv_key operates it, "
				 "tv_hbbtv with close ends it. A page may fill in after the answer; tv_screen with wait "
				 "answers when the screen has changed. Where a page lists entries, as the media library "
				 "Joyn does, open them with tv_select instead of keys. tv_screenshot shows what words "
				 "do not. "
				 "A question for the viewer at the TV, such as a pairing code, can neither be read nor "
				 "answered; tell the user to answer it there.";
}

Json::Value CMcpAPI::initialize(const Json::Value &params)
{
	std::string asked = json_text(params, "protocolVersion");

	Json::Value result(Json::objectValue);
	result["protocolVersion"] = one_of(asked, mcp_versions) ? asked : MCP_LATEST_VERSION;
	result["capabilities"]["tools"]["listChanged"] = false;
	result["serverInfo"] = server_info();
	result["instructions"] = instructions();
	return result;
}

static Json::Value all_versions()
{
	Json::Value list(Json::arrayValue);
	for (const char **v = mcp_stateless; *v; v++)
		list.append(*v);
	for (const char **v = mcp_versions; *v; v++)
		list.append(*v);
	return list;
}

Json::Value CMcpAPI::discover()
{
	Json::Value result(Json::objectValue);
	result["supportedVersions"] = all_versions();
	result["capabilities"]["tools"]["listChanged"] = false;
	result["instructions"] = instructions();
	return result;
}

/* a header value that is no plain ASCII comes wrapped as base64 */
static std::string header_value(CyhookHandler *hh, const char *name)
{
	std::string value = hh->HeaderList[name];
	if (value.size() > 11 && value.compare(0, 9, "=?base64?") == 0 && value.compare(value.size() - 2, 2, "?=") == 0)
		value = CmAuth::decodeBase64(value.substr(9, value.size() - 11).c_str());
	return value;
}

/* a request that stands for itself: its version is one of ours and the
 * headers say what the body says, for whatever routes by them */
bool CMcpAPI::stateless(CyhookHandler *hh, const Json::Value &id, const std::string &method, const Json::Value &params)
{
	static const Json::Value none;
	const Json::Value &meta = params.isObject() && params["_meta"].isObject() ? params["_meta"] : none;
	std::string version = json_text(meta, META_VERSION);
	if (version.empty() || !meta[META_CLIENT].isObject())
	{
		error(hh, id, RPC_INVALID_PARAMS, "_meta needs " META_VERSION " and " META_CLIENT, HTTP_BAD_REQUEST);
		return false;
	}
	if (!one_of(version, mcp_stateless))
	{
		Json::Value data(Json::objectValue);
		data["supported"] = all_versions();
		data["requested"] = version;
		error(hh, id, RPC_UNSUPPORTED_VERSION, "Unsupported protocol version", HTTP_BAD_REQUEST, data);
		return false;
	}
	const char *differs = NULL;
	if (header_value(hh, "Mcp-Protocol-Version") != version)
		differs = "MCP-Protocol-Version";
	else if (header_value(hh, "Mcp-Method") != method)
		differs = "Mcp-Method";
	else if (method == "tools/call" && header_value(hh, "Mcp-Name") != json_text(params, "name"))
		differs = "Mcp-Name";
	if (differs)
	{
		error(hh, id, RPC_HEADER_MISMATCH, std::string("Header mismatch: ") + differs + " does not match the body", HTTP_BAD_REQUEST);
		return false;
	}
	return true;
}

/* the tools come from a table fixed at build time, so they are listed once */
static std::vector<llm_tool> list_tools()
{
	std::vector<llm_tool> tools;
	CAssistantTools::list(tools, true);
	return tools;
}

static const std::vector<llm_tool> &all_tools()
{
	static const std::vector<llm_tool> tools = list_tools();
	return tools;
}

static std::set<std::string> list_tool_names()
{
	std::set<std::string> names;
	const std::vector<llm_tool> &tools = all_tools();
	for (size_t i = 0; i < tools.size(); i++)
		names.insert(tools[i].name);
	return names;
}

static bool known_tool(const std::string &name)
{
	static const std::set<std::string> names = list_tool_names();
	return names.count(name) != 0;
}

Json::Value CMcpAPI::toolsList()
{
	const std::vector<llm_tool> &tools = all_tools();
	Json::Value list(Json::arrayValue);
	for (size_t i = 0; i < tools.size(); i++)
	{
		Json::Value tool(Json::objectValue);
		tool["name"] = tools[i].name;
		tool["description"] = tools[i].description;
		tool["inputSchema"] = tools[i].schema;
		list.append(tool);
	}
	Json::Value result(Json::objectValue);
	result["tools"] = list;
	return result;
}

static std::string base64(const std::string &data)
{
	static const char abc[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
	std::string out;
	out.reserve((data.size() + 2) / 3 * 4);
	for (size_t i = 0; i < data.size(); i += 3)
	{
		unsigned n = (unsigned char)data[i] << 16 | (i + 1 < data.size() ? (unsigned char)data[i + 1] << 8 : 0) |
			     (i + 2 < data.size() ? (unsigned char)data[i + 2] : 0);
		out += abc[n >> 18 & 63];
		out += abc[n >> 12 & 63];
		out += i + 1 < data.size() ? abc[n >> 6 & 63] : '=';
		out += i + 2 < data.size() ? abc[n & 63] : '=';
	}
	return out;
}

Json::Value CMcpAPI::toolsCall(const Json::Value &params, int &code, std::string &message)
{
	std::string name = json_text(params, "name");
	if (!known_tool(name))
	{
		code = RPC_INVALID_PARAMS;
		message = "unknown tool " + name;
		return Json::Value();
	}
	Json::Value input = params["arguments"].isObject() ? params["arguments"] : Json::Value(Json::objectValue);

	if (name == "tv_screenshot")
	{
		std::string jpeg;
		Json::Value content(Json::objectValue);
		if (CAssistantTools::screenshot(jpeg))
		{
			content["type"] = "image";
			content["mimeType"] = "image/jpeg";
			content["data"] = base64(jpeg);
		}
		else
		{
			content["type"] = "text";
			content["text"] = "the screen could not be captured; read it with tv_screen";
		}
		Json::Value result(Json::objectValue);
		result["content"].append(content);
		result["isError"] = jpeg.empty();
		return result;
	}

	bool ok = false;
	std::string answer;
	if (!CAssistantTools::run(name, input, MCP_TOOL_TIMEOUT, ok, answer))
	{
		code = RPC_INTERNAL_ERROR;
		message = answer;
		return Json::Value();
	}

	Json::Value text(Json::objectValue);
	text["type"] = "text";
	text["text"] = answer;
	Json::Value result(Json::objectValue);
	result["content"].append(text);
	result["isError"] = !ok;
	return result;
}

THandleStatus CMcpAPI::Hook_SendResponse(CyhookHandler *hh)
{
	const std::string &url = hh->UrlData["url"];
	bool oauth = mcp_oauth::handles(url);
	if (url != "/mcp" && !oauth)
		return HANDLED_NONE;

	std::string token;
	if (!enabled(token))
	{
		hh->SetError(HTTP_NOT_FOUND);
		return HANDLED_READY;
	}
	if (oauth)
	{
		mcp_oauth::respond(hh);
		return HANDLED_READY;
	}
	if (!sameOrigin(hh))
	{
		hh->SetError(HTTP_FORBIDDEN);
		return HANDLED_READY;
	}
	if (!authorized(hh, token))
	{
		hh->HookVarList["WWW-Authenticate"] = "Bearer resource_metadata=\"" + mcp_oauth::baseUrl(hh)
						      + "/.well-known/oauth-protected-resource\"";
		hh->SetError(HTTP_UNAUTHORIZED);
		return HANDLED_READY;
	}
	/* no event stream to open and no session to end */
	if (hh->Method != M_POST)
	{
		hh->SetError(HTTP_METHOD_NOT_ALLOWED);
		return HANDLED_READY;
	}

	Json::Value msg;
	if (!json_parse(hh->Body, msg))
	{
		error(hh, Json::Value(), RPC_PARSE_ERROR, "not JSON", HTTP_BAD_REQUEST);
		return HANDLED_READY;
	}
	if (!msg.isObject() || json_text(msg, "jsonrpc") != "2.0")
	{
		error(hh, Json::Value(), RPC_INVALID_REQUEST, "one JSON-RPC 2.0 message per request", HTTP_BAD_REQUEST);
		return HANDLED_READY;
	}
	/* notifications and answers to the server take no reply */
	if (!msg.isMember("id") || !msg.isMember("method"))
	{
		hh->SetHeader(HTTP_ACCEPTED, "application/json");
		return HANDLED_READY;
	}

	const Json::Value &id = msg["id"];
	const std::string method = json_text(msg, "method");
	const Json::Value &params = msg["params"];
	/* a client of 2025-06-18 and later names its version in the header too,
	 * but only since 2026-07-28 in the request */
	const std::string &said = hh->HeaderList["Mcp-Protocol-Version"];
	bool own = method != "initialize" && ((params.isObject() && params["_meta"].isObject() && params["_meta"].isMember(META_VERSION))
					      || (!said.empty() && !one_of(said, mcp_versions)));
	if (own && !stateless(hh, id, method, params))
		return HANDLED_READY;

	int code = 0;
	std::string message;
	Json::Value result(Json::objectValue);
	if (method == "initialize")
		result = initialize(params);
	else if (method == "ping" && !own)
		result = Json::Value(Json::objectValue);
	else if (method == "server/discover" && own)
		result = discover();
	else if (method == "tools/list")
		result = toolsList();
	else if (method == "tools/call")
		result = toolsCall(params, code, message);
	else
	{
		code = RPC_METHOD_NOT_FOUND;
		message = "no method " + method;
	}
	if (code)
	{
		error(hh, id, code, message, own && code == RPC_METHOD_NOT_FOUND ? HTTP_NOT_FOUND : HTTP_OK);
		return HANDLED_READY;
	}
	if (own)
	{
		result["resultType"] = "complete";
		result["_meta"][META_SERVER] = server_info();
		if (method != "tools/call")
		{
			result["ttlMs"] = MCP_CACHE_MS;
			result["cacheScope"] = "public";
		}
	}
	reply(hh, id, result);
	return HANDLED_READY;
}
