"""Tests never use the server this computer may be connected to, nor change its login."""

import os
import tempfile

os.environ["F0CRAFT_CONFIG"] = tempfile.mkdtemp(prefix="f0craft-test-config-")
