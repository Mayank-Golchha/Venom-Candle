"""Run the repository's end-to-end chart, drawing, and live-tick example.

This entry point is kept for users who run the example from the chart library
directory. The implementation lives at the repository root in ``main.py``.
"""

from pathlib import Path
import runpy


if __name__ == "__main__":
    example = Path(__file__).resolve().parents[1] / "main.py"
    runpy.run_path(str(example), run_name="__main__")
