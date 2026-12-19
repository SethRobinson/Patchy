"""Draws the Patchy Suite icon (128 x 128): a small landscape, hazy on the left and fixed on the
right, above three slider rows. Drawn at 4x and scaled down. Mike Bertrand's full Patchy Suite package
and the bundled Patchy Suite Core share this icon, so it is drawn here (Pillow) rather than by
make-script-icons.js, which leaves Core's PNG alone.

Run from the repo root:
  python scripts/dev/make-patchy-suite-icon.py scripts/bundled/Effects/patchy-suite-core.png
"""
import sys
from PIL import Image, ImageDraw
S = 4; N = 128 * S
img = Image.new('RGBA', (N, N), (0, 0, 0, 0))
d = ImageDraw.Draw(img)
d.rounded_rectangle((2*S, 2*S, N-2*S, N-2*S), radius=22*S, fill=(36, 40, 46, 255))
# photo area
px0, py0, px1, py1 = 14*S, 14*S, N-14*S, 80*S
photo = Image.new('RGBA', (px1-px0, py1-py0))
pd = ImageDraw.Draw(photo)
w, h = photo.size
for y in range(h):   # vivid sky gradient
    t = y / h
    pd.line((0, y, w, y), fill=(int(40+90*t), int(120+90*t), int(235-20*t), 255))
pd.ellipse((w*0.66, h*0.14, w*0.86, h*0.14 + w*0.2), fill=(255, 214, 90, 255))
pd.polygon([(0, h), (0, h*0.62), (w*0.22, h*0.40), (w*0.42, h*0.58), (w*0.62, h*0.36), (w, h*0.70), (w, h)], fill=(150, 92, 60, 255))
pd.polygon([(0, h), (0, h*0.82), (w*0.35, h*0.70), (w*0.7, h*0.84), (w, h*0.78), (w, h)], fill=(96, 128, 70, 255))
# left half: hazy (washed toward grey)
haze = Image.new('RGBA', (w//2, h), (190, 196, 200, 150))
left = photo.crop((0, 0, w//2, h)); left.alpha_composite(haze); photo.paste(left, (0, 0))
pd = ImageDraw.Draw(photo)
pd.line((w//2, 0, w//2, h), fill=(255, 255, 255, 255), width=2*S)
mask = Image.new('L', photo.size, 0); ImageDraw.Draw(mask).rounded_rectangle((0, 0, w-1, h-1), radius=10*S, fill=255)
img.paste(photo, (px0, py0), mask)
# slider rows
for i, (y, k) in enumerate([(90, 0.70), (102, 0.38), (114, 0.55)]):
    x0, x1 = 20*S, N-20*S
    d.rounded_rectangle((x0, (y-2)*S, x1, (y+2)*S), radius=2*S, fill=(70, 78, 88, 255))
    d.rounded_rectangle((x0, (y-2)*S, x0 + (x1-x0)*k, (y+2)*S), radius=2*S, fill=(74, 144, 226, 255))
    cx = x0 + (x1-x0)*k
    d.ellipse((cx-5*S, (y-5)*S, cx+5*S, (y+5)*S), fill=(236, 240, 244, 255))
img.resize((128, 128), Image.LANCZOS).save(sys.argv[1])
print('saved', sys.argv[1])
