# idprt-s2-cups — CUPS driver for iDPRT S2 thermal label printer
#
# Usage:
#   make                build the filter
#   sudo make install   install filter + PPD and restart CUPS
#   sudo make uninstall remove filter + PPD

CC       ?= cc
CFLAGS   ?= -Wall -O2
LDFLAGS  ?=
LIBS      = -lcups -lcupsimage

FILTER    = rastertozj
SRC       = rastertozj.c
PPD       = idprt-s2.ppd

# ── macOS paths ──
# CUPS filter directory
FILTER_DIR = /usr/libexec/cups/filter
# System PPD directory — macOS System Settings only finds PPDs here,
# and they must be gzipped.
PPD_DIR    = /Library/Printers/PPDs/Contents/Resources

# ── build ────────────────────────────────────────────────────────────

$(FILTER): $(SRC)
	$(CC) $(CFLAGS) $(LDFLAGS) -o $@ $< $(LIBS)
	codesign -s - $(FILTER) 2>/dev/null || true
	@echo ""
	@echo "Build complete.  Next: sudo make install"

# ── install ──────────────────────────────────────────────────────────

install: $(FILTER)
	@echo "Installing CUPS filter..."
	install -m 755 $(FILTER) $(FILTER_DIR)/$(FILTER)
	@echo "Installing PPD..."
	mkdir -p $(PPD_DIR)
	gzip -c $(PPD) > $(PPD_DIR)/$(PPD).gz
	chmod 644 $(PPD_DIR)/$(PPD).gz
	@echo "Restarting CUPS..."
	launchctl stop org.cups.cupsd  2>/dev/null || true
	sleep 1
	launchctl start org.cups.cupsd 2>/dev/null || true
	@echo ""
	@echo "Done.  Add the printer:"
	@echo ""
	@echo "  1. System Settings → Printers & Scanners"
	@echo "  2. Click + to add, select the iDPRT S2"
	@echo "  3. Under Use/Driver, choose 'iDPRT S2 Thermal Label Printer'"
	@echo ""
	@echo "Or from the command line:"
	@echo ""
	@echo "  lpadmin -p iDPRT-S2 -E \\"
	@echo "    -v \$$(lpinfo -v | grep iDPRT | head -1 | awk '{print \$$2}') \\"
	@echo "    -P $(PPD_DIR)/$(PPD).gz"

# ── uninstall ────────────────────────────────────────────────────────

uninstall:
	rm -f $(FILTER_DIR)/$(FILTER)
	rm -f $(PPD_DIR)/$(PPD).gz
	@echo "Filter and PPD removed."
	@echo "You may also want to delete the printer queue:"
	@echo "  lpadmin -x iDPRT-S2"

# ── clean ────────────────────────────────────────────────────────────

clean:
	rm -f $(FILTER)

.PHONY: install uninstall clean
