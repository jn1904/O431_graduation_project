"""
O431 workspace-only workaround for a broken read-only Zephyr module.

The upstream file

    /home/o431/zephyrproject/modules/hal/st/zephyr/module.yml

is empty (0 bytes) in this read-only installation, which makes `west boards`
(and any from-scratch `west build`) abort with:

    ERROR: Malformed module YAML file: .../hal/st/zephyr/module.yml
    None is not of type 'object' in $

Since / is mounted read-only we cannot repair the file in place, so this
sitecustomize shim transparently serves the correct module.yml content kept in
hal_st_module.yml (exported from the module's git HEAD) whenever Zephyr's
zephyr_module.py reads exactly that path.

Design notes:
  * Enabled only when O431_FIX_HAL_ST=1 (set by the workspace zephyr-env.sh).
  * Self-disabling: if the real file is no longer empty, this is a no-op, so
    it is harmless on a normal (writable) checkout.
  * Only that single file path is redirected; everything else is untouched.
"""

import os


def _install_hal_st_fix():
    if os.environ.get("O431_FIX_HAL_ST") != "1":
        return

    broken = os.path.realpath(
        "/home/o431/zephyrproject/modules/hal/st/zephyr/module.yml"
    )

    try:
        if not os.path.isfile(broken) or os.path.getsize(broken) != 0:
            return  # file looks fine (or does not exist): nothing to do
    except OSError:
        return

    try:
        import io
        import pathlib

        fixed_file = os.path.join(
            os.path.dirname(os.path.abspath(__file__)), "hal_st_module.yml"
        )
        with open(fixed_file, "rb") as f:
            fixed_bytes = f.read()

        orig_open = pathlib.Path.open

        def _patched_open(self, *args, **kwargs):
            try:
                if os.path.realpath(os.fspath(self)) == broken:
                    return io.BytesIO(fixed_bytes)
            except Exception:
                pass
            return orig_open(self, *args, **kwargs)

        pathlib.Path.open = _patched_open
    except Exception:
        # Never break unrelated Python invocations because of this shim.
        pass


try:
    _install_hal_st_fix()
finally:
    # We shadow the distro sitecustomize, so keep its apport hook behaviour.
    try:
        import apport_python_hook
    except Exception:
        pass
    else:
        try:
            apport_python_hook.install()
        except Exception:
            pass
