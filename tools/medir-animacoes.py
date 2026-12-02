#!/usr/bin/env python3
"""Mede as animações de um vídeo: segmentos em que a imagem muda de frame para frame.

Lê o vídeo pelo ffmpeg (64x36, tons de cinzento) e calcula a diferença média
absoluta entre frames seguidos. Um segmento de movimento começa quando a
diferença passa o limiar e acaba quando fica abaixo dele durante ~3 frames.
Uso: tools/medir-animacoes.py VIDEO [VIDEO...]  → duração dos segmentos (ms).
"""
import statistics, subprocess, sys

W, H = 64, 36


def fps_of(path):
    out = subprocess.run(['ffprobe', '-v', 'error', '-select_streams', 'v:0', '-show_entries',
                          'stream=r_frame_rate', '-of', 'csv=p=0', path], capture_output=True, text=True).stdout
    a, b = out.strip().split('/')
    return float(a) / float(b)


def segments(path, limiar=1.2, pausa=3):
    fps = fps_of(path)
    raw = subprocess.run(['ffmpeg', '-v', 'error', '-i', path, '-vf', f'scale={W}:{H},format=gray',
                          '-f', 'rawvideo', '-'], capture_output=True).stdout
    n = len(raw) // (W * H)
    diffs = []
    for i in range(1, n):
        a = raw[(i - 1) * W * H:i * W * H]
        b = raw[i * W * H:(i + 1) * W * H]
        diffs.append(sum(abs(x - y) for x, y in zip(a, b)) / (W * H))
    segs, start, quiet = [], None, 0
    for i, d in enumerate(diffs):
        if d > limiar:
            if start is None: start = i
            quiet = 0
        elif start is not None:
            quiet += 1
            if quiet >= pausa:
                segs.append((start, i - quiet + 1))
                start, quiet = None, 0
    if start is not None: segs.append((start, len(diffs)))
    return fps, n, [(s / fps, (e - s) / fps * 1000) for s, e in segs]


for p in sys.argv[1:]:
    fps, n, segs = segments(p)
    durs = [d for _, d in segs if d >= 50]
    curtas = [d for d in durs if d <= 1500]
    print(f'{p.split("/")[-1]}: {n} frames a {fps:.0f} fps ({n / fps:.1f} s), {len(durs)} movimentos; '
          + (f'transições ≤1,5 s: mediana {statistics.median(curtas):.0f} ms, '
             f'min {min(curtas):.0f}, max {max(curtas):.0f} (n={len(curtas)})' if curtas else 'sem transições curtas'))
    print('   ' + ', '.join(f'{t:.1f}s:{d:.0f}ms' for t, d in segs[:14]))
