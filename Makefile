CC ?= cc
CFLAGS ?= -O2 -Wall -Wextra
BUILD_DIR ?= build
DESTDIR ?=

MODEMD := $(BUILD_DIR)/unoq-modemd
UNIT := systemd/unoq-modemd.service

.PHONY: all modemd install-modemd
all: modemd
modemd: $(MODEMD)

$(MODEMD): linux/unoq-modemd.c linux/uart_transport.h linux/uart_rdy.h include/unoq_protocol_v2.h
	mkdir -p "$(@D)"
	$(CC) $(CPPFLAGS) $(CFLAGS) $(LDFLAGS) -o "$@" "$<" -lutil $(LDLIBS)

install-modemd: modemd
	install -D -m 0755 "$(MODEMD)" "$(DESTDIR)/usr/local/sbin/unoq-modemd"
	install -D -m 0644 "$(UNIT)" "$(DESTDIR)/etc/systemd/system/unoq-modemd.service"
