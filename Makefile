CC = gcc
PKGS = gtk+-3.0

CFLAGS = -Wall -Wextra -Wpedantic -O2 -Isrc $(shell pkg-config --cflags $(PKGS))
LDFLAGS = $(shell pkg-config --libs $(PKGS)) -lm

SRCS = src/main.c src/cli/cli.c src/image/image.c src/image/blur_detect.c \
       src/processing/fft.c src/processing/deblur.c src/gui/gui.c
TARGET = bin/reverse-blurring

all: $(TARGET)

$(TARGET): $(SRCS) | bin
	@pkg-config --exists $(PKGS) || { echo "GTK3 not found. Install libgtk-3-dev."; exit 1; }
	$(CC) $(CFLAGS) $(SRCS) -o $(TARGET) $(LDFLAGS)

bin:
	mkdir -p bin

run: $(TARGET)
	./$(TARGET)

clean:
	rm -rf bin

.PHONY: all run clean
