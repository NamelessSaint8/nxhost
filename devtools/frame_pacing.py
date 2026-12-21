"""Command-line entry point for the Android frame-pacing recorder."""

import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
from porter import frame_pacing  # noqa: E402

if __name__ == '__main__':
    frame_pacing.main()
else:
    sys.modules[__name__] = frame_pacing
