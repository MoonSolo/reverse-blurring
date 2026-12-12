CC = gcc
PKGS = gtk+-3.0

CFLAGS = -Wall -Wextra -Wpedantic -O2 $(shell pkg-config --cflags $(PKGS))
LDFLAGS = $(shell pkg-config --libs $(PKGS)) -lm

SRCS = src/image.c src/fft.c src/deblur.c src/blur_detect.c src/gui.c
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
