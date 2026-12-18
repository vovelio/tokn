"""Refresh the file:// fallback from the repository's synthetic snapshots."""
from pathlib import Path
import json

root = Path(__file__).resolve().parent
samples = [json.loads((root.parent / 'examples' / f'{name}.json').read_text())
           for name in ('desktop', 'laptop')]
(root / 'samples.js').write_text('const samples = ' + json.dumps(samples, indent=2) + ';\n')
