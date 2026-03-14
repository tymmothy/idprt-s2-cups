# idprt-s2-cups

CUPS driver for the **iDPRT S2** (also sold as CTP500) thermal label printer on **macOS**.

This lets you print to the iDPRT S2 from any application via the standard macOS print dialog — no vendor software required.

Note: This was mostly vibe coded by Claude Code, though I did hand test and iterate to get things working and dialed in.

## The problem

macOS detects the iDPRT S2 as a USB printer but has no driver for it, so it falls back to "Generic PostScript." The printer doesn't speak PostScript — it speaks a vendor dialect of ESC/POS. Result: nothing prints, or you get pages of garbage.

## How it works

The driver has two parts:

- **`rastertozj`** — a CUPS filter that converts rasterized pages into the printer's ESC/POS byte protocol
- **`idprt-s2.ppd`** — a PostScript Printer Description file that tells CUPS about the printer's capabilities (resolution, paper sizes, margins)

When you print a document, CUPS renders it to a bitmap, then hands it to `rastertozj`, which wraps it in the right command bytes and sends it over USB to the printer.

### Protocol

The iDPRT S2 uses a minimal ESC/POS dialect with two vendor-specific commands:

| Step | Bytes | Description |
|------|-------|-------------|
| Init | `1b 40` | ESC @ — standard ESC/POS initialize |
| Start | `1d 49 f0 19` | Vendor-specific start print sequence |
| Image | `1d 76 30 00` + size + data | GS v 0 — standard raster bit image |
| End | `0a 0a 0a 9a` | Three linefeeds + vendor end byte |

The entire page is sent as a single raster block (no chunking). The printhead is **384 dots wide at 203 DPI** (~48 mm printable width).

## Requirements

- macOS (tested on Apple Silicon, should work on Intel too)
- Xcode Command Line Tools: `xcode-select --install`
- An iDPRT S2 connected via USB

## Install

```bash
git clone https://github.com/tymmothy/idprt-s2-cups.git
cd idprt-s2-cups
make
sudo make install
```

Then add the printer:

1. Open **System Settings → Printers & Scanners**
2. Remove the iDPRT S2 if it's already listed as "Generic PostScript"
3. Click **+** to add a printer
4. Select the iDPRT S2 from the USB list
5. Under **Use** / **Driver**, choose **"iDPRT S2 Thermal Label Printer"**
   - If it doesn't appear, click **Select Software…** and search for "iDPRT"
   - Or click **Other…** and navigate to `/Library/Printers/PPDs/Contents/Resources/idprt-s2.ppd.gz`

Or add it from the command line:

```bash
# Find the USB URI
lpinfo -v | grep iDPRT

# Add the printer (use the URI from above)
lpadmin -p iDPRT-S2 -E \
  -v "usb://iDPRT/S2" \
  -P /Library/Printers/PPDs/Contents/Resources/idprt-s2.ppd.gz
```

Test with:

```bash
echo "hello" | lp -d iDPRT-S2
```

## Uninstall

```bash
sudo make uninstall
lpadmin -x iDPRT-S2    # remove the printer queue
```

## Paper sizes

The PPD includes several common label sizes (25–1000 mm height, all 54 mm wide). The default is 54 × 40 mm.

Custom sizes are supported — in the print dialog, choose a custom paper size with width up to 54 mm.

To find the right dimensions: measure your label stock in millimeters, then look for the closest match in the print dialog's paper size dropdown. If nothing fits, use a custom size.

## Cutter feed

The filter adds blank lines after each page so the print feeds past the tear bar. The default is 80 lines (~10 mm at 203 DPI), which gives roughly 4 mm of clearance on the S2.

If you need more or less, edit `rastertozj.c` and change:

```c
#define CUTTER_FEED 80
```

The conversion is approximately **8 lines per mm** (203 DPI ÷ 25.4 mm/in). Rebuild and reinstall after changing:

```bash
make clean && make && sudo make install
```

## Troubleshooting

### "Software for this printer is not available"

The filter binary or PPD isn't where CUPS expects it. Verify both:

```bash
ls -la /usr/libexec/cups/filter/rastertozj
ls -la /Library/Printers/PPDs/Contents/Resources/idprt-s2.ppd.gz
```

If either is missing, re-run `sudo make install`.

### "Filter failed"

Enable debug logging and check the CUPS error log:

```bash
sudo cupsctl --debug-logging
cupsenable iDPRT-S2
echo "test" | lp -d iDPRT-S2
sleep 3
grep "\[Job" /var/log/cups/error_log | tail -30
sudo cupsctl --no-debug-logging
```

Common causes:

- **Codesign issue** — the filter binary isn't signed. The Makefile handles this, but you can re-sign manually: `sudo codesign -s - /usr/libexec/cups/filter/rastertozj`
- **Wrong architecture** — if you compiled under Rosetta on Apple Silicon, the binary will be x86_64 and may not run in CUPS's sandbox. Rebuild natively.

### "Printer is offline"

CUPS can't open the USB device. Check that the printer is on and plugged in:

```bash
system_profiler SPUSBDataType | grep -A5 iDPRT
lpinfo -v | grep usb
```

Make sure the URI in the printer queue matches what `lpinfo` shows:

```bash
lpstat -v iDPRT-S2
```

If they differ, update it:

```bash
lpadmin -p iDPRT-S2 -v "usb://whatever/lpinfo/returned"
```

### Prints garbage or junk patterns

If using a different filter (like the stock zj-58), the printer may not understand its line-feed commands between raster chunks. This driver sends the image as a single block, which is what the printer expects. Make sure you're using *this* `rastertozj`, not another one.

## Compatibility

This driver was written for the iDPRT S2 specifically. It may also work with:

- **CTP500** — same printer, different branding
- Other iDPRT models that report `ACTIVE COMMAND:S1` in their USB descriptor

It will probably *not* work with iDPRT models that use TSPL (like the SP410/SP320), which are a completely different command language.

For generic 58mm/80mm ESC/POS receipt printers (Zijiang, Xprinter, etc.), use [klirichek/zj-58](https://github.com/klirichek/zj-58) instead — those printers handle chunked raster and ESC J feed commands correctly.

## Acknowledgments

- **[drbaker171/idprt-s2](https://github.com/drbaker171/idprt-s2)** — Python control app with the reverse-engineered protocol that made this possible
- **[ThirtyThreeDown Studio](https://thirtythreedown.com/2025/11/02/pc-app-for-walmart-thermal-printer/)** — original reverse engineering research
- **[klirichek/zj-58](https://github.com/klirichek/zj-58)** — the CUPS filter for similar ESC/POS printers that informed this driver's architecture

## License

[MIT](LICENSE)
