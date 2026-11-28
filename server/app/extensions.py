from flask import current_app
from flask_limiter import Limiter
from flask_limiter.util import get_remote_address

# The default limit is read per request so each app instance uses its own configuration.
limiter = Limiter(key_func=get_remote_address,
                  default_limits=[lambda: current_app.config["API_DEFAULT_LIMIT"]])
