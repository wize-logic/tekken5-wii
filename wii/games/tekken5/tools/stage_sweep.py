#!/usr/bin/env python3
"""stage_sweep.py - Tekken 5 on the PC: a fight of the console against itself on every stage (T5_FIGHT), pictures of
each and a contact sheet, or the coverage of the code each stage's fight runs.

Usage
  stage_sweep.py [--stages 0-17] [--fighters 9:31] [--jobs 6] [--out DIR] [--bin PS2CHECK] [--disc ISO]
                 [--after N] [--pictures K] [--load-state STATE] [--gs soft|gpu] [--cov [--cover-dir DIR]]

  --stages     stage ids (0..17), a list and ranges: 0-17, 2,5,9
  --fighters   <fighter 1>:<fighter 2> as T5_FIGHT takes them (a character 0..32, or r<row> 0..78); several pairs
               separated by commas run one after the other on each stage
  --after N    vblanks to run past the vblank the match starts loading (default 1800: about 20 s of fighting after
               the loading; --cov: 3000)
  --pictures K pictures kept per stage, spread over the fighting (default 4)
  --load-state a state of the route before the match's setup (the route's presses later than it still happen),
               e.g. the boot script's nav3000.state: saves the first 3000 vblanks of each run
  --cov        the coverage build (build/wii-host-cov/ps2check_tekken5), PS2_GS=gpu (the Wii's renderer hook),
               PS2_COVER_OUT=<cover dir>/stage_NN[_pair].txt (default build/sweep/cover)

Each run is ps2check_tekken5 --disc <iso> --iop-delay-floor 8000 [--load-state ...] --frames <end> --frames-dir
<out>/stage_NN with env T5_FIGHT=<stage>:<f1>:<f2> (and PS2_GS), from power-on through the story battle's route
(the switch's own presses, tekken5_fight.cpp). The end is first the route's usual loading vblank plus --after; a run
whose match loaded later is not run again, its pictures are fewer. A stage counts as fought when the run's log has the
switch's lines "match 1 loading" and "the fight is on" and the run ended at its frame limit (no halt, no crash).

Writes <out>/stage_NN/run.log, <out>/stage_NN/frame_*.png, <out>/contact.png (one row a stage) and <out>/report.txt.
Python 3 standard library; Pillow for the pictures if it is there, else ImageMagick's `magick`.
"""

import argparse
import concurrent.futures
import os
import re
import shutil
import subprocess
import sys

REPO = os.path.abspath(os.path.join(os.path.dirname(__file__), '..', '..', '..', '..'))
GAME = os.path.join(REPO, 'games', 'tekken5')
LOADING_VBLANK = 3760  # (the route's match starts loading near here; the fight is on about 400 vblanks later)

try:
    from PIL import Image, ImageDraw
except ImportError:  # (pictures through ImageMagick)
    Image = None


def numbers(spec):
    out = []
    for part in spec.split(','):
        if '-' in part:
            a, b = part.split('-')
            out += list(range(int(a), int(b) + 1))
        elif part:
            out.append(int(part))
    return out


def ppm_to_png(src, dst, scale=1.0):
    if Image:
        im = Image.open(src)
        if scale != 1.0:
            im = im.resize((int(im.width * scale), int(im.height * scale)))
        im.save(dst)
    else:
        subprocess.run(['magick', src, '-resize', '%d%%' % int(scale * 100), dst], check=True)


def run_one(args, stage, pair, tag):
    out = os.path.join(args.out, tag)
    if os.path.isdir(out):
        shutil.rmtree(out)
    os.makedirs(out)
    env = dict(os.environ)
    env['T5_FIGHT'] = '%d:%s' % (stage, pair)
    env['PS2_GS'] = args.gs
    if args.cov:
        os.makedirs(args.cover_dir, exist_ok=True)
        env['PS2_COVER_OUT'] = os.path.join(args.cover_dir, tag + '.txt')
    end = LOADING_VBLANK + args.after
    cmd = [args.bin, '--disc', args.disc, '--iop-delay-floor', '8000', '--frames', str(end), '--frames-dir', out,
           '--frame-every', str(args.every)]
    if args.load_state:
        cmd[1:1] = ['--load-state', args.load_state]
    with open(os.path.join(out, 'run.log'), 'w') as log:
        # (the game's recursion is deep: a big stack, as the headless runs have)
        subprocess.run(['bash', '-c', 'ulimit -s 4000000 && exec "$@"', 'run'] + cmd, env=env, stdout=log, stderr=subprocess.STDOUT,
                       cwd=out)
    return summarise(args, stage, pair, tag, end)


def summarise(args, stage, pair, tag, end):
    out = os.path.join(args.out, tag)
    text = open(os.path.join(out, 'run.log'), errors='replace').read()
    loading = re.search(r'T5_FIGHT: match 1 loading at vblank (\d+)', text)
    on = re.search(r'T5_FIGHT: the fight is on at vblank (\d+)', text)
    stopped = re.search(r'\[ee\] stopped after (\d+) frames, \d+ cycles: (.*)', text)
    halted = not stopped or 'frame limit' not in stopped.group(2)
    crash = re.search(r'(CRASH|terminate|Segmentation|Aborted|halted: (?!frame limit).*)', text)
    frames = sorted(f for f in os.listdir(out) if f.endswith('.ppm'))
    start = int(on.group(1)) if on else (int(loading.group(1)) if loading else 10 ** 9)
    fight = [f for f in frames if int(re.findall(r'\d+', f)[0]) >= start]
    keep = []
    if fight:
        step = max(1, len(fight) // args.pictures)
        keep = fight[step - 1::step][:args.pictures]
    pngs = []
    for f in keep:
        png = os.path.join(out, f.replace('.ppm', '.png'))
        ppm_to_png(os.path.join(out, f), png)
        pngs.append(png)
    for f in frames:
        os.remove(os.path.join(out, f))
    fought = bool(loading and on and not halted and not crash)
    return {
        'stage': stage, 'pair': pair, 'tag': tag, 'loading': int(loading.group(1)) if loading else None,
        'on': int(on.group(1)) if on else None, 'end': int(stopped.group(1)) if stopped else None,
        'stop': stopped.group(2) if stopped else 'no end line (killed?)', 'crash': crash.group(0) if crash else '',
        'fought': fought, 'pictures': pngs,
    }


def contact_sheet(results, path, pictures):
    rows = [r for r in results if r['pictures']]
    if not rows:
        return
    w, h, label = 256, 192, 150
    if Image:
        sheet = Image.new('RGB', (label + w * pictures, h * len(rows)), (24, 24, 24))
        draw = ImageDraw.Draw(sheet)
        for i, r in enumerate(rows):
            draw.text((6, i * h + 6), 'stage %d\n%s\n%s' % (r['stage'], r['pair'], 'fought' if r['fought'] else 'NOT fought'), fill=(255, 255, 255))
            for j, p in enumerate(r['pictures']):
                sheet.paste(Image.open(p).resize((w, h)), (label + j * w, i * h))
        sheet.save(path)
    else:
        files = []
        for r in rows:
            files += r['pictures'] + ['null:'] * (pictures - len(r['pictures']))
        subprocess.run(['magick', 'montage'] + files + ['-tile', '%dx' % pictures, '-geometry', '%dx%d+2+2' % (w, h), path], check=False)


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument('--stages', default='0-17')
    ap.add_argument('--fighters', default='9:31')
    ap.add_argument('--jobs', type=int, default=6)
    ap.add_argument('--out', default='build/sweep/soft')
    ap.add_argument('--bin')
    ap.add_argument('--disc', default=os.path.join(GAME, 'disc.iso'))
    ap.add_argument('--after', type=int)
    ap.add_argument('--pictures', type=int, default=4)
    ap.add_argument('--every', type=int, default=60, help='vblanks between the pictures written (default 60)')
    ap.add_argument('--load-state')
    ap.add_argument('--gs')
    ap.add_argument('--cov', action='store_true')
    ap.add_argument('--cover-dir', default='build/sweep/cover')
    args = ap.parse_args()
    if args.bin is None:
        args.bin = os.path.join(REPO, 'build', 'wii-host-cov' if args.cov else 'wii-host', 'ps2check_tekken5')
    if args.gs is None:
        args.gs = 'gpu' if args.cov else 'soft'
    if args.after is None:
        args.after = 3000 if args.cov else 1800
    if args.cov and args.every == 60:
        args.every = 300  # (GX in software is slow: fewer pictures)
    os.makedirs(args.out, exist_ok=True)
    pairs = args.fighters.split(',')
    jobs = []
    for stage in numbers(args.stages):
        for pair in pairs:
            tag = 'stage_%02d' % stage + ('' if len(pairs) == 1 else '_' + pair.replace(':', '_'))
            jobs.append((stage, pair, tag))
    results = []
    with concurrent.futures.ThreadPoolExecutor(max_workers=args.jobs) as pool:
        futures = {pool.submit(run_one, args, s, p, t): t for s, p, t in jobs}
        for fut in concurrent.futures.as_completed(futures):
            r = fut.result()
            results.append(r)
            print('stage %2d %-8s %s  loading %s, fight on %s, end %s (%s) %s' % (r['stage'], r['pair'], 'FOUGHT' if r['fought'] else 'not fought', r['loading'], r['on'],
                                                                             r['end'], r['stop'], r['crash']), flush=True)
    results.sort(key=lambda r: r['tag'])
    contact_sheet(results, os.path.join(args.out, 'contact.png'), args.pictures)
    with open(os.path.join(args.out, 'report.txt'), 'w') as rep:
        for r in results:
            rep.write('stage %2d %-8s %-11s loading %-6s fight on %-6s end %-6s %s %s\n    %s\n' % (r['stage'], r['pair'], 'FOUGHT' if r['fought'] else 'not fought', r['loading'],
                                                                                     r['on'], r['end'], r['stop'], r['crash'], ' '.join(r['pictures'])))
    print('report: %s, contact sheet: %s' % (os.path.join(args.out, 'report.txt'), os.path.join(args.out, 'contact.png')))


if __name__ == '__main__':
    sys.exit(main())
