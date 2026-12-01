#!/usr/bin/env python3
"""Find the places in a cloned Windows-driver-samples/audio/sysvad tree where PhoneBridge hooks go.
Usage: python locate_hooks.py <path-to-sysvad>      Paste the output to get exact hook code."""
import re, sys, pathlib
root = pathlib.Path(sys.argv[1]) if len(sys.argv) > 1 else pathlib.Path('.')
pats = {
    'DriverEntry end / PcInitializeAdapterDriver': r'PcInitializeAdapterDriver',
    'Unload routine': r'DriverUnload|PcUnloadDriver|Unload\b',
    'Render stream write (speaker)': r'::WriteBytes\s*\(',
    'Capture stream read (microphone)': r'::ReadBytes\s*\(',
    'Tone generator (replace for mic)': r'GenerateSine|ToneGenerator',
    'Supported format ranges': r'KSDATARANGE_AUDIO|SamplingFrequency|MaximumBitsPerSample',
}
for title, rx in pats.items():
    print(f'\n=== {title} ===')
    for f in sorted(root.rglob('*')):
        if f.suffix.lower() not in ('.cpp', '.h', '.c', '.inx', '.inf'): continue
        try: lines = f.read_text(errors='ignore').splitlines()
        except OSError: continue
        for i, ln in enumerate(lines):
            if re.search(rx, ln):
                print(f'--- {f.relative_to(root)}:{i+1}')
                print('\n'.join(lines[max(0, i-3):i+12]))
