from PIL import Image, ImageDraw, ImageFont
import os
def font(sz,bold=False):
    for p in ["/usr/share/fonts/truetype/dejavu/DejaVuSans-Bold.ttf" if bold else "/usr/share/fonts/truetype/dejavu/DejaVuSans.ttf"]:
        if os.path.exists(p): return ImageFont.truetype(p,sz)
    return ImageFont.load_default()
W,H=1000,560
im=Image.new("RGB",(W,H),"white"); d=ImageDraw.Draw(im)
# card
x0,y0,x1,y1=60,40,940,470
d.rounded_rectangle([x0,y0,x1,y1],radius=18,outline="black",width=4)
d.text((x0+20,y0+14),"OVERHEAD",font=font(34,True),fill="black")
d.text((x1-150,y0+14),"22:10",font=font(34,True),fill="black")
d.line([x0+14,y0+66,x1-14,y0+66],fill="black",width=4)
d.text((x0+20,y0+86),"WN455",font=font(84,True),fill="black")
d.text((x0+20,y0+196),"SEA>SAN",font=font(58,True),fill="black")
d.text((x0+20,y0+276),"Southwest Airlines",font=font(36),fill="black")
d.line([x0+14,y1-74,x1-14,y1-74],fill="black",width=3)
d.text((x0+20,y1-58),"FL162 340kt 22km 279",font=font(38,True),fill="black")
# legend below
items=[("WN455","flight (commercial format)"),("SEA>SAN","route"),("FL162","altitude 16,250 ft"),
("340kt","speed"),("22km","ground distance from home"),("279","heading (degrees)"),("22:10","local time")]
y=492
line="   •   ".join(f"{a} = {b}" for a,b in items[:4])
d.text((60,y),line,font=font(21),fill="black")
line2="   •   ".join(f"{a} = {b}" for a,b in items[4:])
d.text((60,y+30),line2,font=font(21),fill="black")
im.save(os.path.expanduser("screen-legend.png"))
print("ok")
