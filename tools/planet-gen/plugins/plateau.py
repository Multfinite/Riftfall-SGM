"""Legacy relief plugin wrapper.

Delegates to planetgen.landforms.forms.plateau (canonical implementation).
"""
from planetgen.landforms.forms.plateau import NAME, PARAMETERS, activate, apply  # noqa: F401

try:
    from planetgen.landforms.forms.plateau import modify_isolines  # type: ignore # noqa: F401
except Exception:
    pass
