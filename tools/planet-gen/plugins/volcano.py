"""Legacy relief plugin wrapper.

Delegates to planetgen.landforms.forms.volcano (canonical implementation).
"""
from planetgen.landforms.forms.volcano import NAME, PARAMETERS, activate, apply  # noqa: F401

try:
    from planetgen.landforms.forms.volcano import modify_isolines  # type: ignore # noqa: F401
except Exception:
    pass
