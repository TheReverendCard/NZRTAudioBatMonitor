from collections import defaultdict
from pathlib import Path
import base64
import io
import wave

import numpy as np
from PIL import Image
from scipy.signal import spectrogram

names = ['V3', 'RT', 'XiaoSD', 'AR4']


def media(root, pair, left):
    side = pair.get("left" if left else "right", {})
    source = pair["bmp" if left else "wav"]
    path = Path(side.get("media", root / source))
    return (path, pair["left_recorder" if left else "right_recorder"],
            float(pair["bmp_seconds" if left else "wav_seconds"]),
            float(pair["bmp_start" if left else "wav_start"]), side.get("media_sha256"))


def components(edges):
    adj = defaultdict(set)
    for a, b, _ in edges:
        adj[a].add(b)
        adj[b].add(a)
    todo = set(adj)
    while todo:
        stack = [min(todo)]
        group = set(stack)
        while stack:
            new = adj[stack.pop()] - group
            group.update(new)
            stack.extend(new)
        todo -= group
        yield sorted(group)


def place(nodes, edges):
    # Right clip zero is 'shift' seconds from left clip zero in the review UI.
    ids = {path: i for i, path in enumerate(nodes)}
    matrix = np.zeros((len(edges) + 1, len(nodes)))
    target = np.zeros(len(edges) + 1)
    matrix[0, 0] = 1
    for i, (a, b, shift) in enumerate(edges, 1):
        matrix[i, ids[b]], matrix[i, ids[a]], target[i] = 1, -1, shift
    starts = np.linalg.lstsq(matrix, target, rcond=None)[0]
    residual = np.abs(matrix @ starts - target).max()
    return dict(zip(nodes, starts)), residual


def paired_peaks(a, b, shift, tolerance):
    # The peak detector separates onsets by >=44 ms in each recording.
    # Below half that spacing each eligible nearest neighbour is unique.
    result = []
    for x in a:
        j = np.searchsorted(b, x - shift)
        choices = b[max(0, j - 1):j + 1]
        if len(choices):
            y = min(choices, key=lambda v: abs(v + shift - x))
            if abs(y + shift - x) <= tolerance:
                result.append((x, y))
    return result


def tile(path, seconds):
    """Pool real measured bins into 12 common frequency bands, preserving narrow peaks."""
    if path.suffix.lower() == ".bmp":
        with Image.open(path) as im:
            a = np.array(im.convert("L"), dtype=float)
        if a.shape[1] == 64:
            a = np.rot90(a, -1)
        assert a.shape[0] == 64
        hz = (np.arange(64) + .5) * 1375
        times = np.arange(a.shape[1]) * 512 / 176000
        z = 255 - a[::-1]
    else:
        with wave.open(str(path)) as w:
            rate = w.getframerate()
            raw = np.frombuffer(w.readframes(w.getnframes()), "<i2").astype(float)
        hz,times,z = spectrogram(raw,rate,nperseg=256,noverlap=192,mode="magnitude")
    bands = np.linspace(28000,45000,13)
    cols = int(np.ceil(seconds*100))
    col_id = np.clip((times * cols / seconds).astype(int),0,cols-1)
    grid = np.zeros((12, cols))
    for i, (lo, hi) in enumerate(zip(bands,bands[1:])):
        row = z[(hz>=lo)&(hz<hi)]
        assert len(row)
        # Remove each frequency bin's steady background before pooling.
        contrast = np.maximum(row - np.median(row,axis=1,keepdims=True),0)
        np.maximum.at(grid[11-i],col_id,contrast.max(axis=0))
    ref = np.percentile(grid,98.5)
    if ref == 0:
        ref = grid.max() or 1
    pix = np.uint8(np.minimum(1,grid/ref)**.8 * 15)
    img = Image.fromarray(pix,mode="P")
    img.putpalette([255,255,255]*16)
    out=io.BytesIO()
    img.save(out,format="PNG",bits=4,transparency=bytes(range(0,256,17)),optimize=True)
    return base64.b64encode(out.getvalue()).decode()


def stitch(g):
    clips=g['clips']
    edges=sorted({v for c in clips for v in (c['t'], c['t']+c['d'])})
    pieces=[]
    for start,end in zip(edges,edges[1:]):
        mid=(start+end)/2
        active=[i for i,c in enumerate(clips) if c['t']<=mid<c['t']+c['d']]
        if not active:
            continue
        i=min(active,key=lambda j:(names.index(clips[j]['rec']),clips[j]['t'],j))
        if pieces and pieces[-1][2]==i and abs(pieces[-1][1]-start)<1e-7:
            pieces[-1][1]=end
        else:
            pieces.append([start,end,i])
    return pieces
