"""Render a coarse ASCII color/brightness map of an image to locate UI elements."""
import sys
from PIL import Image
p = sys.argv[1] if len(sys.argv) > 1 else r'C:\Users\yinqiangzhu\AppData\Local\Temp\df_launcher.png'
im = Image.open(p).convert('RGB')
w, h = im.size
# downsample to 70 columns x 35 rows, print a character per cell indicating brightness/hue
cols, rows = 70, 36
for ry in range(rows):
    line = ''
    for rx in range(cols):
        box = (rx*w//cols, ry*h//rows, (rx+1)*w//cols, (ry+1)*h//rows)
        # average of 4 samples
        px = [im.getpixel((box[0]+(box[2]-box[0])//2, box[1]+(box[3]-box[1])//2))]
        r,g,b = px[0]
        if r > 190 and 60 < g < 190 and b < 100: c = 'O'   # orange/gold
        elif r > 200 and g > 200 and b > 200: c = 'W'      # white
        elif max(r,g,b) < 45: c = ' '                       # near black
        elif max(r,g,b) < 90: c = '.'                       # dark
        elif max(r,g,b) < 140: c = ':'                      # mid-dark
        elif max(r,g,b) < 190: c = '+'                      # mid
        else: c = '#'                                       # bright
        line += c
    print('%3d %s' % (ry*h//rows, line))
