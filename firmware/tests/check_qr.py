"""Run after TOKN_PREVIEW=1 check_display, in the same directory (Pillow, zxing-cpp)."""
from PIL import Image
import zxingcpp

with Image.open("wifi.ppm") as frame:
    for x, payload in [(0, "WIFI:T:WPA;S:TOKN-Setup;P:0123456789abcdef;;"),
                       (240, "http://192.168.4.1/")]:
        result = zxingcpp.read_barcode(frame.crop((x, 0, x + 240, 320)))
        assert result and result.text == payload
print("Both setup QR codes verified")
