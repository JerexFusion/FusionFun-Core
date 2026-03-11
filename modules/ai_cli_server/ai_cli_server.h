/**************************************************************************/
/*  ai_cli_server.h                                                       */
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
/* without limitation the rights to use, copy, modify, merge, publish,  */
/* distribute, sublicense, and/or sell copies of the Software, and to   */
/* permit persons to whom the Software is furnished to do so, subject to */
/* the following conditions:                                             */
/*                                                                        */
/* The above copyright notice and this permission notice shall be         */
/* included in all copies or substantial portions of the Software.        */
/*                                                                        */
/* THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND,       */
/* EXPRESS OR IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF    */
/* MERCHANTABILITY, FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT.*/
/* IN NO EVENT SHALL THE AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY  */
/* CLAIM, DAMAGES OR OTHER LIABILITY, WHETHER IN AN ACTION OF CONTRACT,  */
/* TORT OR OTHERWISE, ARISING FROM, OUT OF OR IN CONNECTION WITH THE    */
/* SOFTWARE OR THE USE OR OTHER DEALINGS IN THE SOFTWARE.                 */
/**************************************************************************/

#pragma once

#include "scene/main/node.h"

#include <atomic>
#include <thread>
#include <mutex>

// Forward declarations
class TCPServer;
class StreamPeerTCP;
class HTTPClient;

//==============================================================================
// RpcDispatcher - JSON-RPC Request Dispatcher
//==============================================================================

class RpcDispatcher : public Object {
	GDCLASS(RpcDispatcher, Object);

public:
	struct Request {
		int id = 0;
		String method;
		Array params;
		bool is_notification = false;
	};

	struct Response {
		int id = 0;
		Variant result;
		struct Error {
			int code = 0;
			String message;
			Variant data;
		} error;
		bool is_notification = false;
	};

private:
	HashMap<String, Callable> methods;

public:
	void register_method(const String &p_method, const Callable &p_callback);
	void unregister_method(const String &p_method);
	bool has_method(const String &p_method) const;

	Response process_request(const String &p_json);
	Response process_request_dict(const Dictionary &p_request);
	Array process_batch(const String &p_json);

	static String build_response(const Response &p_response);
	static String build_batch_response(const Array &p_responses);
	static String build_error_response(int p_id, int p_code, const String &p_message, const Variant &p_data = Variant());

protected:
	static void _bind_methods();
};

//==============================================================================
// HttpServer - Simple HTTP Server
//==============================================================================

class HttpServer : public Node {
	GDCLASS(HttpServer, Node);

public:
	typedef HTTPClient *(*RequestHandler)(const String &p_method, const String &p_path,
			const Dictionary &p_headers, const String &p_body, void *p_user_data);

private:
	Ref<TCPServer> tcp_server;
	Vector<Ref<StreamPeerTCP>> clients;

	int port = 8765;
	bool running = false;
	std::thread server_thread;
	std::mutex clients_mutex;

	RequestHandler custom_handler = nullptr;
	void *handler_user_data = nullptr;

public:
	void set_port(int p_port) { port = p_port; }
	int get_port() const { return port; }
	bool is_running() const { return running; }

	void set_custom_handler(RequestHandler p_handler, void *p_user_data = nullptr);

	Error start();
	void stop();
	void tick();

protected:
	static void _bind_methods();

private:
	void _server_loop();
	void _process_client(Ref<StreamPeerTCP> p_client);
	String _parse_http_request(const Vector<uint8_t> &p_data, Dictionary &r_headers, String &r_body);
	Vector<uint8_t> _build_http_response(int p_status, const String &p_body,
			const Dictionary &p_headers = Dictionary());
};

//==============================================================================
// WebSocketHandler - WebSocket Server (using Godot's WebSocketServer)
//==============================================================================

class WebSocketHandler : public Node {
	GDCLASS(WebSocketHandler, Node);

public:
	struct ConnectedClient {
		int peer_id = 0;
		String ip;
		uint64_t connected_time = 0;
	};

private:
	// Note: We use a simple implementation that will work with Godot's WebSocket
	// The actual implementation will be in the cpp file
	int port = 8766;
	bool running = false;

	HashMap<int, ConnectedClient> connected_peers;

public:
	void set_port(int p_port) { port = p_port; }
	int get_port() const { return port; }
	bool is_running() const { return running; }

	Error start();
	void stop();

	void broadcast(const String &p_message);
	bool send_to(int p_peer_id, const String &p_message);

	Array get_connected_clients() const;
	int get_client_count() const { return connected_peers.size(); }

protected:
	static void _bind_methods();

private:
	void _on_client_connected(int p_peer_id, const String &p_protocol);
	void _on_client_disconnected(int p_peer_id);
	void _on_message_received(int p_peer_id, const String &p_message);
};

//==============================================================================
// CommandRegistry - Command Registration and Execution
//==============================================================================

class CommandRegistry : public Object {
	GDCLASS(CommandRegistry, Object);

public:
	struct CommandInfo {
		Callable callback;
		String description;
		Array param_names;
		Array param_types;
		bool admin_only = false;
	};

private:
	HashMap<String, CommandInfo> commands;
	HashMap<String, String> categories;

public:
	void register_command(const String &p_name, const Callable &p_callback,
			const String &p_description = "", const Array &p_param_names = Array());

	void unregister_command(const String &p_name);
	bool has_command(const String &p_name) const;

	Variant execute(const String &p_command, const Array &p_params);
	Dictionary get_command_info(const String &p_name) const;
	Array list_commands(const String &p_category = "") const;

	void register_category(const String &p_category, const String &p_description = "");
	Array list_categories() const;

protected:
	static void _bind_methods();
};

//==============================================================================
// AICliServer - Main Server Class
//==============================================================================

class AICliServer : public Node {
	GDCLASS(AICliServer, Node);

public:
	enum class LogLevel {
		DEBUG = 0,
		INFO = 1,
		WARNING = 2,
		ERROR = 3
	};

private:
	// Servers
	Ref<HttpServer> http_server;
	Ref<WebSocketHandler> ws_server;
	Ref<RpcDispatcher> rpc_dispatcher;
	Ref<CommandRegistry> command_registry;

	// Configuration
	int http_port = 8765;
	int ws_port = 8766;
	String api_key;
	bool _running = false;

	// Statistics
	std::atomic<uint64_t> request_count{0};
	std::atomic<uint64_t> error_count{0};

	// Event signals
signal<void(String method, Array params)> command_received;
signal<void(Variant result)> command_completed;
signal<void(int error_code, String message)> error_occurred;
signal<void(String message, LogLevel level)> log_message;

public:
	AICliServer();
	~AICliServer();

	// Configuration
	void set_http_port(int p_port) { http_port = p_port; }
	int get_http_port() const { return http_port; }

	void set_ws_port(int p_port) { ws_port = p_port; }
	int get_ws_port() const { return ws_port; }

	void set_api_key(const String &p_key) { api_key = p_key; }
	String get_api_key() const { return api_key; }

	// Server lifecycle
	Error start();
	void stop();
	bool is_running() const { return _running; }

	// Command registration helpers
	void register_all_commands();

	// Statistics
	uint64_t get_request_count() const { return request_count.load(); }
	uint64_t get_error_count() const { return error_count.load(); }

	// Manual trigger
	void trigger_log_poll();

protected:
	static void _bind_methods();
	void _notification(int p_what);

private:
	void _setup_routes();
	void _register_module_commands();

	// HTTP handlers
	HTTPClient *_handle_http_request(const String &p_method, const String &p_path,
			const Dictionary &p_headers, const String &p_body);

	// Scene commands
	Variant _cmd_scene_open(const Array &p_params);
	Variant _cmd_scene_save(const Array &p_params);
	Variant _cmd_scene_new(const Array &p_params);
	Variant _cmd_scene_list_open(const Array &p_params);
	Variant _cmd_scene_close(const Array &p_params);

	// Node commands
	Variant _cmd_node_create(const Array &p_params);
	Variant _cmd_node_delete(const Array &p_params);
	Variant _cmd_node_get(const Array &p_params);
	Variant _cmd_node_set(const Array &p_params);
	Variant _cmd_node_list_children(const Array &p_params);
	Variant _cmd_node_get_tree(const Array &p_params);
	Variant _cmd_node_find(const Array &p_params);
	Variant _cmd_node_duplicate(const Array &p_params);

	// Animation commands
	Variant _cmd_animation_add(const Array &p_params);
	Variant _cmd_animation_remove(const Array &p_params);
	Variant _cmd_animation_add_track(const Array &p_params);
	Variant _cmd_animation_add_key(const Array &p_params);
	Variant _cmd_animation_play(const Array &p_params);
	Variant _cmd_animation_stop(const Array &p_params);
	Variant _cmd_animation_list(const Array &p_params);
	Variant _cmd_animation_set_loop(const Array &p_params);

	// Runtime commands
	Variant _cmd_runtime_start(const Array &p_params);
	Variant _cmd_runtime_stop(const Array &p_params);
	Variant _cmd_runtime_pause(const Array &p_params);
	Variant _cmd_runtime_resume(const Array &p_params);
	Variant _cmd_runtime_step(const Array &p_params);
	Variant _cmd_runtime_is_playing(const Array &p_params);

	// Debug commands
	Variant _cmd_debug_breakpoint_set(const Array &p_params);
	Variant _cmd_debug_breakpoint_remove(const Array &p_params);
	Variant _cmd_debug_breakpoint_list(const Array &p_params);
	Variant _cmd_debug_inspect(const Array &p_params);
	Variant _cmd_debug_evaluate(const Array &p_params);
	Variant _cmd_debug_get_stack(const Array &p_params);

	// Log commands
	Variant _cmd_logs_query(const Array &p_params);
	Variant _cmd_logs_clear(const Array &p_params);
	Variant _cmd_logs_get_stats(const Array &p_params);

	// Project commands
	Variant _cmd_project_get_info(const Array &p_params);
	Variant _cmd_project_get_setting(const Array &p_params);
	Variant _cmd_project_set_setting(const Array &p_params);
	Variant _cmd_project_list_settings(const Array &p_params);

	// File system commands
	Variant _cmd_fs_list(const Array &p_params);
	Variant _cmd_fs_read(const Array &p_params);
	Variant _cmd_fs_write(const Array &p_params);
	Variant _cmd_fs_exists(const Array &p_params);
	Variant _cmd_fs_mkdir(const Array &p_params);
	Variant _cmd_fs_remove(const Array &p_params);

	// Utility commands
	Variant _cmd_util_generate_uuid(const Array &p_params);
	Variant _cmd_util_validate_scene(const Array &p_params);
	Variant _cmd_system_info(const Array &p_params);
	Variant _cmd_help(const Array &p_params);

	// Helper methods
	Variant _parse_value_string(const String &p_str, const String &p_expected_type);
	String _format_variant(const Variant &p_value);
	Dictionary _node_to_dict(class Node *p_node, int p_depth = 0, int p_max_depth = 10);
};

//============================================================================
// LogBridge - Log Capture and Management
//============================================================================

class LogBridge : public Node {
	GDCLASS(LogBridge, Node);

public:
	struct LogEntry {
		uint64_t timestamp;
		int level; // 0=debug, 1=info, 2=warning, 3=error
		String message;
		String source;
		int line = 0;
	};

private:
	Vector<LogEntry> log_buffer;
	int max_buffer_size = 10000;
	int buffer_index = 0;

	int error_count = 0;
	int warning_count = 0;
	int info_count = 0;
	int debug_count = 0;

	std::mutex log_mutex;

public:
	void initialize();
	void deinitialize();

	void add_log(int p_level, const String &p_message, const String &p_source = "", int p_line = 0);

	Array query_logs(int p_min_level = 0, uint64_t p_since = 0, int p_limit = 100);
	Array get_errors(int p_limit = 100);
	Array get_warnings(int p_limit = 100);
	void clear_logs();

	int get_error_count() const { return error_count; }
	int get_warning_count() const { return warning_count; }
	Dictionary get_stats() const;

protected:
	static void _bind_methods();

private:
	void _on_print_handler(const String &p_message, int p_type);
};

//============================================================================
// RuntimeBridge - Game Runtime Control
//============================================================================

class RuntimeBridge : public Node {
	GDCLASS(RuntimeBridge, Node);

public:
	enum class DebugState {
		IDLE,
		RUNNING,
		PAUSED,
		STOPPED
	};

private:
	DebugState current_state = DebugState::IDLE;
	String current_scene_path;
	float time_scale = 1.0f;
	int current_frame = 0;

	// Breakpoints
	struct Breakpoint {
		String file;
		int line;
		bool enabled = true;
		String condition;
		int id = 0;
	};
	Vector<Breakpoint> breakpoints;
	int next_breakpoint_id = 1;

	// Scene tree cache for debugging
	Dictionary cached_scene_tree;

public:
	// Runtime control
	Error start_runtime(const String &p_scene_path = "");
	Error stop_runtime();
	Error pause_runtime();
	Error resume_runtime();
	Error step_runtime(int p_frames = 1);

	// State queries
	bool is_running() const { return current_state == DebugState::RUNNING; }
	bool is_paused() const { return current_state == DebugState::PAUSED; }
	String get_current_scene() const { return current_scene_path; }
	DebugState get_state() const { return current_state; }

	// Time control
	void set_time_scale(float p_scale) { time_scale = p_scale; }
	float get_time_scale() const { return time_scale; }

	// Breakpoint management
	int add_breakpoint(const String &p_file, int p_line, const String &p_condition = "");
	Error remove_breakpoint(int p_id);
	Error toggle_breakpoint(int p_id);
	Array list_breakpoints() const;
	void clear_breakpoints();

	// Runtime inspection
	Dictionary get_scene_tree();
	Dictionary get_node_state(const String &p_path);
	Variant evaluate_expression(const String &p_expression, const String &p_context_path = "");
	Array get_call_stack();

	// Signals
signal<void(DebugState)> state_changed;
signal<void(String file, int line, String condition)> breakpoint_hit;
signal<void(String message)> runtime_error;

protected:
	static void _bind_methods();

private:
	void _on_scene_tree_process();
	void _apply_breakpoints();
};

//============================================================================
// SceneBridge - Scene and Node Management
//============================================================================

class SceneBridge : public Node {
	GDCLASS(SceneBridge, Node);

private:
	String current_scene_path;
	class Node *edited_root = nullptr;
	bool scene_modified = false;

public:
	// Scene operations
	Error open_scene(const String &p_path);
	Error create_new_scene(const String &p_root_type = "Node");
	Error save_scene(const String &p_path = "");
	Error close_scene();
	bool has_unsaved_changes() const { return scene_modified; }

	// Node operations
	class NodePath parse_node_path(const String &p_path);
	class Node *resolve_node(const String &p_path);

	Error create_node(const String &p_parent_path, const String &p_type, const String &p_name);
	Error delete_node(const String &p_path);
	Error duplicate_node(const String &p_path, const String &p_new_name);

	// Property operations
	Error set_node_property(const String &p_path, const String &p_property, const Variant &p_value);
	Variant get_node_property(const String &p_path, const String &p_property);
	Array get_node_properties(const String &p_path);

	// Query operations
	Array get_children(const String &p_path, bool p_recursive = false);
	Array find_nodes(const String &p_pattern, const String &p_root = "");

	// Serialization
	Dictionary serialize_tree(class Node *p_root = nullptr);
	Dictionary serialize_node(class Node *p_node, int p_depth = 0, int p_max_depth = 10);

	// Current state
	String get_current_scene_path() const { return current_scene_path; }
	class Node *get_edited_root() const { return edited_root; }
	Array get_open_scenes() const;

protected:
	static void _bind_methods();

private:
	void _on_scene_changed();
	void _mark_modified();
};

//============================================================================
// AnimationBridge - Animation System Management
//============================================================================

class AnimationBridge : public Node {
	GDCLASS(AnimationBridge, Node);

private:
	HashMap<String, class AnimationPlayer *> animation_players;
	HashMap<String, class AnimationTree *> animation_trees;

public:
	// AnimationPlayer operations
	class AnimationPlayer *find_animation_player(const String &p_path);
	Array list_animation_players();

	// Animation operations
	Error add_animation(const String &p_player_path, const String &p_anim_name);
	Error remove_animation(const String &p_player_path, const String &p_anim_name);
	Array list_animations(const String &p_player_path);

	// Track operations
	String add_track(const String &p_player_path, const String &p_anim_name,
			const String &p_track_type, const String &p_node_path, const String &p_property);
	Error remove_track(const String &p_player_path, const String &p_anim_name, const String &p_track_path);

	// Key operations
	Error add_key(const String &p_player_path, const String &p_anim_name,
			const String &p_track_path, double p_time, const Variant &p_value);
	Error remove_key(const String &p_player_path, const String &p_anim_name,
			const String &p_track_path, double p_time);
	Array get_keys(const String &p_player_path, const String &p_anim_name, const String &p_track_path);

	// Playback control
	Error play(const String &p_player_path, const String &p_anim_name = "", bool p_reset = true);
	Error stop(const String &p_player_path);
	Error pause(const String &p_player_path);

	// Animation settings
	Error set_loop(const String &p_player_path, const String &p_anim_name, bool p_enabled);
	Error set_speed(const String &p_player_path, const String &p_anim_name, double p_speed);
	Error set_duration(const String &p_player_path, const String &p_anim_name, double p_duration);

protected:
	static void _bind_methods();

private:
	class Animation *_get_animation(class AnimationPlayer *p_player, const String &p_anim_name);
	String _get_track_path(const String &p_node_path, const String &p_property);
};

//============================================================================
// Type Declarations for Godot
//============================================================================

// Declare the module types
class EditorInterface;
class ProjectSettings;
class SceneTree;
class FileAccess;
