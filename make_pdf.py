from reportlab.lib.pagesizes import LETTER
from reportlab.lib.units import inch
from reportlab.lib.styles import ParagraphStyle
from reportlab.lib.enums import TA_LEFT
from reportlab.platypus import SimpleDocTemplate, Paragraph, Spacer, Image, HRFlowable
from reportlab.lib import colors
import os
out="flight-monitor-guide.pdf"
styles={
 "title":ParagraphStyle("t",fontName="Helvetica-Bold",fontSize=22,leading=26),
 "h":ParagraphStyle("h",fontName="Helvetica-Bold",fontSize=13,leading=16,spaceBefore=14,spaceAfter=4),
 "b":ParagraphStyle("b",fontName="Helvetica",fontSize=11,leading=15,spaceAfter=6),
 "code":ParagraphStyle("c",fontName="Courier",fontSize=10.5,leading=14,leftIndent=14,spaceAfter=6,backColor=colors.HexColor("#f2f2f2")),
}
S=[]
S.append(Paragraph("Your Overhead Flight Monitor",styles["title"]))
S.append(Spacer(1,6))
S.append(Paragraph("A tiny e-paper screen that shows the nearest airplane flying over your house — "
 "callsign, route, altitude, speed, distance, and heading — refreshed every 4 minutes. "
 "It is also a Muse gadget: your Muse can push images and notes to the screen.",styles["b"]))
bernie=os.path.expanduser("~/workspace/your_files/bernie-56x59-preview.png")
if os.path.exists(bernie):
    S.append(Image(bernie,width=1.1*inch,height=1.16*inch))
    S.append(Paragraph("(Bernie the dog greets you at boot; swap in your own Muse avatar if you like.)",styles["b"]))
S.append(HRFlowable(width="100%"))
S.append(Paragraph("1. Get your Muse gadget token",styles["h"]))
S.append(Paragraph("Go to <b>gadgets.muse.ai</b> → Account → SDK tokens, and create a token. "
 "It starts with <b>mgst_</b>. This ties the board to <i>your</i> Muse account. Treat it like a password; don't paste it into chats.",styles["b"]))
S.append(Paragraph("2. Set the token and your home coordinates (serial)",styles["h"]))
S.append(Paragraph("Plug the board into a computer with USB-C. Open a serial monitor at 115200 baud "
 "(on a Mac: <font face='Courier'>screen /dev/cu.wchusbserial* 115200</font> — install the WCH CH34x driver first if no port appears). "
 "Then send these two lines, one at a time:",styles["b"]))
S.append(Paragraph("&gt;sdk_token=mgst_YOUR_TOKEN_HERE",styles["code"]))
S.append(Paragraph("&gt;home=LATITUDE,LONGITUDE &nbsp;&nbsp;(decimal degrees)",styles["code"]))
S.append(Paragraph("Each replies with an <font face='Courier'>@... ok</font> line. Coordinates are decimal degrees — "
 "right-click your house in Google Maps to copy them. They are stored on the board and survive resets. "
 "The flight monitor centers its search on this spot.",styles["b"]))
S.append(Paragraph("3. Pair it with your Muse",styles["h"]))
S.append(Paragraph("Hold the board's button for <b>5 seconds</b> to reset setup (this unpairs it from the previous owner and forgets their Wi-Fi). "
 "Then in the Muse app: <b>Settings → Devices → Developer mode</b> → allow community devices, then "
 "<b>Settings → Devices → Add Device</b>. Pick the <b>MuseGadget-Disp-…</b> entry, press the board's button when asked, "
 "and enter your Wi-Fi. Bernie shows for about 30 seconds at boot, then the first flight card appears.",styles["b"]))
S.append(Paragraph("4. Reading the flight card",styles["h"]))
S.append(Paragraph("<b>WN455</b> — the flight (Southwest 455; shown in the airline's commercial format). "
 "<b>SEA&gt;SAN</b> — route, when known. Bottom row: <b>FL162</b> = altitude 16,250 ft, "
 "<b>340kt</b> = speed, <b>22km</b> = ground distance from your house, <b>279</b> = heading in degrees. "
 "The clock is Pacific time. “Clear skies” means nothing is overhead right now. "
 "Route comes from a callsign database and airlines reuse flight numbers, so the board runs a plausibility check "
 "(plane near the route path or an endpoint) and shows “route n/a” instead of a wrong route.",styles["b"]))
legend=os.path.expanduser("screen-legend.png")
if os.path.exists(legend):
    S.append(Image(legend,width=6.6*inch,height=3.7*inch))
S.append(Paragraph("Search area &amp; sorting",styles["h"]))
S.append(Paragraph("Each update searches a box around your home coordinates: <b>±0.35° latitude and longitude</b> — "
 "at San Diego latitudes about <b>39 km north/south and 33 km east/west</b> (roughly a 78 × 65 km rectangle, corners ~51 km away). "
 "Airborne, moving planes in that box are candidates; the board keeps the <b>8 fastest</b>, sorted by speed in knots, fastest first. "
 "The boot card is the fastest plane overhead; distance on each card is ground distance from your house.",styles["b"]))
S.append(Paragraph("Side buttons",styles["h"]))
S.append(Paragraph("The board keeps the <b>8 fastest planes</b> from each update. <b>MENU</b> (or rotary up) steps to the next-fastest plane, "
 "<b>EXIT</b> (or rotary down) steps back, and pressing the <b>rotary wheel</b> jumps back to the fastest. "
 "The header shows where you are, e.g. <b>OVERHEAD 2/5</b>. Each press redraws the e-paper, so give it a second or two. "
 "Every 4-minute update resets to the fastest plane. Screen refreshes are partial (~0.5 s); a full refresh runs automatically every 10th update to clear ghosting.",styles["b"]))
S.append(Paragraph("3D-printable cases (free)",styles["h"]))
S.append(Paragraph("<b>Recommended: TinyReader case</b> — printables.com/model/1741918-tinyreader-case-elecrow-crowpanel-esp32-213<br/>"
 "Minimal case with <b>side button covers</b> (MENU / EXIT / rotary still work) and toothpick holes for reset/boot. "
 "Print in PLA, main part upside down (upper plate facing down); finer layer height for the button details; "
 "supports or slower overhang speed help the curved sides.",styles["b"]))
S.append(Paragraph("<b>Alternative: Snap-fit case by Lucas Souza</b> — printables.com/model/1566902-case-for-crowpanel-213-epaper<br/>"
 "Two-part tool-less snap-fit shell with USB-C cutout and OpenSCAD source. PLA or PETG, 0.2 mm layers, "
 "3 perimeters, no supports; main body face down, back cover pins up. Check side-button access before printing.",styles["b"]))
S.append(Paragraph("Skip picture-frame enclosures for this build — they hide the side buttons you need for cycling flights.",styles["b"]))
S.append(Paragraph("Source code",styles["h"]))
S.append(Paragraph("All firmware and build instructions: <b>github.com/jpncj7/crowpanel-flight-monitor</b> — clone it, "
 "tweak the search box, sort order, or card layout, and reflash. The README covers ESP-IDF setup, pins, and flashing.",styles["b"]))
S.append(Paragraph("Good to know",styles["h"]))
S.append(Paragraph("• Updates every 4 minutes (free flight-data quota). &nbsp;• Your Muse can push any image to the screen; "
 "the flight card returns on the next update. &nbsp;• Moving? Re-send the <font face='Courier'>&gt;home=</font> line with new coordinates. "
 "&nbsp;• Re-pairing or new Wi-Fi: hold the button 5 seconds and repeat step 3. "
 "&nbsp;• Screen looks blank after a push? Wait for the next 4-minute card.",styles["b"]))
S.append(Spacer(1,10)); S.append(HRFlowable(width="100%"))
S.append(Paragraph("Elecrow CrowPanel 2.13\" e-paper + Muse gadget firmware + OpenSky flight data.",styles["b"]))
SimpleDocTemplate(out,pagesize=LETTER,leftMargin=0.85*inch,rightMargin=0.85*inch,topMargin=0.8*inch,bottomMargin=0.8*inch).build(S)
print(out, os.path.getsize(out))
