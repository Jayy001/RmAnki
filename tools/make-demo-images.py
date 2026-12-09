# Draws invented demo images (PNG/JPEG, mixed sizes) for tests/fixtures/demo.apkg. Run: python3 tools/make-demo-images.py
import math, os
from PIL import Image, ImageDraw, ImageFont
out = os.path.join(os.path.dirname(__file__), "../tests/fixtures/demo-media")
os.makedirs(out, exist_ok=True)
F = lambda s: ImageFont.load_default(size=s)

def planets():
    im = Image.new("RGB", (1000, 500), (12, 14, 40)); d = ImageDraw.Draw(im)
    x = 40
    for i, (r, c, n) in enumerate([(30, (200, 180, 150), "Mercury"), (45, (230, 190, 110), "Venus"), (50, (60, 120, 220), "Earth"),
                                   (40, (200, 90, 60), "Mars"), (110, (210, 170, 120), "Jupiter")]):
        x += r; d.ellipse([x - r, 250 - r, x + r, 250 + r], fill=c); d.text((x, 400), n, fill="white", font=F(22), anchor="mm"); x += r + 40
    im.save(f"{out}/planets.png")

def bars():
    im = Image.new("RGB", (900, 600), "white"); d = ImageDraw.Draw(im)
    vals = [("Mon", 3), ("Tue", 7), ("Wed", 5), ("Thu", 9), ("Fri", 4)]
    d.line([80, 520, 860, 520], fill="black", width=3); d.line([80, 60, 80, 520], fill="black", width=3)
    for i, (n, v) in enumerate(vals):
        x = 130 + i * 150; d.rectangle([x, 520 - v * 45, x + 90, 520], fill=(40 + i * 30, 90, 200 - i * 30), outline="black")
        d.text((x + 45, 545), n, fill="black", font=F(26), anchor="mm"); d.text((x + 45, 505 - v * 45), str(v), fill="black", font=F(26), anchor="mm")
    im.save(f"{out}/bar chart.png")  # filename with a space

def wheel():
    n = 400; im = Image.new("RGB", (n, n), "white"); d = ImageDraw.Draw(im)
    for a in range(0, 360, 5):
        import colorsys
        c = tuple(int(255 * v) for v in colorsys.hsv_to_rgb(a / 360, 1, 1))
        d.pieslice([10, 10, n - 10, n - 10], a, a + 5, fill=c)
    im.save(f"{out}/wheel.png")

def photo():
    w, h = 1400, 900; im = Image.new("RGB", (w, h)); px = im.load()
    for y in range(h):
        for x in range(w):
            t = y / h; px[x, y] = (int(250 - 200 * t), int(160 - 100 * t + 40 * math.sin(x / 90)), int(90 + 140 * t))
    d = ImageDraw.Draw(im); d.polygon([(0, 900), (400, 420), (700, 760), (1000, 360), (1400, 900)], fill=(30, 40, 50))
    d.ellipse([1050, 90, 1210, 250], fill=(255, 240, 200))
    im.save(f"{out}/sunset.jpg", quality=88)

def diagram():
    im = Image.new("RGB", (800, 500), "white"); d = ImageDraw.Draw(im)
    boxes = {"Heart": (330, 40), "Lungs": (100, 200), "Body": (560, 200), "Brain": (330, 380)}
    for n, (x, y) in boxes.items():
        d.rounded_rectangle([x, y, x + 150, y + 70], 12, outline="black", width=3, fill=(235, 240, 255)); d.text((x + 75, y + 35), n, fill="black", font=F(28), anchor="mm")
    for a, b in [("Heart", "Lungs"), ("Heart", "Body"), ("Heart", "Brain")]:
        (x1, y1), (x2, y2) = boxes[a], boxes[b]; d.line([x1 + 75, y1 + 35, x2 + 75, y2 + 35], fill=(200, 30, 30), width=4)
    im.save(f"{out}/diagram.png")

def tiny():
    im = Image.new("RGB", (120, 120), (255, 215, 0)); d = ImageDraw.Draw(im); d.ellipse([20, 20, 100, 100], outline="black", width=5); im.save(f"{out}/coin.png")

for f in (planets, bars, wheel, photo, diagram, tiny): f()
print(sorted(os.listdir(out)))
