"""Convert live 60 fps preview takes to GIF and lossless animated WebP."""
import argparse
import json
from pathlib import Path
import subprocess as sp
import tempfile

from PIL import GifImagePlugin, Image, ImageChops


def delay_ms(n):
    # GIF clock = 100 Hz. Round timestamps, not individual frame delays.
    return 10 * (round((n + 1) * 100 / 60) - round(n * 100 / 60))


def gif_frames(src, dest, width, height, count):
    """Use a local 256-color palette per changed rectangle. No resizing."""
    cmd = ['ffmpeg', '-v', 'error', '-nostdin', '-i', str(src), '-an',
           '-fps_mode', 'passthrough', '-f', 'rawvideo', '-pix_fmt', 'rgb24', 'pipe:1']
    size = width * height * 3
    with sp.Popen(cmd, stdout=sp.PIPE) as reader, dest.open('xb') as stream:
        prev = None
        try:
            for n in range(count):
                packet = reader.stdout.read(size)
                if len(packet) != size:
                    raise RuntimeError(f'Truncated frame {n}')
                frame = Image.frombytes('RGB', (width, height), packet)
                if prev is None:
                    box = (0, 0, width, height)
                else:
                    box = ImageChops.difference(frame, prev).getbbox() or (0, 0, 1, 1)
                patch = frame.crop(box)
                indexed = patch.quantize(256, method=Image.Quantize.MEDIANCUT)
                if n == 0:
                    for part in GifImagePlugin._get_global_header(indexed, {'loop': 0}):
                        stream.write(part)
                GifImagePlugin._write_frame_data(stream, indexed, box[:2], {
                    'include_color_table': n > 0, 'duration': delay_ms(n), 'disposal': 1})
                prev = frame
            if reader.stdout.read(1) or reader.wait():
                raise RuntimeError('Unexpected frame count or FFmpeg decode error')
            stream.write(b';')
        except BaseException:
            reader.kill()
            raise


def export(src):
    src = Path(src)
    gif, webp = src.with_suffix('.gif'), src.with_suffix('.webp')
    if gif.exists() or webp.exists():
        raise FileExistsError('Keep earlier exports in a separate folder')
    data = sp.check_output(['ffprobe', '-v', 'error', '-select_streams', 'v:0',
                            '-show_entries', 'stream=width,height,nb_frames,avg_frame_rate',
                            '-of', 'json', str(src)])
    meta = json.loads(data)['streams'][0]
    w, h, count = meta['width'], meta['height'], int(meta['nb_frames'])
    if meta['avg_frame_rate'] != '60/1' or count < 2:
        raise ValueError(f'Expected a 60 fps preview, got {meta}')
    with tempfile.TemporaryDirectory(dir=src.parent) as temp:
        g, p = Path(temp)/gif.name, Path(temp)/webp.name
        gif_frames(src, g, w, h, count)
        sp.run(['ffmpeg', '-v', 'error', '-nostdin', '-i', str(src), '-an',
                '-fps_mode', 'passthrough', '-c:v', 'libwebp_anim', '-lossless', '1',
                '-compression_level', '3', '-pix_fmt', 'bgra', '-loop', '0', str(p)],
               check=True)
        for out in (g, p):
            elapsed = 0
            with Image.open(out) as image:
                if image.size != (w, h) or (out == g and image.n_frames != count):
                    raise RuntimeError(f'Invalid geometry or frame count for {out}')
                for i in range(image.n_frames):
                    image.seek(i)
                    image.load()
                    elapsed += image.info.get('duration', 0)
                if abs(elapsed - count*1000/60) > (5 if out == g else 18):
                    raise RuntimeError(f'Invalid duration for {out}: {elapsed} ms')
            print(f'{out.name}  {w} x {h}  {elapsed} ms  {out.stat().st_size/1048576:.2f} MiB')
        g.rename(gif)
        p.rename(webp)


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('takes', nargs='+', type=Path)
    for take in parser.parse_args().takes:
        export(take)
