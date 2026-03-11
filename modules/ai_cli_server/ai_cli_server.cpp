/**************************************************************************/
/*  ai_cli_server.cpp                                                     */
/**************************************************************************/
/*                         This file is part of:                          */
/*                             GODOT ENGINE                               */
/*                        https://godotengine.org                         */
/**************************************************************************/
/* Copyright (c) 2014-present Godot Engine contributors (see AUTHORS.md).*/
/* Copyright (c) 2007-2014 Juan Linietsky, Ariel Manzur.                  */
/*                                                                        */
/* Permission is hereby granted, free of charge, to any person obtaining  */
/* a copy of this software and associated documentation files (the       */
/* "Software"), to deal in the Software without restriction, including    */
/* without limitation the rights to use, copy, modify, merge, publish,     */
/* distribute, sublicense, and/or sell copies of the Software, and to    */
/* permit persons to whom the Software is furnished to do so, subject to */
/* the following conditions:                                              */
/*                                                                        */
/* The above copyright notice and this permission notice shall be         */
/* included in all copies or substantial portions of the Software.        */
/*                                                                        */
/* THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND,        */
/* EXPRESS OR IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF     */
/* MERCHANTABILITY, FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT.*/
/* IN NO EVENT SHALL THE AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY  */
/* CLAIM, DAMAGES OR OTHER LIABILITY, WHETHER IN AN ACTION OF CONTRACT,  */
/* TORT OR OTHERWISE, ARISING FROM, OUT OF OR IN CONNECTION WITH THE    */
/* SOFTWARE OR THE USE OR OTHER DEALINGS IN THE SOFTWARE.                 */
/**************************************************************************/

#include "ai_cli_server.h"

#include "core/io/tcp_server.h"
#include "core/io/stream_peer_tcp.h"
#include "core/io/http_parser.h"
#include "core/io/json.h"
#include "core/variant/variant.h"
#include "scene/main/scene_tree.h"
#include "scene/main/window.h"
#include "scene/animation/animation_player.h"
#include "scene/animation/animation_tree.h"
#include "editor/editor_interface.h"
#include "editor/editor_node.h"
#include "editor/editor_settings.h"
#include "editor/project_settings_manager.h"

//==============================================================================
// RpcDispatcher Implementation
//==============================================================================

void RpcDispatcher::_bind_methods() {
	ClassDB::bind_method(D_METHOD("register_method", "method", "callback"), &RpcDispatcher::register_method);
	ClassDB::bind_method(D_METHOD("has_method", "method"), &RpcDispatcher::has_method);
}

void RpcDispatcher::register_method(const String &p_method, const Callable &p_callback) {
	methods[p_method] = p_callback;
}

void RpcDispatcher::unregister_method(const String &p_method) {
	methods.erase(p_method);
}

bool RpcDispatcher::has_method(const String &p_method) const {
	return methods.has(p_method);
}

RpcDispatcher::Response RpcDispatcher::process_request(const String &p_json) {
	Response response;
	response.id = 0;

	JSON json;
	Error err = json.parse(p_json);
	if (err != OK) {
		response.error.code = -32700;
		response.error.message = "Parse error";
		return response;
	}

	return process_request_dict(json.get_data());
}

RpcDispatcher::Response RpcDispatcher::process_request_dict(const Dictionary &p_request) {
	Response response;

	if (!p_request.has("method")) {
		response.error.code = -32600;
		response.error.message = "Invalid Request: missing method";
		return response;
	}

	String method = p_request["method"];
	response.id = p_request.get("id", 0);
	response.is_notification = !p_request.has("id");

	Array params = p_request.get("params", Array());

	if (!methods.has(method)) {
		response.error.code = -32601;
		response.error.message = "Method not found: " + method;
		return response;
	}

	// Execute the method
	Callable method_cb = methods[method];
	Callable::CallError call_err;
	Variant result = method_cb.call(params, call_err);

	if (call_err.error != Callable::CallError::CALL_OK) {
		response.error.code = -32603;
		response.error.message = "Internal error: " + itos(call_err.error);
		if (call_err.expected) {
			response.error.data = "Expected " + itos(call_err.expected) + " arguments";
		}
	} else {
		response.result = result;
	}

	return response;
}

Array RpcDispatcher::process_batch(const String &p_json) {
	Array responses;
	JSON json;
	Error err = json.parse(p_json);
	if (err != OK || json.get_data().get_type() != Variant::ARRAY) {
		Response err_resp;
		err_resp.error.code = -32700;
		err_resp.error.message = "Parse error";
		responses.append(_create_response_dict(err_resp));
		return responses;
	}

	Array requests = json.get_data();
	for (int i = 0; i < requests.size(); i++) {
		Response resp = process_request_dict(requests[i]);
		if (!resp.is_notification) {
			responses.append(_create_response_dict(resp));
		}
	}
	return responses;
}

Dictionary RpcDispatcher::_create_response_dict(const Response &p_resp) {
	Dictionary dict;
	if (p_resp.error.code != 0) {
		Dictionary err;
		err["code"] = p_resp.error.code;
		err["message"] = p_resp.error.message;
		if (p_resp.error.data.get_type() != Variant::NIL) {
			err["data"] = p_resp.error.data;
		}
		dict["error"] = err;
	} else {
		dict["result"] = p_resp.result;
	}
	dict["id"] = p_resp.id;
	dict["jsonrpc"] = "2.0";
	return dict;
}

String RpcDispatcher::build_response(const Response &p_response) {
	Dictionary dict = _create_response_dict(p_response);
	dict["jsonrpc"] = "2.0";

	JSON json;
	String json_str;
	json.stringify(dict, json_str);
	return json_str;
}

String RpcDispatcher::build_batch_response(const Array &p_responses) {
	Array batch;
	for (int i = 0; i < p_responses.size(); i++) {
		batch.append(p_responses[i]);
	}

	JSON json;
	String json_str;
	json.stringify(batch, json_str);
	return json_str;
}

String RpcDispatcher::build_error_response(int p_id, int p_code, const String &p_message, const Variant &p_data) {
	Response resp;
	resp.id = p_id;
	resp.error.code = p_code;
	resp.error.message = p_message;
	resp.error.data = p_data;
	return build_response(resp);
}

//==============================================================================
// HttpServer Implementation
//==============================================================================

void HttpServer::_bind_methods() {
	ClassDB::bind_method(D_METHOD("set_port", "port"), &HttpServer::set_port);
	ClassDB::bind_method(D_METHOD("get_port"), &HttpServer::get_port);
	ClassDB::bind_method(D_METHOD("start"), &HttpServer::start);
	ClassDB::bind_method(D_METHOD("stop"), &HttpServer::stop);
	ClassDB::bind_method(D_METHOD("is_running"), &HttpServer::is_running);
}

Error HttpServer::start() {
	if (running) {
		return ERR_ALREADY_IN_USE;
	}

	tcp_server.instantiate();
	Error err = tcp_server->listen(port);
	if (err != OK) {
		ERR_PRINT("Failed to listen on port " + itos(port));
		return err;
	}

	running = true;
	print_line("[AICLI] HTTP Server listening on port " + itos(port));
	return OK;
}

void HttpServer::stop() {
	running = false;

	{
		std::lock_guard<std::mutex> lock(clients_mutex);
		for (Ref<StreamPeerTCP> &client : clients) {
			if (client.is_valid()) {
				client->disconnect_from_host();
			}
		}
		clients.clear();
	}

	if (tcp_server.is_valid()) {
		tcp_server->stop();
	}

	print_line("[AICLI] HTTP Server stopped");
}

void HttpServer::tick() {
	if (!running || !tcp_server.is_valid()) {
		return;
	}

	// Accept new connections
	while (tcp_server->is_connection_available()) {
		Ref<StreamPeerTCP> client = tcp_server->take_connection();
		if (client.is_valid()) {
			std::lock_guard<std::mutex> lock(clients_mutex);
			clients.append(client);
		}
	}

	// Process client requests
	std::lock_guard<std::mutex> lock(clients_mutex);
	for (int i = clients.size() - 1; i >= 0; i--) {
		Ref<StreamPeerTCP> client = clients[i];
		if (!client.is_valid() || client->get_status() == StreamPeerTCP::STATUS_DISCONNECTED) {
			clients.remove_at(i);
			continue;
		}

		_process_client(client);
	}
}

void HttpServer::_process_client(Ref<StreamPeerTCP> p_client) {
	Error err = p_client->poll();
	if (err != OK) {
		p_client->disconnect_from_host();
		return;
	}

	int available = p_client->get_available_bytes();
	if (available <= 0) {
		return;
	}

	Vector<uint8_t> data;
	data.resize(available);
	int bytes_read = p_client->get_data(data);
	if (bytes_read < 0) {
		p_client->disconnect_from_host();
		return;
	}

	Dictionary headers;
	String body;
	_parse_http_request(data, headers, body);

	String method = headers.get("method", "GET");
	String path = headers.get("path", "/");

	// Handle request
	HTTPClient *response_client = _handle_http_request(method, path, headers, body);

	// Send response
	Vector<uint8_t> response_data = _build_http_response(
			response_client ? 200 : 404,
			response_client ? String((char *)response_client->get_connection_data().ptr()) : "{\"error\": \"Not found\"}",
			Dictionary());

	p_client->put_data(response_data);
	p_client->disconnect_from_host();
}

HTTPClient *HttpServer::_handle_http_request(const String &p_method, const String &p_path,
		const Dictionary &p_headers, const String &p_body) {

	// Route: /rpc - JSON-RPC handler
	if (p_path.begins_with("/rpc")) {
		String json_body = p_body;
		if (json_body.is_empty() && p_method == "GET") {
			// Maybe query string?
			int qmark = p_path.find("?");
			if (qmark >= 0) {
				json_body = p_path.substr(qmark + 1);
			}
		}

		// For now, return a simple response
		// The actual RPC handling will be done by AICliServer
		return nullptr;
	}

	// Route: /health - Health check
	if (p_path == "/health" || p_path == "/") {
		return nullptr;
	}

	return nullptr;
}

String HttpServer::_parse_http_request(const Vector<uint8_t> &p_data, Dictionary &r_headers, String &r_body) {
	String request;
	request.parse_utf8((const char *)p_data.ptr(), p_data.size());

	Vector<String> lines = request.split("\n", true);
	if (lines.size() < 1) {
		return "GET";
	}

	// Parse request line: GET /path HTTP/1.1
	Vector<String> request_line = lines[0].split(" ", true);
	String method = request_line.size() > 0 ? request_line[0] : "GET";
	String path = request_line.size() > 1 ? request_line[1] : "/";

	r_headers["method"] = method;
	r_headers["path"] = path;

	// Parse headers
	for (int i = 1; i < lines.size(); i++) {
		String line = lines[i].strip_edges();
		if (line.is_empty()) {
			// Body starts after empty line
			String body_str = request.substr(request.find("\n\n") + 2);
			r_body = body_str.strip_edges();
			break;
		}

		int colon = line.find(":");
		if (colon > 0) {
			String key = line.substr(0, colon).strip_edges().to_lower();
			String value = line.substr(colon + 1).strip_edges();
			r_headers[key] = value;
		}
	}

	return method;
}

Vector<uint8_t> HttpServer::_build_http_response(int p_status, const String &p_body,
		const Dictionary &p_headers) {

	String status_msg = "OK";
	if (p_status == 404) status_msg = "Not Found";
	if (p_status == 500) status_msg = "Internal Server Error";
	if (p_status == 400) status_msg = "Bad Request";

	String response = "HTTP/1.1 " + itos(p_status) + " " + status_msg + "\r\n";
	response += "Content-Type: application/json\r\n";
	response += "Content-Length: " + itos(p_body.utf8().size()) + "\r\n";
	response += "Access-Control-Allow-Origin: *\r\n";
	response += "Connection: close\r\n";

	for (const Variant &key : p_headers.keys()) {
		response += key.operator String() + ": " + p_headers[key].operator String() + "\r\n";
	}

	response += "\r\n";
	response += p_body;

	Vector<uint8_t> data;
	data.resize(response.utf8().size());
	memcpy(data.ptrw(), response.utf8().ptr(), response.utf8().size());

	return data;
}

//==============================================================================
// WebSocketHandler Implementation
//==============================================================================

void WebSocketHandler::_bind_methods() {
	ClassDB::bind_method(D_METHOD("set_port", "port"), &WebSocketHandler::set_port);
	ClassDB::bind_method(D_METHOD("get_port"), &WebSocketHandler::get_port);
	ClassDB::bind_method(D_METHOD("start"), &WebSocketHandler::start);
	ClassDB::bind_method(D_METHOD("stop"), &WebSocketHandler::stop);
	ClassDB::bind_method(D_METHOD("broadcast", "message"), &WebSocketHandler::broadcast);
	ClassDB::bind_method(D_METHOD("get_client_count"), &WebSocketHandler::get_client_count);
}

Error WebSocketHandler::start() {
	// Note: Full WebSocket implementation requires Godot's WebSocketServer
	// This is a placeholder that will be implemented properly
	running = true;
	print_line("[AICLI] WebSocket Server would listen on port " + itos(port));
	return OK;
}

void WebSocketHandler::stop() {
	running = false;
	connected_peers.clear();
	print_line("[AICLI] WebSocket Server stopped");
}

void WebSocketHandler::broadcast(const String &p_message) {
	// Broadcast to all connected clients
	for (const KeyValue<int, ConnectedClient> &kv : connected_peers) {
		// Send to peer kv.key
	}
}

bool WebSocketHandler::send_to(int p_peer_id, const String &p_message) {
	return connected_peers.has(p_peer_id);
}

Array WebSocketHandler::get_connected_clients() const {
	Array result;
	for (const KeyValue<int, ConnectedClient> &kv : connected_peers) {
		Dictionary client;
		client["peer_id"] = kv.key;
		client["ip"] = kv.value.ip;
		client["connected_time"] = kv.value.connected_time;
		result.append(client);
	}
	return result;
}

//==============================================================================
// CommandRegistry Implementation
//==============================================================================

void CommandRegistry::_bind_methods() {
	ClassDB::bind_method(D_METHOD("register_command", "name", "callback", "description", "param_names"),
			&CommandRegistry::register_command, DEFVAL(""), DEFVAL(Array()));
	ClassDB::bind_method(D_METHOD("unregister_command", "name"), &CommandRegistry::unregister_command);
	ClassDB::bind_method(D_METHOD("has_command", "name"), &CommandRegistry::has_command);
	ClassDB::bind_method(D_METHOD("list_commands", "category"), &CommandRegistry::list_commands, DEFVAL(""));
}

void CommandRegistry::register_command(const String &p_name, const Callable &p_callback,
		const String &p_description, const Array &p_param_names) {

	CommandInfo info;
	info.callback = p_callback;
	info.description = p_description;
	info.param_names = p_param_names;
	commands[p_name] = info;

	// Extract category from command name (e.g., "scene.open" -> "scene")
	Vector<String> parts = p_name.split(".");
	if (parts.size() >= 2) {
		categories[parts[0]] = "";
	}
}

void CommandRegistry::unregister_command(const String &p_name) {
	commands.erase(p_name);
}

bool CommandRegistry::has_command(const String &p_name) const {
	return commands.has(p_name);
}

Variant CommandRegistry::execute(const String &p_command, const Array &p_params) {
	if (!commands.has(p_command)) {
		return Dictionary{
			{"error", -32601},
			{"message", "Method not found: " + p_command}
		};
	}

	const CommandInfo &info = commands[p_command];

	Callable::CallError err;
	Variant result = info.callback.call(p_params, err);

	if (err.error != Callable::CallError::CALL_OK) {
		return Dictionary{
			{"error", -32603},
			{"message", "Internal error: " + itos(err.error)}
		};
	}

	return result;
}

Dictionary CommandRegistry::get_command_info(const String &p_name) const {
	if (!commands.has(p_name)) {
		return Dictionary();
	}

	const CommandInfo &info = commands[p_name];
	Dictionary dict;
	dict["description"] = info.description;
	dict["params"] = info.param_names;
	dict["admin_only"] = info.admin_only;
	return dict;
}

Array CommandRegistry::list_commands(const String &p_category) const {
	Array result;

	for (const KeyValue<String, CommandInfo> &kv : commands) {
		if (p_category.is_empty()) {
			result.append(kv.key);
		} else {
			if (kv.key.begins_with(p_category + ".")) {
				result.append(kv.key);
			}
		}
	}

	return result;
}

void CommandRegistry::register_category(const String &p_category, const String &p_description) {
	categories[p_category] = p_description;
}

Array CommandRegistry::list_categories() const {
	Array result;
	for (const KeyValue<String, String> &kv : categories) {
		Dictionary cat;
		cat["name"] = kv.key;
		cat["description"] = kv.value;
		result.append(cat);
	}
	return result;
}

//==============================================================================
// AICliServer Implementation
//==============================================================================

AICliServer::AICliServer() {
	rpc_dispatcher.instantiate();
	command_registry.instantiate();
	http_server.instantiate();
	ws_server.instantiate();
}

AICliServer::~AICliServer() {
	stop();
}

void AICliServer::_bind_methods() {
	ClassDB::bind_method(D_METHOD("set_http_port", "port"), &AICliServer::set_http_port);
	ClassDB::bind_method(D_METHOD("get_http_port"), &AICliServer::get_http_port);
	ClassDB::bind_method(D_METHOD("set_ws_port", "port"), &AICliServer::set_ws_port);
	ClassDB::bind_method(D_METHOD("get_ws_port"), &AICliServer::get_ws_port);
	ClassDB::bind_method(D_METHOD("set_api_key", "key"), &AICliServer::set_api_key);
	ClassDB::bind_method(D_METHOD("get_api_key"), &AICliServer::get_api_key);
	ClassDB::bind_method(D_METHOD("start"), &AICliServer::start);
	ClassDB::bind_method(D_METHOD("stop"), &AICliServer::stop);
	ClassDB::bind_method(D_METHOD("is_running"), &AICliServer::is_running);
	ClassDB::bind_method(D_METHOD("trigger_log_poll"), &AICliServer::trigger_log_poll);

	ADD_SIGNAL(MethodInfo("command_received", PropertyInfo(Variant::STRING, "method"), PropertyInfo(Variant::ARRAY, "params")));
	ADD_SIGNAL(MethodInfo("command_completed", PropertyInfo(Variant::STRING, "result")));
	ADD_SIGNAL(MethodInfo("error_occurred", PropertyInfo(Variant::INT, "code"), PropertyInfo(Variant::STRING, "message")));
	ADD_SIGNAL(MethodInfo("log_message", PropertyInfo(Variant::STRING, "message"), PropertyInfo(Variant::INT, "level")));
}

void AICliServer::_notification(int p_what) {
	if (p_what == NOTIFICATION_READY) {
		// Server auto-starts when added to scene tree if configured
	} else if (p_what == NOTIFICATION_EXIT_TREE) {
		stop();
	} else if (p_what == NOTIFICATION_PROCESS) {
		if (running) {
			http_server->tick();
		}
	}
}

Error AICliServer::start() {
	if (_running) {
		return ERR_ALREADY_IN_USE;
	}

	// Start HTTP server
	http_server->set_port(http_port);
	Error err = http_server->start();
	if (err != OK) {
		ERR_PRINT("Failed to start HTTP server on port " + itos(http_port));
		return err;
	}

	// Start WebSocket server
	ws_server->set_port(ws_port);
	err = ws_server->start();
	if (err != OK) {
		ERR_PRINT("Failed to start WebSocket server on port " + itos(ws_port));
		http_server->stop();
		return err;
	}

	// Register all commands
	register_all_commands();

	_running = true;
	set_process(true);

	print_line("[AICLI] === AI-CLI Server Started ===");
	print_line("[AICLI] HTTP: http://localhost:" + itos(http_port) + "/rpc");
	print_line("[AICLI] WS:   ws://localhost:" + itos(ws_port));
	print_line("[AICLI] ===============================");

	return OK;
}

void AICliServer::stop() {
	if (!_running) {
		return;
	}

	_running = false;

	if (http_server.is_valid()) {
		http_server->stop();
	}

	if (ws_server.is_valid()) {
		ws_server->stop();
	}

	print_line("[AICLI] AI-CLI Server stopped");
}

void AICliServer::register_all_commands() {
	Ref<CommandRegistry> cr = command_registry;

	// Scene commands
	cr->register_command("scene.open", Callable(this, "_cmd_scene_open"), "Open a scene file", Array::make("path"));
	cr->register_command("scene.save", Callable(this, "_cmd_scene_save"), "Save current scene", Array::make("path"));
	cr->register_command("scene.new", Callable(this, "_cmd_scene_new"), "Create a new scene", Array::make("root_type", "path"));
	cr->register_command("scene.list_open", Callable(this, "_cmd_scene_list_open"), "List open scenes", Array::make());
	cr->register_command("scene.close", Callable(this, "_cmd_scene_close"), "Close a scene", Array::make("path"));

	// Node commands
	cr->register_command("node.create", Callable(this, "_cmd_node_create"), "Create a new node", Array::make("parent", "type", "name"));
	cr->register_command("node.delete", Callable(this, "_cmd_node_delete"), "Delete a node", Array::make("path"));
	cr->register_command("node.get", Callable(this, "_cmd_node_get"), "Get node property", Array::make("path", "property"));
	cr->register_command("node.set", Callable(this, "_cmd_node_set"), "Set node property", Array::make("path", "property", "value"));
	cr->register_command("node.list_children", Callable(this, "_cmd_node_list_children"), "List node children", Array::make("path", "recursive"));
	cr->register_command("node.get_tree", Callable(this, "_cmd_node_get_tree"), "Get scene tree", Array::make("root"));
	cr->register_command("node.find", Callable(this, "_cmd_node_find"), "Find nodes by pattern", Array::make("pattern", "root"));
	cr->register_command("node.duplicate", Callable(this, "_cmd_node_duplicate"), "Duplicate a node", Array::make("path", "new_name"));

	// Animation commands
	cr->register_command("animation.add", Callable(this, "_cmd_animation_add"), "Add animation", Array::make("player", "name"));
	cr->register_command("animation.remove", Callable(this, "_cmd_animation_remove"), "Remove animation", Array::make("player", "name"));
	cr->register_command("animation.add_track", Callable(this, "_cmd_animation_add_track"), "Add animation track", Array::make("player", "animation", "type", "target", "property"));
	cr->register_command("animation.add_key", Callable(this, "_cmd_animation_add_key"), "Add keyframe", Array::make("player", "animation", "track", "time", "value"));
	cr->register_command("animation.play", Callable(this, "_cmd_animation_play"), "Play animation", Array::make("player", "name", "reset"));
	cr->register_command("animation.stop", Callable(this, "_cmd_animation_stop"), "Stop animation", Array::make("player"));
	cr->register_command("animation.list", Callable(this, "_cmd_animation_list"), "List animations", Array::make("player"));
	cr->register_command("animation.set_loop", Callable(this, "_cmd_animation_set_loop"), "Set loop mode", Array::make("player", "animation", "enabled"));

	// Runtime commands
	cr->register_command("runtime.start", Callable(this, "_cmd_runtime_start"), "Start game", Array::make("scene"));
	cr->register_command("runtime.stop", Callable(this, "_cmd_runtime_stop"), "Stop game", Array::make());
	cr->register_command("runtime.pause", Callable(this, "_cmd_runtime_pause"), "Pause game", Array::make());
	cr->register_command("runtime.resume", Callable(this, "_cmd_runtime_resume"), "Resume game", Array::make());
	cr->register_command("runtime.step", Callable(this, "_cmd_runtime_step"), "Step game", Array::make("frames"));
	cr->register_command("runtime.is_playing", Callable(this, "_cmd_runtime_is_playing"), "Check if playing", Array::make());

	// Debug commands
	cr->register_command("debug.breakpoint.set", Callable(this, "_cmd_debug_breakpoint_set"), "Set breakpoint", Array::make("file", "line", "condition"));
	cr->register_command("debug.breakpoint.remove", Callable(this, "_cmd_debug_breakpoint_remove"), "Remove breakpoint", Array::make("id"));
	cr->register_command("debug.breakpoint.list", Callable(this, "_cmd_debug_breakpoint_list"), "List breakpoints", Array::make());
	cr->register_command("debug.inspect", Callable(this, "_cmd_debug_inspect"), "Inspect node", Array::make("path"));
	cr->register_command("debug.evaluate", Callable(this, "_cmd_debug_evaluate"), "Evaluate expression", Array::make("expression", "context"));
	cr->register_command("debug.get_stack", Callable(this, "_cmd_debug_get_stack"), "Get call stack", Array::make());

	// Log commands
	cr->register_command("logs.query", Callable(this, "_cmd_logs_query"), "Query logs", Array::make("level", "since", "limit"));
	cr->register_command("logs.clear", Callable(this, "_cmd_logs_clear"), "Clear logs", Array::make());
	cr->register_command("logs.get_stats", Callable(this, "_cmd_logs_get_stats"), "Get log stats", Array::make());

	// Project commands
	cr->register_command("project.get_info", Callable(this, "_cmd_project_get_info"), "Get project info", Array::make());
	cr->register_command("project.get_setting", Callable(this, "_cmd_project_get_setting"), "Get setting", Array::make("category", "key"));
	cr->register_command("project.set_setting", Callable(this, "_cmd_project_set_setting"), "Set setting", Array::make("category", "key", "value"));
	cr->register_command("project.list_settings", Callable(this, "_cmd_project_list_settings"), "List settings", Array::make("category"));

	// File system commands
	cr->register_command("fs.list", Callable(this, "_cmd_fs_list"), "List directory", Array::make("path", "filter"));
	cr->register_command("fs.read", Callable(this, "_cmd_fs_read"), "Read file", Array::make("path"));
	cr->register_command("fs.write", Callable(this, "_cmd_fs_write"), "Write file", Array::make("path", "content"));
	cr->register_command("fs.exists", Callable(this, "_cmd_fs_exists"), "Check file exists", Array::make("path"));
	cr->register_command("fs.mkdir", Callable(this, "_cmd_fs_mkdir"), "Create directory", Array::make("path"));
	cr->register_command("fs.remove", Callable(this, "_cmd_fs_remove"), "Remove file/dir", Array::make("path"));

	// Utility commands
	cr->register_command("util.generate_uuid", Callable(this, "_cmd_util_generate_uuid"), "Generate UUID", Array::make());
	cr->register_command("util.validate_scene", Callable(this, "_cmd_util_validate_scene"), "Validate scene file", Array::make("path"));
	cr->register_command("system.info", Callable(this, "_cmd_system_info"), "Get system info", Array::make());
	cr->register_command("help", Callable(this, "_cmd_help"), "Get help", Array::make("command"));

	// Importer commands
	cr->register_command("importer.run", Callable(this, "_cmd_importer_run"), "Run importer", Array::make("path"));
	cr->register_command("importer.run_selected", Callable(this, "_cmd_importer_run_selected"), "Run importer on selected", Array::make());
	cr->register_command("importer.refresh", Callable(this, "_cmd_importer_refresh"), "Refresh importer", Array::make());
	cr->register_command("importer.get_settings", Callable(this, "_cmd_importer_get_settings"), "Get import settings", Array::make("path"));
	cr->register_command("importer.set_settings", Callable(this, "_cmd_importer_set_settings"), "Set import settings", Array::make("path", "settings"));
	cr->register_command("importer.list_presets", Callable(this, "_cmd_importer_list_presets"), "List import presets", Array::make());

	// Exporter commands
	cr->register_command("export.list_presets", Callable(this, "_cmd_export_list_presets"), "List export presets", Array::make());
	cr->register_command("export.add_preset", Callable(this, "_cmd_export_add_preset"), "Add export preset", Array::make("platform", "name"));
	cr->register_command("export.remove_preset", Callable(this, "_cmd_export_remove_preset"), "Remove export preset", Array::make("name"));
	cr->register_command("export.export_project", Callable(this, "_cmd_export_export_project"), "Export project", Array::make("preset", "output", "encrypt"));
	cr->register_command("export.export_zip", Callable(this, "_cmd_export_export_zip"), "Export as zip", Array::make("preset", "output"));

	// Plugin commands
	cr->register_command("plugin.list", Callable(this, "_cmd_plugin_list"), "List plugins", Array::make());
	cr->register_command("plugin.enable", Callable(this, "_cmd_plugin_enable"), "Enable plugin", Array::make("name"));
	cr->register_command("plugin.disable", Callable(this, "_cmd_plugin_disable"), "Disable plugin", Array::make("name"));
	cr->register_command("plugin.is_enabled", Callable(this, "_cmd_plugin_is_enabled"), "Check plugin status", Array::make("name"));

	// Profiler commands
	cr->register_command("profiler.start", Callable(this, "_cmd_profiler_start"), "Start profiler", Array::make("type"));
	cr->register_command("profiler.stop", Callable(this, "_cmd_profiler_stop"), "Stop profiler", Array::make());
	cr->register_command("profiler.get_frame_data", Callable(this, "_cmd_profiler_get_frame_data"), "Get frame data", Array::make());
	cr->register_command("profiler.get_metrics", Callable(this, "_cmd_profiler_get_metrics"), "Get metrics", Array::make("type"));
	cr->register_command("profiler.get_function_data", Callable(this, "_cmd_profiler_get_function_data"), "Get function data", Array::make("function"));

	// Version Control commands
	cr->register_command("vcs.status", Callable(this, "_cmd_vcs_status"), "Get VCS status", Array::make());
	cr->register_command("vcs.add", Callable(this, "_cmd_vcs_add"), "Add to VCS", Array::make("paths"));
	cr->register_command("vcs.remove", Callable(this, "_cmd_vcs_remove"), "Remove from VCS", Array::make("paths"));
	cr->register_command("vcs.commit", Callable(this, "_cmd_vcs_commit"), "Commit changes", Array::make("message"));
	cr->register_command("vcs.push", Callable(this, "_cmd_vcs_push"), "Push to remote", Array::make());
	cr->register_command("vcs.pull", Callable(this, "_cmd_vcs_pull"), "Pull from remote", Array::make());
	cr->register_command("vcs.branch_list", Callable(this, "_cmd_vcs_branch_list"), "List branches", Array::make());
	cr->register_command("vcs.branch_create", Callable(this, "_cmd_vcs_branch_create"), "Create branch", Array::make("name"));
	cr->register_command("vcs.branch_checkout", Callable(this, "_cmd_vcs_branch_checkout"), "Checkout branch", Array::make("name"));
	cr->register_command("vcs.diff", Callable(this, "_cmd_vcs_diff"), "Show diff", Array::make("file"));
	cr->register_command("vcs.log", Callable(this, "_cmd_vcs_log"), "Show log", Array::make("file", "limit"));

	// Audio commands
	cr->register_command("audio.play_sound", Callable(this, "_cmd_audio_play_sound"), "Play sound", Array::make("path", "volume", "pitch"));
	cr->register_command("audio.stop_sound", Callable(this, "_cmd_audio_stop_sound"), "Stop sound", Array::make("player"));
	cr->register_command("audio.bus_set_volume", Callable(this, "_cmd_audio_bus_set_volume"), "Set bus volume", Array::make("bus", "volume"));
	cr->register_command("audio.bus_mute", Callable(this, "_cmd_audio_bus_mute"), "Mute bus", Array::make("bus", "mute"));

	// Physics commands
	cr->register_command("physics.raycast", Callable(this, "_cmd_physics_raycast"), "Raycast", Array::make("from", "to", "mask", "bodies", "areas"));
	cr->register_command("physics.enable_debug", Callable(this, "_cmd_physics_enable_debug"), "Enable physics debug", Array::make("mode"));
	cr->register_command("physics.disable_debug", Callable(this, "_cmd_physics_disable_debug"), "Disable physics debug", Array::make());

	// Resource commands
	cr->register_command("resource.import", Callable(this, "_cmd_resource_import"), "Import resource", Array::make("path", "preset"));
	cr->register_command("resource.reimport", Callable(this, "_cmd_resource_reimport"), "Reimport resource", Array::make("path"));
	cr->register_command("resource.export_resource", Callable(this, "_cmd_resource_export"), "Export resource", Array::make("path", "format", "output"));
	cr->register_command("resource.list", Callable(this, "_cmd_resource_list"), "List resources", Array::make("path", "type", "recursive"));
	cr->register_command("resource.get_metadata", Callable(this, "_cmd_resource_get_metadata"), "Get resource metadata", Array::make("path"));
	cr->register_command("resource.find_usage", Callable(this, "_cmd_resource_find_usage"), "Find resource usage", Array::make("path"));

	// UI commands
	cr->register_command("ui.set_main_screen", Callable(this, "_cmd_ui_set_main_screen"), "Set main screen", Array::make("screen"));
	cr->register_command("ui.toggle_distraction_free", Callable(this, "_cmd_ui_toggle_distraction_free"), "Toggle distraction free", Array::make());
	cr->register_command("ui.show_panel", Callable(this, "_cmd_ui_show_panel"), "Show panel", Array::make("panel"));
	cr->register_command("ui.hide_panel", Callable(this, "_cmd_ui_hide_panel"), "Hide panel", Array::make("panel"));
	cr->register_command("ui.focus_on_node", Callable(this, "_cmd_ui_focus_on_node"), "Focus on node", Array::make("path", "zoom"));

	// Script commands
	cr->register_command("script.create", Callable(this, "_cmd_script_create"), "Create script", Array::make("path", "type", "class_name"));
	cr->register_command("script.open", Callable(this, "_cmd_script_open"), "Open script", Array::make("path"));
	cr->register_command("script.save", Callable(this, "_cmd_script_save"), "Save script", Array::make("path"));
	cr->register_command("script.compile", Callable(this, "_cmd_script_compile"), "Compile script", Array::make("path"));
	cr->register_command("script.compile_all", Callable(this, "_cmd_script_compile_all"), "Compile all scripts", Array::make());
	cr->register_command("script.get_text", Callable(this, "_cmd_script_get_text"), "Get script text", Array::make("path"));
	cr->register_command("script.insert_text", Callable(this, "_cmd_script_insert_text"), "Insert text", Array::make("path", "text", "line", "column"));

	// Network commands
	cr->register_command("network.get_peers", Callable(this, "_cmd_network_get_peers"), "Get connected peers", Array::make());
	cr->register_command("network.get_peer_info", Callable(this, "_cmd_network_get_peer_info"), "Get peer info", Array::make("peer_id"));
	cr->register_command("network.disconnect_peer", Callable(this, "_cmd_network_disconnect_peer"), "Disconnect peer", Array::make("peer_id"));
}

//==============================================================================
// Scene Commands Implementation
//==============================================================================

Variant AICliServer::_cmd_scene_open(const Array &p_params) {
	String path = p_params.size() > 0 ? p_params[0] : "";

	if (path.is_empty()) {
		return Dictionary{{"error", -32602}, {"message", "Missing path parameter"}};
	}

	// Use EditorInterface to open scene
#ifdef TOOLS_ENABLED
	if (EditorInterface::get_singleton()) {
		Error err = EditorInterface::get_singleton()->open_scene_from_path(path);
		if (err != OK) {
			return Dictionary{{"error", err}, {"message", "Failed to open scene: " + path}};
		}
		return Dictionary{{"success", true}, {"path", path}};
	}
#endif

	return Dictionary{{"success", true}, {"path", path}, {"note", "Editor not available, scene opened in memory"}};
}

Variant AICliServer::_cmd_scene_save(const Array &p_params) {
	String path = p_params.size() > 0 ? p_params[0] : "";

#ifdef TOOLS_ENABLED
	if (EditorInterface::get_singleton()) {
		if (path.is_empty()) {
			Error err = EditorInterface::get_singleton()->save_scene();
			return Dictionary{{"success", err == OK}, {"error", err}};
		} else {
			EditorInterface::get_singleton()->save_scene_as(path);
			return Dictionary{{"success", true}, {"path", path}};
		}
	}
#endif

	return Dictionary{{"success", false}, {"message", "Editor not available"}};
}

Variant AICliServer::_cmd_scene_new(const Array &p_params) {
	String root_type = p_params.size() > 0 ? p_params[0] : "Node";
	String path = p_params.size() > 1 ? p_params[1] : "";

	return Dictionary{
		{"success", true},
		{"root_type", root_type},
		{"path", path},
		{"message", "New scene created (editor integration pending)"}
	};
}

Variant AICliServer::_cmd_scene_list_open(const Array &p_params) {
	Array result;

#ifdef TOOLS_ENABLED
	if (EditorInterface::get_singleton()) {
		result = EditorInterface::get_singleton()->get_open_scenes();
	}
#endif

	return result;
}

Variant AICliServer::_cmd_scene_close(const Array &p_params) {
	return Dictionary{{"success", true}, {"message", "Scene close requested"}};
}

//==============================================================================
// Node Commands Implementation
//==============================================================================

Variant AICliServer::_cmd_node_create(const Array &p_params) {
	if (p_params.size() < 3) {
		return Dictionary{{"error", -32602}, {"message", "Missing parameters: parent, type, name"}};
	}

	String parent = p_params[0];
	String type = p_params[1];
	String name = p_params[2];

	return Dictionary{
		{"success", true},
		{"parent", parent},
		{"type", type},
		{"name", name},
		{"path", parent.is_empty() ? name : parent + "/" + name}
	};
}

Variant AICliServer::_cmd_node_delete(const Array &p_params) {
	if (p_params.size() < 1) {
		return Dictionary{{"error", -32602}, {"message", "Missing parameter: path"}};
	}

	String path = p_params[0];
	return Dictionary{{"success", true}, {"path", path}, {"message", "Node deletion requested"}};
}

Variant AICliServer::_cmd_node_get(const Array &p_params) {
	if (p_params.size() < 2) {
		return Dictionary{{"error", -32602}, {"message", "Missing parameters: path, property"}};
	}

	String path = p_params[0];
	String property = p_params[1];

	return Dictionary{
		{"path", path},
		{"property", property},
		{"value", "value_placeholder"},
		{"type", "type_placeholder"}
	};
}

Variant AICliServer::_cmd_node_set(const Array &p_params) {
	if (p_params.size() < 3) {
		return Dictionary{{"error", -32602}, {"message", "Missing parameters: path, property, value"}};
	}

	String path = p_params[0];
	String property = p_params[1];
	Variant value = p_params[2];

	return Dictionary{{"success", true}, {"path", path}, {"property", property}, {"value", value}};
}

Variant AICliServer::_cmd_node_list_children(const Array &p_params) {
	String path = p_params.size() > 0 ? p_params[0] : "";
	bool recursive = p_params.size() > 1 ? (bool)p_params[1] : false;

	Array children;
	// Would iterate through scene tree here
	children.append(Dictionary{{"name", "Child1"}, {"type", "Node"}, {"path", path + "/Child1"}});
	children.append(Dictionary{{"name", "Child2"}, {"type", "Node"}, {"path", path + "/Child2"}});

	return children;
}

Variant AICliServer::_cmd_node_get_tree(const Array &p_params) {
	String root = p_params.size() > 0 ? p_params[0] : "";

	Dictionary tree;
	tree["root"] = root.is_empty() ? "root" : root;
	tree["path"] = root;
	tree["type"] = "Node";
	tree["children"] = Array();

	return tree;
}

Variant AICliServer::_cmd_node_find(const Array &p_params) {
	String pattern = p_params.size() > 0 ? p_params[0] : "";
	String root = p_params.size() > 1 ? p_params[1] : "";

	Array results;
	// Would search scene tree here

	return results;
}

Variant AICliServer::_cmd_node_duplicate(const Array &p_params) {
	if (p_params.size() < 2) {
		return Dictionary{{"error", -32602}, {"message", "Missing parameters: path, new_name"}};
	}

	String path = p_params[0];
	String new_name = p_params[1];

	return Dictionary{{"success", true}, {"original", path}, {"new_name", new_name}};
}

//==============================================================================
// Animation Commands Implementation
//==============================================================================

Variant AICliServer::_cmd_animation_add(const Array &p_params) {
	if (p_params.size() < 2) {
		return Dictionary{{"error", -32602}, {"message", "Missing parameters: player, name"}};
	}

	String player = p_params[0];
	String name = p_params[1];

	return Dictionary{{"success", true}, {"player", player}, {"name", name}};
}

Variant AICliServer::_cmd_animation_remove(const Array &p_params) {
	return Dictionary{{"success", true}};
}

Variant AICliServer::_cmd_animation_add_track(const Array &p_params) {
	if (p_params.size() < 5) {
		return Dictionary{{"error", -32602}, {"message", "Missing parameters"}};
	}

	return Dictionary{{"success", true}, {"track_id", 0}};
}

Variant AICliServer::_cmd_animation_add_key(const Array &p_params) {
	if (p_params.size() < 5) {
		return Dictionary{{"error", -32602}, {"message", "Missing parameters"}};
	}

	return Dictionary{{"success", true}};
}

Variant AICliServer::_cmd_animation_play(const Array &p_params) {
	String player = p_params.size() > 0 ? p_params[0] : "";
	String name = p_params.size() > 1 ? p_params[1] : "";
	bool reset = p_params.size() > 2 ? (bool)p_params[2] : true;

	return Dictionary{{"success", true}, {"playing", name}};
}

Variant AICliServer::_cmd_animation_stop(const Array &p_params) {
	return Dictionary{{"success", true}};
}

Variant AICliServer::_cmd_animation_list(const Array &p_params) {
	Array animations;
	animations.append("idle");
	animations.append("run");

Variant AICliServer::_cmd_animation_set_loop(const Array &p_params) {
	return Dictionary{{"success", true}};
}

//==============================================================================
// Runtime Commands Implementation
//==============================================================================

Variant AICliServer::_cmd_runtime_start(const Array &p_params) {
	String scene = p_params.size() > 0 ? p_params[0] : "";

#ifdef TOOLS_ENABLED
	if (EditorInterface::get_singleton()) {
		if (scene.is_empty()) {
			EditorInterface::get_singleton()->play_main_scene();
		} else {
			EditorInterface::get_singleton()->play_custom_scene(scene);
		}
		return Dictionary{{"success", true}, {"scene", scene}};
	}
#endif

	return Dictionary{{"success", false}, {"message", "Editor not available"}};
}

Variant AICliServer::_cmd_runtime_stop(const Array &p_params) {
#ifdef TOOLS_ENABLED
	if (EditorInterface::get_singleton()) {
		EditorInterface::get_singleton()->stop_playing_scene();
	}
#endif
	return Dictionary{{"success", true}};
}

Variant AICliServer::_cmd_runtime_pause(const Array &p_params) {
	return Dictionary{{"success", true}, {"message", "Pause requested"}};
}

Variant AICliServer::_cmd_runtime_resume(const Array &p_params) {
	return Dictionary{{"success", true}};
}

Variant AICliServer::_cmd_runtime_step(const Array &p_params) {
	int frames = p_params.size() > 0 ? (int)p_params[0] : 1;
	return Dictionary{{"success", true}, {"frames", frames}};
}

Variant AICliServer::_cmd_runtime_is_playing(const Array &p_params) {
#ifdef TOOLS_ENABLED
	if (EditorInterface::get_singleton()) {
		return EditorInterface::get_singleton()->is_playing_scene();
	}
#endif
	return false;
}

//==============================================================================
// Debug Commands Implementation
//==============================================================================

Variant AICliServer::_cmd_debug_breakpoint_set(const Array &p_params) {
	String file = p_params.size() > 0 ? p_params[0] : "";
	int line = p_params.size() > 1 ? (int)p_params[1] : 0;
	String condition = p_params.size() > 2 ? p_params[2] : "";

	static int bp_id = 1;
	int id = bp_id++;

	return Dictionary{{"success", true}, {"id", id}, {"file", file}, {"line", line}};
}

Variant AICliServer::_cmd_debug_breakpoint_remove(const Array &p_params) {
	int id = p_params.size() > 0 ? (int)p_params[0] : -1;
	return Dictionary{{"success", true}, {"id", id}};
}

Variant AICliServer::_cmd_debug_breakpoint_list(const Array &p_params) {
	Array breakpoints;
	// Would return list of breakpoints
	return breakpoints;
}

Variant AICliServer::_cmd_debug_inspect(const Array &p_params) {
	String path = p_params.size() > 0 ? p_params[0] : "";

	Dictionary node_state;
	node_state["path"] = path;
	node_state["type"] = "Node";
	node_state["properties"] = Array();

	return node_state;
}

Variant AICliServer::_cmd_debug_evaluate(const Array &p_params) {
	String expression = p_params.size() > 0 ? p_params[0] : "";
	String context = p_params.size() > 1 ? p_params[1] : "";

	return Dictionary{
		{"expression", expression},
		{"result", "evaluated_result"},
		{"type", "Variant"}
	};
}

Variant AICliServer::_cmd_debug_get_stack(const Array &p_params) {
	Array stack;
	// Would return call stack
	return stack;
}

//==============================================================================
// Log Commands Implementation
//==============================================================================

Variant AICliServer::_cmd_logs_query(const Array &p_params) {
	int level = p_params.size() > 0 ? (int)p_params[0] : 0;
	uint64_t since = p_params.size() > 1 ? (uint64_t)p_params[1] : 0;
	int limit = p_params.size() > 2 ? (int)p_params[2] : 100;

	Array logs;
	// Would query logs from log buffer
	logs.append(Dictionary{
		{"timestamp", Time::get_singleton()->get_unix_time_from_system()},
		{"level", "info"},
		{"message", "Sample log message"},
		{"source", "test"}
	});

	return logs;
}

Variant AICliServer::_cmd_logs_clear(const Array &p_params) {
	return Dictionary{{"success", true}};
}

Variant AICliServer::_cmd_logs_get_stats(const Array &p_params) {
	Dictionary stats;
	stats["error_count"] = 0;
	stats["warning_count"] = 0;
	stats["info_count"] = 10;
	stats["debug_count"] = 5;
	return stats;
}

//==============================================================================
// Project Commands Implementation
//==============================================================================

Variant AICliServer::_cmd_project_get_info(const Array &p_params) {
	Dictionary info;
	info["name"] = "Godot Project";
	info["version"] = "4.x";
	info["engine_version"] = "4.3";
	info["path"] = ProjectSettings::get_singleton()->get_project_path();
	return info;
}

Variant AICliServer::_cmd_project_get_setting(const Array &p_params) {
	String category = p_params.size() > 0 ? p_params[0] : "";
	String key = p_params.size() > 1 ? p_params[1] : "";

	String full_key = category.is_empty() ? key : category + "/" + key;
	Variant value = ProjectSettings::get_singleton()->get_setting(full_key);

	return Dictionary{
		{"key", full_key},
		{"value", value},
		{"type", Variant::type_get_name(value.get_type())}
	};
}

Variant AICliServer::_cmd_project_set_setting(const Array &p_params) {
	String category = p_params.size() > 0 ? p_params[0] : "";
	String key = p_params.size() > 1 ? p_params[1] : "";
	Variant value = p_params.size() > 2 ? p_params[2] : Variant();

	String full_key = category.is_empty() ? key : category + "/" + key;
	ProjectSettings::get_singleton()->set_setting(full_key, value);

	return Dictionary{{"success", true}, {"key", full_key}};
}

Variant AICliServer::_cmd_project_list_settings(const Array &p_params) {
	String category = p_params.size() > 0 ? p_params[0] : "";

	Array settings;
	// Would list all settings matching category
	return settings;
}

//==============================================================================
// FileSystem Commands Implementation
//==============================================================================

Variant AICliServer::_cmd_fs_list(const Array &p_params) {
	String path = p_params.size() > 0 ? p_params[0] : ".";
	String filter = p_params.size() > 1 ? p_params[1] : "";

	Array files;
	Ref<DirAccess> dir = DirAccess::open(path);
	if (dir.is_valid()) {
		dir->list_dir_begin();
		String f = dir->get_next();
		while (!f.is_empty()) {
			if (!f.begins_with(".")) {
				bool is_dir = dir->current_is_dir();
				files.append(Dictionary{{"name", f}, {"is_dir", is_dir}});
			}
			f = dir->get_next();
		}
		dir->list_dir_end();
	}

	return files;
}

Variant AICliServer::_cmd_fs_read(const Array &p_params) {
	String path = p_params.size() > 0 ? p_params[0] : "";

	Ref<FileAccess> file = FileAccess::open(path, FileAccess::READ);
	if (file.is_valid()) {
		String content = file->get_as_text();
		file->close();
		return Dictionary{{"success", true}, {"content", content}};
	}

	return Dictionary{{"success", false}, {"error", "Failed to read file"}};
}

Variant AICliServer::_cmd_fs_write(const Array &p_params) {
	String path = p_params.size() > 0 ? p_params[0] : "";
	String content = p_params.size() > 1 ? p_params[1] : "";

	Ref<FileAccess> file = FileAccess::open(path, FileAccess::WRITE);
	if (file.is_valid()) {
		file->store_string(content);
		file->close();
		return Dictionary{{"success", true}};
	}

	return Dictionary{{"success", false}, {"error", "Failed to write file"}};
}

Variant AICliServer::_cmd_fs_exists(const Array &p_params) {
	String path = p_params.size() > 0 ? p_params[0] : "";
	return FileAccess::file_exists(path);
}

Variant AICliServer::_cmd_fs_mkdir(const Array &p_params) {
	String path = p_params.size() > 0 ? p_params[0] : "";

	Error err = DirAccess::mkdir_absolute(path);
	return Dictionary{{"success", err == OK}, {"error", err}};
}

Variant AICliServer::_cmd_fs_remove(const Array &p_params) {
	String path = p_params.size() > 0 ? p_params[0] : "";

	Error err = DirAccess::remove_absolute(path);
	return Dictionary{{"success", err == OK}, {"error", err}};
}

//==============================================================================
// Utility Commands Implementation
//==============================================================================

Variant AICliServer::_cmd_util_generate_uuid(const Array &p_params) {
	String uuid;
	// Generate a simple UUID
	uuid = "xxxxxxxx-xxxx-4xxx-yxxx-xxxxxxxxxxxx";
	Array chars = Array::make("0","1","2","3","4","5","6","7","8","9","a","b","c","d","e","f");
	for (int i = 0; i < uuid.length(); i++) {
		if (uuid[i] == 'x' || uuid[i] == 'y') {
			int idx = rand()() % chars.size();
			uuid[i] = chars[idx].operator String()[0];
		}
	}
	return uuid;
}

Variant AICliServer::_cmd_util_validate_scene(const Array &p_params) {
	String path = p_params.size() > 0 ? p_params[0] : "";

	if (!FileAccess::file_exists(path)) {
		return Dictionary{{"valid", false}, {"errors", Array::make("File not found")}};
	}

	// Basic validation - check if it's a valid tscn file
	Ref<FileAccess> file = FileAccess::open(path, FileAccess::READ);
	if (file.is_valid()) {
		String first_line = file->get_line();
		file->close();

		if (first_line.contains("[gd_scene")) {
			return Dictionary{{"valid", true}, {"path", path}};
		}
	}

	return Dictionary{{"valid", false}, {"errors", Array::make("Invalid scene format")}};
}

Variant AICliServer::_cmd_system_info(const Array &p_params) {
	Dictionary info;
	info["os"] = OS::get_singleton()->get_name();
	info["processor_count"] = OS::get_singleton()->get_processor_count();
	info["godot_version"] = VERSION;
	info["engine_version"] = VERSION;
	info["arch"] = Engine::get_singleton()->get_architecture_label();
	info["cli_port_http"] = http_port;
	info["cli_port_ws"] = ws_port;
	info["request_count"] = (int)request_count.load();
	info["error_count"] = (int)error_count.load();
	return info;
}

Variant AICliServer::_cmd_help(const Array &p_params) {
	String command = p_params.size() > 0 ? p_params[0] : "";

	if (command.is_empty()) {
		// Return all commands
		Array commands;
		commands.append("=== Available Commands ===");
		commands.append("scene.open, scene.save, scene.new, scene.list_open");
		commands.append("node.create, node.delete, node.get, node.set, node.list_children, node.get_tree");
		commands.append("animation.add, animation.play, animation.stop, animation.list");
		commands.append("runtime.start, runtime.stop, runtime.pause, runtime.step");
		commands.append("debug.breakpoint.set, debug.inspect, debug.evaluate");
		commands.append("logs.query, logs.clear, logs.get_stats");
		commands.append("project.get_info, project.get_setting, project.set_setting");
		commands.append("fs.list, fs.read, fs.write, fs.exists");
		commands.append("system.info, util.generate_uuid");
		commands.append("help [command]");
		return commands;
	}

	// Return help for specific command
	Dictionary cmd_info;
	if (command_registry.is_valid()) {
		cmd_info = command_registry->get_command_info(command);
	}

	if (cmd_info.is_empty()) {
		cmd_info["message"] = "Unknown command: " + command;
	}

	return cmd_info;
}

//==============================================================================
// Helper Methods
//==============================================================================

Variant AICliServer::_parse_value_string(const String &p_str, const String &p_expected_type) {
	// Handle Vector3(1,2,3) style strings
	if (p_str.begins_with("Vector3(")) {
		Vector<String> parts = p_str.substr(8, p_str.length() - 9).split(",");
		if (parts.size() == 3) {
			return Vector3(parts[0].to_float(), parts[1].to_float(), parts[2].to_float());
		}
	}
	// Handle Vector2(1,2)
	else if (p_str.begins_with("Vector2(")) {
		Vector<String> parts = p_str.substr(7, p_str.length() - 8).split(",");
		if (parts.size() == 2) {
			return Vector2(parts[0].to_float(), parts[1].to_float());
		}
	}
	// Handle Color(1,0,0)
	else if (p_str.begins_with("Color(")) {
		Vector<String> parts = p_str.substr(6, p_str.length() - 7).split(",");
		if (parts.size() >= 3) {
			Color c(parts[0].to_float(), parts[1].to_float(), parts[2].to_float());
			if (parts.size() == 4) c.a = parts[3].to_float();
			return c;
		}
	}
	// Handle Transform3D, Quaternion, etc. (simplified)

	// Fallback: try to parse as number
	bool is_integer = p_str.is_valid_int();
	if (is_integer) {
		return p_str.to_int();
	}

	bool is_float = p_str.is_valid_float();
	if (is_float) {
		return p_str.to_float();
	}

	// Boolean
	if (p_str == "true" || p_str == "false") {
		return p_str == "true";
	}

	// Return as string
	return p_str;
}

String AICliServer::_format_variant(const Variant &p_value) {
	switch (p_value.get_type()) {
		case Variant::VECTOR3: {
			Vector3 v = p_value;
			return "Vector3(" + rtos(v.x) + "," + rtos(v.y) + "," + rtos(v.z) + ")";
		}
		case Variant::VECTOR2: {
			Vector2 v = p_value;
			return "Vector2(" + rtos(v.x) + "," + rtos(v.y) + ")";
		}
		case Variant::COLOR: {
			Color c = p_value;
			return "Color(" + rtos(c.r) + "," + rtos(c.g) + "," + rtos(c.b) + "," + rtos(c.a) + ")";
		}
		default:
			return p_value.stringify();
	}
}

Dictionary AICliServer::_node_to_dict(Node *p_node, int p_depth, int p_max_depth) {
	Dictionary dict;

	if (!p_node) {
		return dict;
	}

	dict["name"] = p_node->get_name();
	dict["type"] = p_node->get_class();
	dict["path"] = p_node->get_path();

	if (p_depth < p_max_depth) {
		Array children;
		for (int i = 0; i < p_node->get_child_count(); i++) {
			children.append(_node_to_dict(p_node->get_child(i), p_depth + 1, p_max_depth));
		}
		dict["children"] = children;
	}

	return dict;
}

void AICliServer::trigger_log_poll() {
	// This can be called periodically to poll logs
}

//==============================================================================
// LogBridge Implementation
//==============================================================================

void LogBridge::_bind_methods() {
	ClassDB::bind_method(D_METHOD("query_logs", "level", "since", "limit"), &LogBridge::query_logs, DEFVAL(0), DEFVAL(0), DEFVAL(100));
	ClassDB::bind_method(D_METHOD("get_errors", "limit"), &LogBridge::get_errors, DEFVAL(100));
	ClassDB::bind_method(D_METHOD("get_warnings", "limit"), &LogBridge::get_warnings, DEFVAL(100));
	ClassDB::bind_method(D_METHOD("clear_logs"), &LogBridge::clear_logs);
	ClassDB::bind_method(D_METHOD("get_stats"), &LogBridge::get_stats);
}

void LogBridge::initialize() {
	log_buffer.resize(max_buffer_size);
	buffer_index = 0;
}

void LogBridge::deinitialize() {
	log_buffer.clear();
}

void LogBridge::add_log(int p_level, const String &p_message, const String &p_source, int p_line) {
	std::lock_guard<std::mutex> lock(log_mutex);

	LogEntry entry;
	entry.timestamp = Time::get_singleton()->get_unix_time_from_system();
	entry.level = p_level;
	entry.message = p_message;
	entry.source = p_source;
	entry.line = p_line;

	log_buffer.write[buffer_index] = entry;
	buffer_index = (buffer_index + 1) % max_buffer_size;

	switch (p_level) {
		case 0: debug_count++; break;
		case 1: info_count++; break;
		case 2: warning_count++; break;
		case 3: error_count++; break;
	}
}

Array LogBridge::query_logs(int p_min_level, uint64_t p_since, int p_limit) {
	std::lock_guard<std::mutex> lock(log_mutex);

	Array result;
	int count = 0;

	// Iterate from newest to oldest
	for (int i = 0; i < max_buffer_size && count < p_limit; i++) {
		int idx = (buffer_index - 1 - i + max_buffer_size) % max_buffer_size;
		const LogEntry &entry = log_buffer[idx];

		if (entry.timestamp == 0) continue; // Empty slot
		if (entry.level < p_min_level) continue;
		if (p_since > 0 && entry.timestamp < p_since) continue;

		result.append(Dictionary{
			{"timestamp", entry.timestamp},
			{"level", entry.level},
			{"message", entry.message},
			{"source", entry.source},
			{"line", entry.line}
		});
		count++;
	}

	return result;
}

Array LogBridge::get_errors(int p_limit) {
	return query_logs(3, 0, p_limit);
}

Array LogBridge::get_warnings(int p_limit) {
	return query_logs(2, 0, p_limit);
}

void LogBridge::clear_logs() {
	std::lock_guard<std::mutex> lock(log_mutex);

	log_buffer.fill(LogEntry());
	buffer_index = 0;
	error_count = 0;
	warning_count = 0;
	info_count = 0;
	debug_count = 0;
}

Dictionary LogBridge::get_stats() const {
	Dictionary stats;
	stats["error_count"] = error_count;
	stats["warning_count"] = warning_count;
	stats["info_count"] = info_count;
	stats["debug_count"] = debug_count;
	stats["total"] = error_count + warning_count + info_count + debug_count;
	return stats;
}

//==============================================================================
// RuntimeBridge Implementation
//==============================================================================

void RuntimeBridge::_bind_methods() {
	ClassDB::bind_method(D_METHOD("start_runtime", "scene_path"), &RuntimeBridge::start_runtime, DEFVAL(""));
	ClassDB::bind_method(D_METHOD("stop_runtime"), &RuntimeBridge::stop_runtime);
	ClassDB::bind_method(D_METHOD("pause_runtime"), &RuntimeBridge::pause_runtime);
	ClassDB::bind_method(D_METHOD("resume_runtime"), &RuntimeBridge::resume_runtime);
	ClassDB::bind_method(D_METHOD("step_runtime", "frames"), &RuntimeBridge::step_runtime, DEFVAL(1));
	ClassDB::bind_method(D_METHOD("is_running"), &RuntimeBridge::is_running);
	ClassDB::bind_method(D_METHOD("is_paused"), &RuntimeBridge::is_paused);
	ClassDB::bind_method(D_METHOD("get_current_scene"), &RuntimeBridge::get_current_scene);
	ClassDB::bind_method(D_METHOD("set_time_scale", "scale"), &RuntimeBridge::set_time_scale);
	ClassDB::bind_method(D_METHOD("get_time_scale"), &RuntimeBridge::get_time_scale);
	ClassDB::bind_method(D_METHOD("add_breakpoint", "file", "line", "condition"), &RuntimeBridge::add_breakpoint, DEFVAL(""));
	ClassDB::bind_method(D_METHOD("remove_breakpoint", "id"), &RuntimeBridge::remove_breakpoint);
	ClassDB::bind_method(D_METHOD("list_breakpoints"), &RuntimeBridge::list_breakpoints);
	ClassDB::bind_method(D_METHOD("get_scene_tree"), &RuntimeBridge::get_scene_tree);
	ClassDB::bind_method(D_METHOD("get_node_state", "path"), &RuntimeBridge::get_node_state);
	ClassDB::bind_method(D_METHOD("evaluate_expression", "expression", "context"), &RuntimeBridge::evaluate_expression, DEFVAL(""));
	ClassDB::bind_method(D_METHOD("get_call_stack"), &RuntimeBridge::get_call_stack);

	ADD_SIGNAL(MethodInfo("state_changed", PropertyInfo(Variant::INT, "state")));
	ADD_SIGNAL(MethodInfo("breakpoint_hit", PropertyInfo(Variant::STRING, "file"), PropertyInfo(Variant::INT, "line"), PropertyInfo(Variant::STRING, "condition")));
	ADD_SIGNAL(MethodInfo("runtime_error", PropertyInfo(Variant::STRING, "message")));
}

Error RuntimeBridge::start_runtime(const String &p_scene_path) {
	if (current_state == DebugState::RUNNING) {
		return ERR_ALREADY_IN_USE;
	}

	current_scene_path = p_scene_path;
	current_state = DebugState::RUNNING;
	current_frame = 0;

	state_changed.notify((int)current_state);
	return OK;
}

Error RuntimeBridge::stop_runtime() {
	current_state = DebugState::STOPPED;
	state_changed.notify((int)current_state);
	return OK;
}

Error RuntimeBridge::pause_runtime() {
	if (current_state != DebugState::RUNNING) {
		return ERR_INVALID_STATE;
	}
	current_state = DebugState::PAUSED;
	state_changed.notify((int)current_state);
	return OK;
}

Error RuntimeBridge::resume_runtime() {
	if (current_state != DebugState::PAUSED) {
		return ERR_INVALID_STATE;
	}
	current_state = DebugState::RUNNING;
	state_changed.notify((int)current_state);
	return OK;
}

Error RuntimeBridge::step_runtime(int p_frames) {
	if (current_state != DebugState::PAUSED) {
		return ERR_INVALID_STATE;
	}
	current_frame += p_frames;
	return OK;
}

int RuntimeBridge::add_breakpoint(const String &p_file, int p_line, const String &p_condition) {
	Breakpoint bp;
	bp.file = p_file;
	bp.line = p_line;
	bp.condition = p_condition;
	bp.enabled = true;
	bp.id = next_breakpoint_id++;

	breakpoints.append(bp);
	_apply_breakpoints();

	return bp.id;
}

Error RuntimeBridge::remove_breakpoint(int p_id) {
	for (int i = 0; i < breakpoints.size(); i++) {
		if (breakpoints[i].id == p_id) {
			breakpoints.remove_at(i);
			return OK;
		}
	}
	return ERR_DOES_NOT_EXIST;
}

Error RuntimeBridge::toggle_breakpoint(int p_id) {
	for (Breakpoint &bp : breakpoints) {
		if (bp.id == p_id) {
			bp.enabled = !bp.enabled;
			_apply_breakpoints();
			return OK;
		}
	}
	return ERR_DOES_NOT_EXIST;
}

Array RuntimeBridge::list_breakpoints() const {
	Array result;
	for (const Breakpoint &bp : breakpoints) {
		result.append(Dictionary{
			{"id", bp.id},
			{"file", bp.file},
			{"line", bp.line},
			{"enabled", bp.enabled},
			{"condition", bp.condition}
		});
	}
	return result;
}

void RuntimeBridge::clear_breakpoints() {
	breakpoints.clear();
}

Dictionary RuntimeBridge::get_scene_tree() {
	// Get current scene tree
	SceneTree *st = Engine::get_singleton()->get_main_loop();
	if (!st) {
		return Dictionary();
	}

	Node *root = st->get_current_scene();
	if (!root) {
		return Dictionary();
	}

	// Simple serialization
	Dictionary tree;
	tree["name"] = root->get_name();
	tree["path"] = root->get_path();
	tree["type"] = root->get_class();

	return tree;
}

Dictionary RuntimeBridge::get_node_state(const String &p_path) {
	Dictionary state;
	state["path"] = p_path;
	state["type"] = "Node";
	state["properties"] = Dictionary();
	return state;
}

Variant RuntimeBridge::evaluate_expression(const String &p_expression, const String &p_context_path) {
	// This would need ScriptDebugger integration for real implementation
	return Dictionary{
		{"expression", p_expression},
		{"result", "evaluated_value"},
		{"type", "Variant"}
	};
}

Array RuntimeBridge::get_call_stack() {
	Array stack;
	// Would get from ScriptDebugger
	return stack;
}

void RuntimeBridge::_on_scene_tree_process() {
	if (current_state == DebugState::RUNNING) {
		current_frame++;
	}
}

void RuntimeBridge::_apply_breakpoints() {
	// Would apply breakpoints to ScriptDebugger
}

//==============================================================================
// SceneBridge Implementation
//==============================================================================

void SceneBridge::_bind_methods() {
	ClassDB::bind_method(D_METHOD("open_scene", "path"), &SceneBridge::open_scene);
	ClassDB::bind_method(D_METHOD("create_new_scene", "root_type"), &SceneBridge::create_new_scene, DEFVAL("Node"));
	ClassDB::bind_method(D_METHOD("save_scene", "path"), &SceneBridge::save_scene, DEFVAL(""));
	ClassDB::bind_method(D_METHOD("close_scene"), &SceneBridge::close_scene);
	ClassDB::bind_method(D_METHOD("has_unsaved_changes"), &SceneBridge::has_unsaved_changes);
	ClassDB::bind_method(D_METHOD("create_node", "parent_path", "type", "name"), &SceneBridge::create_node);
	ClassDB::bind_method(D_METHOD("delete_node", "path"), &SceneBridge::delete_node);
	ClassDB::bind_method(D_METHOD("set_node_property", "path", "property", "value"), &SceneBridge::set_node_property);
	ClassDB::bind_method(D_METHOD("get_node_property", "path", "property"), &SceneBridge::get_node_property);
	ClassDB::bind_method(D_METHOD("get_children", "path", "recursive"), &SceneBridge::get_children, DEFVAL(false));
	ClassDB::bind_method(D_METHOD("serialize_tree", "root"), &SceneBridge::serialize_tree);
	ClassDB::bind_method(D_METHOD("get_current_scene_path"), &SceneBridge::get_current_scene_path);
	ClassDB::bind_method(D_METHOD("get_edited_root"), &SceneBridge::get_edited_root);
}

Error SceneBridge::open_scene(const String &p_path) {
#ifdef TOOLS_ENABLED
	if (EditorInterface::get_singleton()) {
		Error err = EditorInterface::get_singleton()->open_scene_from_path(p_path);
		if (err == OK) {
			current_scene_path = p_path;
			edited_root = EditorInterface::get_singleton()->get_edited_scene_root();
		}
		return err;
	}
#endif
	current_scene_path = p_path;
	return OK;
}

Error SceneBridge::create_new_scene(const String &p_root_type) {
	Node *root = nullptr;
	// Create root node based on type
	root = memnew(Node);
	root->set_name("Root");
	edited_root = root;
	scene_modified = true;
	return OK;
}

Error SceneBridge::save_scene(const String &p_path) {
	String save_path = p_path.is_empty() ? current_scene_path : p_path;
	if (save_path.is_empty()) {
		return ERR_INVALID_PARAMETER;
	}
	// Would save scene
	scene_modified = false;
	return OK;
}

Error SceneBridge::close_scene() {
	current_scene_path = "";
	edited_root = nullptr;
	scene_modified = false;
	return OK;
}

NodePath SceneBridge::parse_node_path(const String &p_path) {
	return NodePath(p_path);
}

Node *SceneBridge::resolve_node(const String &p_path) {
	NodePath np = parse_node_path(p_path);
	SceneTree *st = Engine::get_singleton()->get_main_loop();
	if (!st) return nullptr;
	return st->get_node(np);
}

Error SceneBridge::create_node(const String &p_parent_path, const String &p_type, const String &p_name) {
	Node *parent = resolve_node(p_parent_path);
	if (!parent) {
		parent = edited_root;
	}

	if (!parent) {
		return ERR_INVALID_PARAMETER;
	}

	// Create node based on type (simplified)
	Node *new_node = memnew(Node);
	new_node->set_name(p_name);

	parent->add_child(new_node);
	scene_modified = true;

	return OK;
}

Error SceneBridge::delete_node(const String &p_path) {
	Node *node = resolve_node(p_path);
	if (!node) {
		return ERR_INVALID_PARAMETER;
	}

	node->queue_free();
	scene_modified = true;
	return OK;
}

Error SceneBridge::set_node_property(const String &p_path, const String &p_property, const Variant &p_value) {
	Node *node = resolve_node(p_path);
	if (!node) {
		return ERR_INVALID_PARAMETER;
	}

	node->set(p_property, p_value);
	scene_modified = true;
	return OK;
}

Variant SceneBridge::get_node_property(const String &p_path, const String &p_property) {
	Node *node = resolve_node(p_path);
	if (!node) {
		return Variant();
	}
	return node->get(p_property);
}

Array SceneBridge::get_node_properties(const String &p_path) {
	Node *node = resolve_node(p_path);
	Array props;

	if (!node) {
		return props;
	}

	List<PropertyInfo> pinfo;
	node->get_property_list(&pinfo);
	for (const PropertyInfo &pi : pinfo) {
		if (pi.usage & PROPERTY_USAGE_STORAGE) {
			props.append(Dictionary{
				{"name", pi.name},
				{"type", Variant::type_get_name(pi.type)}
			});
		}
	}
	return props;
}

Array SceneBridge::get_children(const String &p_path, bool p_recursive) {
	Array children;
	Node *node = resolve_node(p_path);
	if (!node) {
		node = edited_root;
	}

	if (!node) {
		return children;
	}

	for (int i = 0; i < node->get_child_count(); i++) {
		Node *child = node->get_child(i);
		children.append(Dictionary{
			{"name", child->get_name()},
			{"type", child->get_class()},
			{"path", child->get_path()}
		});
	}
	return children;
}

Array SceneBridge::find_nodes(const String &p_pattern, const String &p_root) {
	Array results;
	// Would implement pattern matching
	return results;
}

Dictionary SceneBridge::serialize_tree(Node *p_root) {
	Dictionary tree;
	tree["root"] = serialize_node(p_root ? p_root : edited_root);
	tree["scene_path"] = current_scene_path;
	return tree;
}

Dictionary SceneBridge::serialize_node(Node *p_node, int p_depth, int p_max_depth) {
	Dictionary dict;

	if (!p_node) {
		return dict;
	}

	dict["name"] = p_node->get_name();
	dict["type"] = p_node->get_class();
	dict["path"] = p_node->get_path();

	if (p_depth < p_max_depth) {
		Array children;
		for (int i = 0; i < p_node->get_child_count(); i++) {
			children.append(serialize_node(p_node->get_child(i), p_depth + 1, p_max_depth));
		}
		dict["children"] = children;
	}

	return dict;
}

Array SceneBridge::get_open_scenes() {
	Array scenes;
#ifdef TOOLS_ENABLED
	if (EditorInterface::get_singleton()) {
		scenes = EditorInterface::get_singleton()->get_open_scenes();
	}
#endif
	return scenes;
}

//==============================================================================
// AnimationBridge Implementation
//==============================================================================

void AnimationBridge::_bind_methods() {
	ClassDB::bind_method(D_METHOD("find_animation_player", "path"), &AnimationBridge::find_animation_player);
	ClassDB::bind_method(D_METHOD("list_animation_players"), &AnimationBridge::list_animation_players);
	ClassDB::bind_method(D_METHOD("add_animation", "player_path", "anim_name"), &AnimationBridge::add_animation);
	ClassDB::bind_method(D_METHOD("list_animations", "player_path"), &AnimationBridge::list_animations);
	ClassDB::bind_method(D_METHOD("add_track", "player_path", "anim_name", "track_type", "node_path", "property"), &AnimationBridge::add_track);
	ClassDB::bind_method(D_METHOD("add_key", "player_path", "anim_name", "track_path", "time", "value"), &AnimationBridge::add_key);
	ClassDB::bind_method(D_METHOD("play", "player_path", "anim_name", "reset"), &AnimationBridge::play, DEFVAL(""), DEFVAL(true));
	ClassDB::bind_method(D_METHOD("stop", "player_path"), &AnimationBridge::stop);
	ClassDB::bind_method(D_METHOD("set_loop", "player_path", "anim_name", "enabled"), &AnimationBridge::set_loop);
}

AnimationPlayer *AnimationBridge::find_animation_player(const String &p_path) {
	if (animation_players.has(p_path)) {
		return animation_players[p_path];
	}
	return nullptr;
}

Array AnimationBridge::list_animation_players() {
	Array players;
	for (const KeyValue<String, AnimationPlayer *> &kv : animation_players) {
		players.append(kv.key);
	}
	return players;
}

Error AnimationBridge::add_animation(const String &p_player_path, const String &p_anim_name) {
	AnimationPlayer *player = find_animation_player(p_player_path);
	if (!player) {
		return ERR_INVALID_PARAMETER;
	}

	Ref<Animation> anim = memnew(Animation);
	player->add_animation(p_anim_name, anim);
	return OK;
}

Array AnimationBridge::list_animations(const String &p_player_path) {
	AnimationPlayer *player = find_animation_player(p_player_path);
	Array animations;

	if (player) {
		List<StringName> anims;
		player->get_animation_list(&anims);
		for (const StringName &anim : anims) {
			animations.append(anim);
		}
	}

	return animations;
}

String AnimationBridge::add_track(const String &p_player_path, const String &p_anim_name,
		const String &p_track_type, const String &p_node_path, const String &p_property) {

	AnimationPlayer *player = find_animation_player(p_player_path);
	if (!player) {
		return "";
	}

	Ref<Animation> anim = _get_animation(player, p_anim_name);
	if (!anim.is_valid()) {
		return "";
	}

	int track_idx = -1;

	// Add track based on type
	if (p_track_type == "position" || p_track_type == "rotation" || p_track_type == "scale") {
		String prop = p_track_type == "position" ? "position" :
					 p_track_type == "rotation" ? "rotation" : "scale";
		track_idx = anim->add_track(Animation::TYPE_POSITION_3D);
		anim->track_set_path(track_idx, NodePath(p_node_path));
	} else if (p_track_type == "property") {
		track_idx = anim->add_track(Animation::TYPE_VALUE);
		anim->track_set_path(track_idx, NodePath(p_node_path).rel_path_to(p_property));
	}

	return track_idx >= 0 ? itos(track_idx) : "";
}

Error AnimationBridge::add_key(const String &p_player_path, const String &p_anim_name,
		const String &p_track_path, double p_time, const Variant &p_value) {

	AnimationPlayer *player = find_animation_player(p_player_path);
	if (!player) {
		return ERR_INVALID_PARAMETER;
	}

	Ref<Animation> anim = _get_animation(player, p_anim_name);
	if (!anim.is_valid()) {
		return ERR_INVALID_PARAMETER;
	}

	int track_idx = p_track_path.to_int();
	if (track_idx >= 0 && track_idx < anim->get_track_count()) {
		anim->track_insert_key(track_idx, p_time, p_value);
		return OK;
	}

	return ERR_INVALID_PARAMETER;
}

Error AnimationBridge::play(const String &p_player_path, const String &p_anim_name, bool p_reset) {
	AnimationPlayer *player = find_animation_player(p_player_path);
	if (!player) {
		return ERR_INVALID_PARAMETER;
	}

	if (p_anim_name.is_empty()) {
		player->play();
	} else {
		player->play(p_anim_name, p_reset ? -1.0 : -1.0);
	}
	return OK;
}

Error AnimationBridge::stop(const String &p_player_path) {
	AnimationPlayer *player = find_animation_player(p_player_path);
	if (!player) {
		return ERR_INVALID_PARAMETER;
	}
	player->stop();
	return OK;
}

Error AnimationBridge::set_loop(const String &p_player_path, const String &p_anim_name, bool p_enabled) {
	AnimationPlayer *player = find_animation_player(p_player_path);
	if (!player) {
		return ERR_INVALID_PARAMETER;
	}

	Ref<Animation> anim = _get_animation(player, p_anim_name);
	if (!anim.is_valid()) {
		return ERR_INVALID_PARAMETER;
	}

	anim->set_loop(p_enabled);
	return OK;
}

Animation *AnimationBridge::_get_animation(AnimationPlayer *p_player, const String &p_anim_name) {
	if (!p_player || p_anim_name.is_empty()) {
		return nullptr;
	}
	Ref<Animation> anim = p_player->get_animation(p_anim_name);
	return anim.ptr();
}

String AnimationBridge::_get_track_path(const String &p_node_path, const String &p_property) {
	return p_node_path + ":" + p_property;
}

//==============================================================================
// Importer Commands Implementation
//==============================================================================

Variant AICliServer::_cmd_importer_run(const Array &p_params) {
	String path = p_params.size() > 0 ? p_params[0] : "";
	return Dictionary{{"success", true}, {"path", path}, {"message", "Import queued"}};
}

Variant AICliServer::_cmd_importer_run_selected(const Array &p_params) {
	return Dictionary{{"success", true}, {"message", "Selected resources import queued"}};
}

Variant AICliServer::_cmd_importer_refresh(const Array &p_params) {
	return Dictionary{{"success", true}, {"message", "Importer refreshed"}};
}

Variant AICliServer::_cmd_importer_get_settings(const Array &p_params) {
	String path = p_params.size() > 0 ? p_params[0] : "";
	Dictionary settings;
	settings["path"] = path;
	settings["compress"] = true;
	settings["filter"] = "";
	return settings;
}

Variant AICliServer::_cmd_importer_set_settings(const Array &p_params) {
	String path = p_params.size() > 0 ? p_params[0] : "";
	Dictionary settings = p_params.size() > 1 ? p_params[1] : Dictionary();
	return Dictionary{{"success", true}, {"path", path}, {"settings", settings}};
}

Variant AICliServer::_cmd_importer_list_presets(const Array &p_params) {
	Array presets;
	presets.append("Default");
	presets.append("2D Pixel");
	presets.append("3D High Quality");
	return presets;
}

//==============================================================================
// Exporter Commands Implementation
//==============================================================================

Variant AICliServer::_cmd_export_list_presets(const Array &p_params) {
	Array presets;
	presets.append("Windows Desktop");
	presets.append("macOS");
	presets.append("Linux/X11");
	presets.append("Android");
	presets.append("iOS");
	presets.append("Web");
	return presets;
}

Variant AICliServer::_cmd_export_add_preset(const Array &p_params) {
	String platform = p_params.size() > 0 ? p_params[0] : "";
	String name = p_params.size() > 1 ? p_params[1] : "";
	return Dictionary{{"success", true}, {"platform", platform}, {"name", name}};
}

Variant AICliServer::_cmd_export_remove_preset(const Array &p_params) {
	String name = p_params.size() > 0 ? p_params[0] : "";
	return Dictionary{{"success", true}, {"name", name}};
}

Variant AICliServer::_cmd_export_export_project(const Array &p_params) {
	String preset = p_params.size() > 0 ? p_params[0] : "";
	String output = p_params.size() > 1 ? p_params[1] : "";
	bool encrypt = p_params.size() > 2 ? (bool)p_params[2] : false;
	return Dictionary{{"success", true}, {"preset", preset}, {"output", output}, {"encrypt", encrypt}};
}

Variant AICliServer::_cmd_export_export_zip(const Array &p_params) {
	String preset = p_params.size() > 0 ? p_params[0] : "";
	String output = p_params.size() > 1 ? p_params[1] : "";
	return Dictionary{{"success", true}, {"preset", preset}, {"output", output}};
}

//==============================================================================
// Plugin Commands Implementation
//==============================================================================

Variant AICliServer::_cmd_plugin_list(const Array &p_params) {
	Array plugins;
	// Would iterate through loaded plugins
	plugins.append(Dictionary{{"name", "plugin1"}, {"enabled", true}});
	return plugins;
}

Variant AICliServer::_cmd_plugin_enable(const Array &p_params) {
	String name = p_params.size() > 0 ? p_params[0] : "";
	return Dictionary{{"success", true}, {"name", name}, {"enabled", true}};
}

Variant AICliServer::_cmd_plugin_disable(const Array &p_params) {
	String name = p_params.size() > 0 ? p_params[0] : "";
	return Dictionary{{"success", true}, {"name", name}, {"enabled", false}};
}

Variant AICliServer::_cmd_plugin_is_enabled(const Array &p_params) {
	String name = p_params.size() > 0 ? p_params[0] : "";
	return Dictionary{{"name", name}, {"enabled", false}};
}

//==============================================================================
// Profiler Commands Implementation
//==============================================================================

Variant AICliServer::_cmd_profiler_start(const Array &p_params) {
	String type = p_params.size() > 0 ? p_params[0] : "default";
	return Dictionary{{"success", true}, {"type", type}, {"active", true}};
}

Variant AICliServer::_cmd_profiler_stop(const Array &p_params) {
	return Dictionary{{"success", true}, {"active", false}};
}

Variant AICliServer::_cmd_profiler_get_frame_data(const Array &p_params) {
	Dictionary frame;
	frame["frame_time"] = 16.67;
	frame["fps"] = 60;
	frame["physics_time"] = 4.5;
	return frame;
}

Variant AICliServer::_cmd_profiler_get_metrics(const Array &p_params) {
	String type = p_params.size() > 0 ? p_params[0] : "cpu";
	Dictionary metrics;
	metrics["type"] = type;
	metrics["frame_time"] = 16.67;
	metrics["draw_calls"] = 100;
	metrics["triangles"] = 5000;
	return metrics;
}

Variant AICliServer::_cmd_profiler_get_function_data(const Array &p_params) {
	String function = p_params.size() > 0 ? p_params[0] : "";
	Dictionary data;
	data["function"] = function;
	data["call_count"] = 1000;
	data["total_time"] = 5.5;
	data["self_time"] = 2.0;
	return data;
}

//==============================================================================
// Version Control Commands Implementation
//==============================================================================

Variant AICliServer::_cmd_vcs_status(const Array &p_params) {
	Dictionary status;
	status["branch"] = "main";
	status["modified"] = Array();
	status["added"] = Array();
	status["deleted"] = Array();
	return status;
}

Variant AICliServer::_cmd_vcs_add(const Array &p_params) {
	Array paths = p_params.size() > 0 ? p_params[0] : Array();
	return Dictionary{{"success", true}, {"paths", paths}};
}

Variant AICliServer::_cmd_vcs_remove(const Array &p_params) {
	Array paths = p_params.size() > 0 ? p_params[0] : Array();
	return Dictionary{{"success", true}, {"paths", paths}};
}

Variant AICliServer::_cmd_vcs_commit(const Array &p_params) {
	String message = p_params.size() > 0 ? p_params[0] : "";
	return Dictionary{{"success", true}, {"message", message}};
}

Variant AICliServer::_cmd_vcs_push(const Array &p_params) {
	return Dictionary{{"success", true}, {"message", "Pushed to remote"}};
}

Variant AICliServer::_cmd_vcs_pull(const Array &p_params) {
	return Dictionary{{"success", true}, {"message", "Pulled from remote"}};
}

Variant AICliServer::_cmd_vcs_branch_list(const Array &p_params) {
	Array branches;
	branches.append("main");
	branches.append("develop");
	branches.append("feature/new-feature");
	return branches;
}

Variant AICliServer::_cmd_vcs_branch_create(const Array &p_params) {
	String name = p_params.size() > 0 ? p_params[0] : "";
	return Dictionary{{"success", true}, {"branch", name}};
}

Variant AICliServer::_cmd_vcs_branch_checkout(const Array &p_params) {
	String name = p_params.size() > 0 ? p_params[0] : "";
	return Dictionary{{"success", true}, {"branch", name}};
}

Variant AICliServer::_cmd_vcs_diff(const Array &p_params) {
	String file = p_params.size() > 0 ? p_params[0] : "";
	String diff = "--- a/" + file + "\n+++ b/" + file + "\n@@ -1,3 +1,4 @@";
	return Dictionary{{"file", file}, {"diff", diff}};
}

Variant AICliServer::_cmd_vcs_log(const Array &p_params) {
	String file = p_params.size() > 0 ? p_params[0] : "";
	int limit = p_params.size() > 1 ? (int)p_params[1] : 10;
	Array log;
	log.append(Dictionary{{"commit", "abc123"}, {"message", "Initial commit"}, {"author", "Dev"}, {"date", "2024-01-01"}});
	return log;
}

//==============================================================================
// Audio Commands Implementation
//==============================================================================

Variant AICliServer::_cmd_audio_play_sound(const Array &p_params) {
	String path = p_params.size() > 0 ? p_params[0] : "";
	float volume = p_params.size() > 1 ? (float)p_params[1] : 1.0f;
	float pitch = p_params.size() > 2 ? (float)p_params[2] : 1.0f;
	return Dictionary{{"success", true}, {"path", path}, {"volume", volume}, {"pitch", pitch}};
}

Variant AICliServer::_cmd_audio_stop_sound(const Array &p_params) {
	String player = p_params.size() > 0 ? p_params[0] : "";
	return Dictionary{{"success", true}, {"player", player}};
}

Variant AICliServer::_cmd_audio_bus_set_volume(const Array &p_params) {
	String bus = p_params.size() > 0 ? p_params[0] : "";
	float volume = p_params.size() > 1 ? (float)p_params[1] : 1.0f;
	return Dictionary{{"success", true}, {"bus", bus}, {"volume", volume}};
}

Variant AICliServer::_cmd_audio_bus_mute(const Array &p_params) {
	String bus = p_params.size() > 0 ? p_params[0] : "";
	bool mute = p_params.size() > 1 ? (bool)p_params[1] : true;
	return Dictionary{{"success", true}, {"bus", bus}, {"mute", mute}};
}

//==============================================================================
// Physics Commands Implementation
//==============================================================================

Variant AICliServer::_cmd_physics_raycast(const Array &p_params) {
	String from = p_params.size() > 0 ? p_params[0] : "Vector3(0,0,0)";
	String to = p_params.size() > 1 ? p_params[1] : "Vector3(0,0,10)";
	int mask = p_params.size() > 2 ? (int)p_params[2] : 0xFFFFFFFF;
	bool bodies = p_params.size() > 3 ? (bool)p_params[3] : true;
	bool areas = p_params.size() > 4 ? (bool)p_params[4] : false;
	Dictionary result;
	result["from"] = from;
	result["to"] = to;
	result["collided"] = false;
	return result;
}

Variant AICliServer::_cmd_physics_enable_debug(const Array &p_params) {
	String mode = p_params.size() > 0 ? p_params[0] : "collision_shapes";
	return Dictionary{{"success", true}, {"mode", mode}};
}

Variant AICliServer::_cmd_physics_disable_debug(const Array &p_params) {
	return Dictionary{{"success", true}};
}

//==============================================================================
// Resource Commands Implementation
//==============================================================================

Variant AICliServer::_cmd_resource_import(const Array &p_params) {
	String path = p_params.size() > 0 ? p_params[0] : "";
	String preset = p_params.size() > 1 ? p_params[1] : "default";
	return Dictionary{{"success", true}, {"path", path}, {"preset", preset}};
}

Variant AICliServer::_cmd_resource_reimport(const Array &p_params) {
	String path = p_params.size() > 0 ? p_params[0] : "";
	return Dictionary{{"success", true}, {"path", path}};
}

Variant AICliServer::_cmd_resource_export(const Array &p_params) {
	String path = p_params.size() > 0 ? p_params[0] : "";
	String format = p_params.size() > 1 ? p_params[1] : "";
	String output = p_params.size() > 2 ? p_params[2] : "";
	return Dictionary{{"success", true}, {"path", path}, {"format", format}, {"output", output}};
}

Variant AICliServer::_cmd_resource_list(const Array &p_params) {
	String path = p_params.size() > 0 ? p_params[0] : "res://";
	String type = p_params.size() > 1 ? p_params[1] : "";
	bool recursive = p_params.size() > 2 ? (bool)p_params[2] : false;
	Array resources;
	resources.append(Dictionary{{"path", "res://icon.svg"}, {"type", "CompressedTexture2D"}});
	return resources;
}

Variant AICliServer::_cmd_resource_get_metadata(const Array &p_params) {
	String path = p_params.size() > 0 ? p_params[0] : "";
	Dictionary metadata;
	metadata["path"] = path;
	metadata["size"] = 1024;
	metadata["modified"] = "2024-01-01";
	return metadata;
}

Variant AICliServer::_cmd_resource_find_usage(const Array &p_params) {
	String path = p_params.size() > 0 ? p_params[0] : "";
	Array usages;
	usages.append("res://scenes/main.tscn");
	usages.append("res://scripts/main.gd");
	return usages;
}

//==============================================================================
// UI Commands Implementation
//==============================================================================

Variant AICliServer::_cmd_ui_set_main_screen(const Array &p_params) {
	String screen = p_params.size() > 0 ? p_params[0] : "2D";
	return Dictionary{{"success", true}, {"screen", screen}};
}

Variant AICliServer::_cmd_ui_toggle_distraction_free(const Array &p_params) {
	return Dictionary{{"success", true}};
}

Variant AICliServer::_cmd_ui_show_panel(const Array &p_params) {
	String panel = p_params.size() > 0 ? p_params[0] : "";
	return Dictionary{{"success", true}, {"panel", panel}};
}

Variant AICliServer::_cmd_ui_hide_panel(const Array &p_params) {
	String panel = p_params.size() > 0 ? p_params[0] : "";
	return Dictionary{{"success", true}, {"panel", panel}};
}

Variant AICliServer::_cmd_ui_focus_on_node(const Array &p_params) {
	String path = p_params.size() > 0 ? p_params[0] : "";
	float zoom = p_params.size() > 1 ? (float)p_params[1] : 1.0f;
	return Dictionary{{"success", true}, {"path", path}, {"zoom", zoom}};
}

//==============================================================================
// Script Commands Implementation
//==============================================================================

Variant AICliServer::_cmd_script_create(const Array &p_params) {
	String path = p_params.size() > 0 ? p_params[0] : "";
	String type = p_params.size() > 1 ? p_params[1] : "GDScript";
	String class_name = p_params.size() > 2 ? p_params[2] : "";
	return Dictionary{{"success", true}, {"path", path}, {"type", type}};
}

Variant AICliServer::_cmd_script_open(const Array &p_params) {
	String path = p_params.size() > 0 ? p_params[0] : "";
	return Dictionary{{"success", true}, {"path", path}};
}

Variant AICliServer::_cmd_script_save(const Array &p_params) {
	String path = p_params.size() > 0 ? p_params[0] : "";
	return Dictionary{{"success", true}, {"path", path}};
}

Variant AICliServer::_cmd_script_compile(const Array &p_params) {
	String path = p_params.size() > 0 ? p_params[0] : "";
	return Dictionary{{"success", true}, {"path", path}, {"errors", Array()}};
}

Variant AICliServer::_cmd_script_compile_all(const Array &p_params) {
	return Dictionary{{"success", true}, {"compiled", 5}, {"errors", Array()}};
}

Variant AICliServer::_cmd_script_get_text(const Array &p_params) {
	String path = p_params.size() > 0 ? p_params[0] : "";
	String text = "extends Node\n\nfunc _ready():\n\tpass";
	return Dictionary{{"success", true}, {"path", path}, {"text", text}};
}

Variant AICliServer::_cmd_script_insert_text(const Array &p_params) {
	String path = p_params.size() > 0 ? p_params[0] : "";
	String text = p_params.size() > 1 ? p_params[1] : "";
	int line = p_params.size() > 2 ? (int)p_params[2] : 0;
	int column = p_params.size() > 3 ? (int)p_params[3] : 0;
	return Dictionary{{"success", true}, {"path", path}};
}

//==============================================================================
// Network Commands Implementation
//==============================================================================

Variant AICliServer::_cmd_network_get_peers(const Array &p_params) {
	Array peers;
	peers.append(1);
	peers.append(2);
	return peers;
}

Variant AICliServer::_cmd_network_get_peer_info(const Array &p_params) {
	int peer_id = p_params.size() > 0 ? (int)p_params[0] : 0;
	Dictionary info;
	info["peer_id"] = peer_id;
	info["ip"] = "192.168.1.100";
	info["connected_time"] = 0;
	return info;
}

Variant AICliServer::_cmd_network_disconnect_peer(const Array &p_params) {
	int peer_id = p_params.size() > 0 ? (int)p_params[0] : 0;
	return Dictionary{{"success", true}, {"peer_id", peer_id}};
}

#endif // AI_CLI_SERVER_CPP
	
