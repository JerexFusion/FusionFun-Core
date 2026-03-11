def can_build(env, platform=None):
    return True


def configure(env):
    env.module_add_dependencies("ai_cli_server", ["websocket"])
