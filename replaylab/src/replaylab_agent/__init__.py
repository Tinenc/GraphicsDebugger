"""ReplayLab's tracked AI AgentHost source."""

# Imported first, before anything can build an HTTP client: a proxy environment containing
# ``[::1]`` or a mixed-case duplicate otherwise breaks model construction outright.
from .proxy_env import normalise_proxy_environment as _normalise_proxy_environment

_normalise_proxy_environment()

from .profiles import Profile, ProfileStore  # noqa: E402

__all__ = ["Profile", "ProfileStore"]
__version__ = "1.46.150"
