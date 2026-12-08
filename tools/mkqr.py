import qrcode, qrcode.image.svg, io, html, sys
out = sys.argv[1]
devs = [
 ("nRF7120 Hub", "nRF7120 DK (PCA10217) · SN 1052805149", "Wi-Fi + Thread Border Router, Matter over Wi-Fi",
  "MT:Y.K90KQS02W30648G00", "14970112338", "1810 (short 7)",
  "Add first. Put the phone on TockarpTest (5 GHz) before scanning: Google's flow gives the hub the phone's Wi-Fi."),
 ("Matter Light Bulb", "nRF54LM20 DK (PCA10184) · SN 1051844672", "Matter over Thread, stock light_bulb sample",
  "MT:6FCJ142C00KA0648G00", "34970112332", "3840 (short 15)",
  "Same discriminator and passcode as the switch and weather station (test factory data); see the note at the bottom."),
 ("Matter Light Switch", "nRF54L15 DK (PCA10156) · SN 1057723499", "Matter over Thread (sleepy end device), light_switch + Generic Switch endpoint",
  "MT:4CT9142C00KA0648G00", "34970112332", "3840 (short 15)",
  "Bind to the bulb in the Bindings tab afterwards. BUTTON1: short = toggle, long = dim."),
 ("Matter Weather Station", "Nordic Thingy:53 (PCA20053)", "Matter over Thread, matter_weather_station sample (NCS v2.9.0): temperature, humidity, pressure, battery",
  "MT:M1TJ342C00KA0648G00", "34970112332", "3840 (short 15)",
  "Advertises for 60 min after power-on (LED short blue flash). Press SW3 under 3 s to restart advertising and NFC (the NFC tag carries the same code); hold 6 s to factory-reset. LED short purple flash = commissioned on Thread."),
]
def svg(data):
    img = qrcode.make(data, image_factory=qrcode.image.svg.SvgPathImage, box_size=10, border=2)
    b = io.BytesIO(); img.save(b); s = b.getvalue().decode()
    return s[s.index("<svg"):]
cards = ""
for name, board, kind, qr, manual, disc, note in devs:
    cards += f'''<section class="card"><div class="qr">{svg(qr)}</div><div class="info">
<h2>{html.escape(name)}</h2><div class="board">{html.escape(board)}</div><div class="kind">{html.escape(kind)}</div>
<table><tr><th>QR payload</th><td><code>{qr}</code></td></tr><tr><th>Manual code</th><td><code>{manual[:4]}-{manual[4:7]}-{manual[7:]}</code></td></tr>
<tr><th>Discriminator</th><td>{disc}</td></tr><tr><th>Vendor / product</th><td>0xFFF1 (test) / {"0x8005" if "Bulb" in name else "0x8004" if "Switch" in name else "0x800D" if "Weather" in name else "0x8000"}</td></tr></table>
<p class="note">{html.escape(note)}</p></div></section>'''
page = f'''<!doctype html><html><head><meta charset="utf-8"><style>
@page{{size:A4;margin:11mm 14mm}}
body{{font:10pt/1.35 "Segoe UI",Arial,sans-serif;color:#333f48;margin:0}}
header{{background:linear-gradient(120deg,#0033a0,#0077c8 70%,#00a9ce);color:#fff;padding:10px 16px;border-radius:4px;-webkit-print-color-adjust:exact;print-color-adjust:exact}}
header .b{{font-size:8.5pt;letter-spacing:.16em;text-transform:uppercase;opacity:.85}} header h1{{margin:2px 0 0;font-size:19pt}}
header p{{margin:4px 0 0;font-size:9.5pt;opacity:.9}}
.card{{display:flex;gap:16px;align-items:center;border-top:4px solid #00a9ce;box-shadow:0 0 0 1px #d9e1e2;border-radius:4px;padding:7px 14px;margin:7px 0;break-inside:avoid;-webkit-print-color-adjust:exact;print-color-adjust:exact}}
.qr svg{{width:36mm;height:36mm;display:block}} .info{{flex:1}}
h2{{margin:0;font-size:14pt;color:#0033a0}} .board{{font-weight:600;margin-top:2px}} .kind{{color:#6b7780;font-size:9.5pt;margin-bottom:6px}}
table{{border-collapse:collapse;font-size:9.5pt}} th{{text-align:left;color:#6b7780;font-weight:600;padding:1px 12px 1px 0}} code{{font:10pt Consolas,monospace}}
.note{{margin:6px 0 0;font-size:9pt;color:#0077c8}} .foot{{font-size:8.5pt;color:#6b7780;margin-top:6px}}
</style></head><body><header><div class="b">Nordic Semiconductor</div><h1>nRF7120 Hub test devices: Matter setup codes</h1>
<p>Factory-reset on 2026-12-07. Add with the + button in the nRF Matter app (Google Play Services flow), one device at a time.</p></header>
{cards}
<div class="foot"><b>Same discriminator on bulb, switch and weather station:</b> all three use the default test factory data (discriminator 3840, passcode 20202021, so the same manual code) and all advertise after a factory reset. The QR codes differ only in product ID, so the phone may connect to whichever it finds first. Unplug, or keep out of pairing mode, the ones you are not adding. Pairing mode over BLE stops after 60 minutes; a reset (or SW3 on the Thingy) restarts it.</div>
</body></html>'''
open(out, "w", encoding="utf-8").write(page)
